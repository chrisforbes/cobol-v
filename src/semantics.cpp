#include "semantics.hpp"
#include "builtins.hpp"
#include <stdexcept>
#include <algorithm>
#include <set>
#include <iostream>
#include <functional>

namespace cobolv {

void SemanticAnalyzer::analyze(const ProgramNode& program) {
    symbolTable.clear();
    requiredCapabilities.clear();
    basedRecords.clear();
    typedefRecords.clear();
    basedRecordTypes.clear();
    pointerItems.clear();
    inBasedRecord = false;
    shaderStage = program.shaderStage;
    
    // Pass 1: Process ENVIRONMENT DIVISION (SPECIAL-NAMES)
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::ENVIRONMENT) {
            visitDivision(*div);
        }
    }

    // Pass 2: Collect all data definitions (DATA DIVISION and INPUT-OUTPUT SECTION)
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::DATA || div->divisionType == TokenType::INPUT_OUTPUT) {
            visitDivision(*div);
        }
    }
    validatePointerTargets();

    // Pass 3: Process PROCEDURE DIVISION (Statements)
    paragraphs.clear();
    performEdges.clear();
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::PROCEDURE) {
            collectParagraphs(*div);
            visitDivision(*div);
            validatePerformGraph();
        }
    }
}

void SemanticAnalyzer::collectParagraphs(const DivisionNode& procedure) {
    for (const auto& section : procedure.sections) {
        if (paragraphs.count(section->name)) {
            error("Duplicate paragraph name '" + section->name + "'.", section->line, section->column);
        }
        paragraphs[section->name] = section.get();
    }
}

bool SemanticAnalyzer::containsGoBack(const std::vector<std::unique_ptr<StatementNode>>& statements) {
    for (const auto& stmt : statements) {
        if (dynamic_cast<const GoBackNode*>(stmt.get())) return true;
        if (auto ifStmt = dynamic_cast<const IfStatementNode*>(stmt.get())) {
            if (containsGoBack(ifStmt->thenBranch) || containsGoBack(ifStmt->elseBranch)) return true;
        } else if (auto evalStmt = dynamic_cast<const EvaluateStatementNode*>(stmt.get())) {
            for (const auto& c : evalStmt->cases) {
                if (containsGoBack(c.body)) return true;
            }
            if (containsGoBack(evalStmt->otherBranch)) return true;
        } else if (auto perf = dynamic_cast<const PerformStatementNode*>(stmt.get())) {
            if (containsGoBack(perf->body)) return true;
        } else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(stmt.get())) {
            if (containsGoBack(rqRead->atEnd) || containsGoBack(rqRead->notAtEnd)) return true;
        }
    }
    return false;
}

void SemanticAnalyzer::validatePerformGraph() {
    std::set<std::string> performed;
    for (const auto& [from, targets] : performEdges) performed.insert(targets.begin(), targets.end());

    // A performed paragraph becomes a SPIR-V function, which cannot end the invocation.
    for (const auto& name : performed) {
        const SectionNode* para = paragraphs.at(name);
        for (const auto& child : para->children) {
            auto stmt = dynamic_cast<const StatementNode*>(child.get());
            if (!stmt) continue;
            bool found = dynamic_cast<const GoBackNode*>(stmt) != nullptr;
            if (auto ifStmt = dynamic_cast<const IfStatementNode*>(stmt)) found = containsGoBack(ifStmt->thenBranch) || containsGoBack(ifStmt->elseBranch);
            else if (auto evalStmt = dynamic_cast<const EvaluateStatementNode*>(stmt)) {
                for (const auto& c : evalStmt->cases) {
                    if (containsGoBack(c.body)) { found = true; break; }
                }
                if (!found) found = containsGoBack(evalStmt->otherBranch);
            }
            else if (auto perf = dynamic_cast<const PerformStatementNode*>(stmt)) found = containsGoBack(perf->body);
            else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(stmt)) found = containsGoBack(rqRead->atEnd) || containsGoBack(rqRead->notAtEnd);
            if (found) {
                error("GOBACK is not allowed in paragraph '" + name + "', which is the target of a PERFORM.", stmt->line, stmt->column);
            }
        }
    }

    // SPIR-V forbids recursion, so the PERFORM graph must be acyclic.
    std::map<std::string, int> state; // 0 = unvisited, 1 = on stack, 2 = done
    std::function<void(const std::string&)> visit = [&](const std::string& name) {
        state[name] = 1;
        auto it = performEdges.find(name);
        if (it != performEdges.end()) {
            for (const auto& target : it->second) {
                if (state[target] == 1) {
                    const SectionNode* para = paragraphs.at(target);
                    error("Paragraph '" + target + "' PERFORMs itself, directly or through other paragraphs; recursion is not supported.", para->line, para->column);
                }
                if (state[target] == 0) visit(target);
            }
        }
        state[name] = 2;
    };
    for (const auto& [name, para] : paragraphs) {
        if (state[name] == 0) visit(name);
    }
}

void SemanticAnalyzer::visitDivision(const DivisionNode& division) {
    for (const auto& section : division.sections) {
        visitSection(*section);
    }
}

void SemanticAnalyzer::visitSection(const SectionNode& section) {
    currentSection = section.getSectionType();
    currentParagraph = section.name;
    for (const auto& child : section.children) {
        visitNode(*child);
    }
}

void SemanticAnalyzer::visitNode(const AstNode& node) {
    if (auto select = dynamic_cast<const SelectNode*>(&node)) visitSelect(*select);
    else if (auto fd = dynamic_cast<const FileDescriptionNode*>(&node)) visitFileDescription(*fd);
    else if (auto item = dynamic_cast<const DataItemNode*>(&node)) visitDataItem(*item);
    else if (auto stmt = dynamic_cast<const StatementNode*>(&node)) visitStatement(*stmt);
    else if (auto spec = dynamic_cast<const SpecialNamesNode*>(&node)) {
        localSize = spec->localSize;
        for (auto const& [hw, cob] : spec->builtInMappings) {
            if (builtInTable.count(hw)) {
                const auto& info = builtInTable.at(hw);
                if (info.stageInterfaces.count(shaderStage) == 0) {
                    throw std::runtime_error("Hardware built-in '" + hw + "' is not supported in the current shader stage");
                }
            }
            
            symbolTable[cob].isBuiltIn = true;
            symbolTable[cob].hardwareName = hw;
            
            if (hw == "GPU-SUBGROUP-ID" || hw == "GPU-SUBGROUP-SIZE") {
                requiredCapabilities.insert(spirv::CapabilityGroupNonUniform);
            }
        }
    }
}

void SemanticAnalyzer::visitSelect(const SelectNode& select) {
    Symbol sym;
    sym.name = select.name;
    sym.isResource = true;
    sym.resourceInfo.organization = select.organization;
    sym.resourceInfo.accessMode = select.accessMode;
    symbolTable[select.name] = sym;

    if (select.organization == OrganizationType::ACCELERATION_STRUCTURE) {
        requiredCapabilities.insert(spirv::CapabilityRayQueryKHR);
    }

    if (select.organization >= OrganizationType::IMAGE_1D && 
        select.organization <= OrganizationType::STORAGE_CUBE_ARRAY) {
        // For now, assume Shader is enough
    }
}

void SemanticAnalyzer::visitFileDescription(const FileDescriptionNode& fd) {
    if (!symbolTable.count(fd.name)) {
        error("FD for undeclared file: " + fd.name, 0, 0);
    }
    auto& sym = symbolTable[fd.name];
    if (sym.resourceInfo.organization == OrganizationType::ACCELERATION_STRUCTURE) {
        error("ACCELERATION-STRUCTURE file '" + fd.name + "' does not take an FD entry.", 0, 0);
    }
    sym.resourceInfo.format = fd.format;
    sym.resourceInfo.coherent = fd.isCoherent;
    sym.resourceInfo.volatile_ = fd.isVolatile;
    if (fd.records.empty()) {
        error("FD entry for '" + fd.name + "' must have at least one record definition.", 0, 0);
    } else {
        sym.resourceInfo.recordType = fd.records[0]->dataType;
        sym.type = sym.resourceInfo.recordType; // Sampled type
        sym.resourceInfo.sampledType = sym.resourceInfo.recordType.baseType;
    }
    
    for (const auto& record : fd.records) {
        visitNode(*record);
    }



    if (fd.layout == LayoutType::SCALAR) {
        OrganizationType org = sym.resourceInfo.organization;
        if (org != OrganizationType::ACCESS_STORAGE) {
            error("SCALAR layout is only valid for ACCESS-STORAGE blocks", 0, 0);
        }
    }
}

void SemanticAnalyzer::visitDataItem(const DataItemNode& item) {
    if (currentSection == SectionType::LOCAL_STORAGE && item.initialValue) {
        throw std::runtime_error("Variables in LOCAL-STORAGE SECTION cannot have initial values: " + item.name);
    }

    if (item.dataType.baseType == BaseType::RAY_QUERY) {
        if (currentSection != SectionType::WORKING_STORAGE) {
            error("RAY-QUERY item '" + item.name + "' must be declared in the WORKING-STORAGE SECTION.", item.line, item.column);
        }
        if (item.initialValue) error("RAY-QUERY item '" + item.name + "' cannot have a VALUE clause.", item.line, item.column);
        if (item.occursCount > 0) error("RAY-QUERY item '" + item.name + "' cannot have an OCCURS clause.", item.line, item.column);
        if (item.isBuiltIn) error("RAY-QUERY item '" + item.name + "' cannot be a built-in.", item.line, item.column);
        if (item.location != -1) error("RAY-QUERY item '" + item.name + "' cannot have a LOCATION.", item.line, item.column);
        if (!item.children.empty()) error("RAY-QUERY item '" + item.name + "' cannot have subordinate items.", item.line, item.column);
        requiredCapabilities.insert(spirv::CapabilityRayQueryKHR);
    }

    if (item.isTypedef) {
        if (currentSection != SectionType::LINKAGE) {
            error("TYPEDEF '" + item.name + "' must be declared in the LINKAGE SECTION.", item.line, item.column);
        }
        if (item.isBased) error("TYPEDEF '" + item.name + "' cannot also be BASED.", item.line, item.column);
        if (!item.typeName.empty()) error("TYPEDEF '" + item.name + "' cannot have a TYPE clause.", item.line, item.column);
        if (item.dataType.baseType != BaseType::UNKNOWN) error("TYPEDEF '" + item.name + "' cannot have a PIC or USAGE clause.", item.line, item.column);
        if (item.initialValue) error("TYPEDEF '" + item.name + "' cannot have a VALUE clause.", item.line, item.column);
        if (item.occursCount > 0 || item.isUnbounded) error("TYPEDEF '" + item.name + "' cannot have an OCCURS clause.", item.line, item.column);
        if (item.isBuiltIn) error("TYPEDEF '" + item.name + "' cannot be a built-in.", item.line, item.column);
        if (item.location != -1) error("TYPEDEF '" + item.name + "' cannot have a LOCATION.", item.line, item.column);
        if (item.children.empty()) error("TYPEDEF '" + item.name + "' must have at least one subordinate field.", item.line, item.column);
        requiredCapabilities.insert(spirv::CapabilityPhysicalStorageBufferAddresses);
        typedefRecords[item.name] = &item;
    } else if (item.isBased) {
        if (currentSection != SectionType::LINKAGE) {
            error("BASED record '" + item.name + "' must be declared in the LINKAGE SECTION.", item.line, item.column);
        }
        if (item.dataType.baseType != BaseType::UNKNOWN) {
            error("BASED record '" + item.name + "' cannot have a PIC or USAGE clause.", item.line, item.column);
        }
        if (item.initialValue) error("BASED record '" + item.name + "' cannot have a VALUE clause.", item.line, item.column);
        if (item.occursCount > 0 || item.isUnbounded) error("BASED record '" + item.name + "' cannot have an OCCURS clause.", item.line, item.column);
        if (item.isBuiltIn) error("BASED record '" + item.name + "' cannot be a built-in.", item.line, item.column);
        if (item.location != -1) error("BASED record '" + item.name + "' cannot have a LOCATION.", item.line, item.column);
        if (!item.typeName.empty()) {
            if (!item.children.empty()) error("BASED record '" + item.name + "' with TYPE '" + item.typeName + "' cannot declare subordinate fields.", item.line, item.column);
            if (item.layout != LayoutType::DEFAULT) error("BASED record '" + item.name + "' with TYPE '" + item.typeName + "' inherits its LAYOUT from the TYPEDEF.", item.line, item.column);
            basedRecordTypes[item.name] = item.typeName;
        } else {
            if (item.children.empty()) error("BASED record '" + item.name + "' must have at least one subordinate field.", item.line, item.column);
            basedRecordTypes[item.name] = item.name;
        }
        requiredCapabilities.insert(spirv::CapabilityPhysicalStorageBufferAddresses);
        basedRecords[item.name] = &item;
    } else {
        if (!item.typeName.empty()) {
            error("TYPE clause on '" + item.name + "' is only valid on BASED records.", item.line, item.column);
        }
        if (item.layout != LayoutType::DEFAULT) {
            error("LAYOUT IS on data item '" + item.name + "' is only valid on BASED records or TYPEDEFs.", item.line, item.column);
        }
    }

    if (item.isUnbounded && !inBasedRecord) {
        error("OCCURS UNBOUNDED TIMES on '" + item.name + "' is only valid on a subordinate field of a BASED record.", item.line, item.column);
    }

    if (item.isPointer) {
        if (currentSection != SectionType::FILE_SECTION && currentSection != SectionType::WORKING_STORAGE && !inBasedRecord) {
            error("POINTER item '" + item.name + "' must be declared in FILE SECTION, WORKING-STORAGE SECTION, or a BASED record.", item.line, item.column);
        }
        if (item.initialValue) error("POINTER item '" + item.name + "' cannot have a VALUE clause.", item.line, item.column);
        if (item.isBuiltIn) error("POINTER item '" + item.name + "' cannot be a built-in.", item.line, item.column);
        if (item.location != -1) error("POINTER item '" + item.name + "' cannot have a LOCATION.", item.line, item.column);
        if (item.interpolation != InterpolationMode::NONE) error("POINTER item '" + item.name + "' cannot have INTERPOLATION.", item.line, item.column);
        if (!item.children.empty()) error("POINTER item '" + item.name + "' cannot have subordinate items.", item.line, item.column);
        requiredCapabilities.insert(spirv::CapabilityPhysicalStorageBufferAddresses);
        pointerItems.push_back(&item);
    }

    Symbol& sym = symbolTable[item.name];
    sym.name = item.name;
    sym.type = item.dataType;
    sym.occursCount = item.occursCount;
    sym.isBased = item.isBased;
    sym.isUnbounded = item.isUnbounded;
    if (item.isBuiltIn) sym.isBuiltIn = true;
    sym.location = item.location;
    sym.interpolation = item.interpolation;
    
    if (item.isInput) sym.storageClass = spirv::StorageClassInput;
    else if (item.isOutput) sym.storageClass = spirv::StorageClassOutput;
    else if (item.isBased || item.isTypedef || inBasedRecord) sym.storageClass = spirv::StorageClassPhysicalStorageBuffer;
    else if (currentSection == SectionType::WORKING_STORAGE) sym.storageClass = spirv::StorageClassPrivate;
    else if (currentSection == SectionType::LOCAL_STORAGE) sym.storageClass = spirv::StorageClassWorkgroup;
    else if (currentSection == SectionType::LINKAGE) sym.storageClass = spirv::StorageClassUniform; 

    // Validate Built-in interface
    if (sym.isBuiltIn && !sym.hardwareName.empty()) {
        if (builtInTable.count(sym.hardwareName)) {
            const auto& info = builtInTable.at(sym.hardwareName);
            if (!info.isConstant) {
                if (info.stageInterfaces.count(shaderStage)) {
                    spirv::StorageClass requiredSC = info.stageInterfaces.at(shaderStage);
                    if (sym.storageClass != requiredSC && 
                        sym.storageClass != spirv::StorageClassPrivate &&
                        sym.storageClass != spirv::StorageClassUniform) {
                        std::string requiredSection = (requiredSC == spirv::StorageClassInput) ? "INPUT SECTION" : "OUTPUT SECTION";
                        throw std::runtime_error("Hardware built-in '" + sym.hardwareName + "' must be declared in the " + requiredSection + ", WORKING-STORAGE SECTION, or LINKAGE SECTION");
                    }
                }
            }
        }
    }

    // Validate Interpolation
    if (sym.interpolation != InterpolationMode::NONE) {
        if (shaderStage != ShaderStage::FRAGMENT) {
            throw std::runtime_error("Interpolation qualifiers are only valid in FRAGMENT shaders: " + item.name);
        }
        if (sym.storageClass != spirv::StorageClassInput) {
            throw std::runtime_error("Interpolation qualifiers are only valid on INPUT variables: " + item.name);
        }
    }

    if (item.dataType.matrixRows > 0) {
        requiredCapabilities.insert(spirv::CapabilityMatrix);
    }
    
    bool prevInBased = inBasedRecord;
    if (item.isBased || item.isTypedef) {
        inBasedRecord = true;
        for (size_t i = 0; i < item.children.size(); ++i) {
            const auto& child = item.children[i];
            if (child->isUnbounded) {
                if (i + 1 != item.children.size()) {
                    std::string kind = item.isTypedef ? "TYPEDEF" : "BASED record";
                    error("OCCURS UNBOUNDED TIMES field '" + child->name + "' must be the last member of " + kind + " '" + item.name + "'.", child->line, child->column);
                }
                symbolTable[item.name].hasUnboundedMember = true;
            }
            visitDataItem(*child);
        }
        inBasedRecord = prevInBased;
    } else {
        for (const auto& child : item.children) {
            visitDataItem(*child);
        }
    }
}

const DataItemNode* SemanticAnalyzer::getBasedLayoutNode(const std::string& recordName) const {
    auto it = basedRecordTypes.find(recordName);
    if (it == basedRecordTypes.end()) return nullptr;
    const std::string& canonical = it->second;
    if (typedefRecords.count(canonical)) return typedefRecords.at(canonical);
    if (basedRecords.count(canonical)) return basedRecords.at(canonical);
    return nullptr;
}

void SemanticAnalyzer::validatePointerTargets() {
    for (const auto& [name, item] : basedRecords) {
        if (!item->typeName.empty()) {
            if (!typedefRecords.count(item->typeName)) {
                error("BASED record '" + name + "' references unknown TYPEDEF '" + item->typeName + "'.", item->line, item->column);
            }
            symbolTable[name].hasUnboundedMember = symbolTable[item->typeName].hasUnboundedMember;
        }
    }
    for (const auto* item : pointerItems) {
        if (item->pointerTo.empty()) continue; // Untyped USAGE IS POINTER
        bool validTypedef = typedefRecords.count(item->pointerTo) > 0;
        bool validStandaloneBased = basedRecords.count(item->pointerTo) > 0 && basedRecords.at(item->pointerTo)->typeName.empty();
        if (!validTypedef && !validStandaloneBased) {
            if (basedRecords.count(item->pointerTo)) {
                error("POINTER item '" + item->name + "' should target TYPEDEF '" + basedRecords.at(item->pointerTo)->typeName + "' rather than BASED instance '" + item->pointerTo + "'.", item->line, item->column);
            }
            error("POINTER item '" + item->name + "' targets '" + item->pointerTo + "', which is not a declared BASED record or TYPEDEF.", item->line, item->column);
        }
    }
}

void SemanticAnalyzer::visitStatement(const StatementNode& stmt) {
    if (auto read = dynamic_cast<const ReadNode*>(&stmt)) validateRead(*read);
    else if (auto write = dynamic_cast<const WriteNode*>(&stmt)) validateWrite(*write);
    else if (auto atomic = dynamic_cast<const AtomicOpNode*>(&stmt)) validateAtomicOp(*atomic);
    else if (auto cohort = dynamic_cast<const CohortOpNode*>(&stmt)) validateCohortOp(*cohort);
    else if (auto ifStmt = dynamic_cast<const IfStatementNode*>(&stmt)) {
        auto condType = getExpressionType(*ifStmt->condition);
        if (condType.baseType != BaseType::BOOL) {
            throw std::runtime_error("IF condition must be a boolean expression");
        }
        for (const auto& s : ifStmt->thenBranch) visitStatement(*s);
        for (const auto& s : ifStmt->elseBranch) visitStatement(*s);
    }
    else if (auto evalStmt = dynamic_cast<const EvaluateStatementNode*>(&stmt)) {
        auto selType = getExpressionType(*evalStmt->selector);
        if ((selType.baseType != BaseType::INT && selType.baseType != BaseType::UINT) ||
            selType.vectorSize != 0 || selType.matrixRows != 0) {
            error("EVALUATE selector must be a scalar integer (INT or UINT).", evalStmt->line, evalStmt->column);
        }
        std::set<int64_t> seenValues;
        for (const auto& c : evalStmt->cases) {
            for (int64_t v : c.values) {
                if (!seenValues.insert(v).second) {
                    error("Duplicate WHEN value " + std::to_string(v) + " in EVALUATE statement.", evalStmt->line, evalStmt->column);
                }
            }
            for (const auto& s : c.body) visitStatement(*s);
        }
        for (const auto& s : evalStmt->otherBranch) visitStatement(*s);
    }
    else if (auto call = dynamic_cast<const PerformParagraphNode*>(&stmt)) {
        if (!paragraphs.count(call->paragraphName)) {
            error("PERFORM of unknown paragraph '" + call->paragraphName + "'.", call->line, call->column);
        }
        performEdges[currentParagraph].insert(call->paragraphName);
    }
    else if (auto perf = dynamic_cast<const PerformStatementNode*>(&stmt)) {
        if (perf->varyingVar) {
            getExpressionType(*perf->varyingVar);
            getExpressionType(*perf->fromExpr);
            getExpressionType(*perf->byExpr);
        }
        if (perf->untilExpr) {
            auto condType = getExpressionType(*perf->untilExpr);
            if (condType.baseType != BaseType::BOOL) {
                throw std::runtime_error("PERFORM UNTIL condition must be a boolean expression");
            }
        }
        for (const auto& s : perf->body) visitStatement(*s);
    }
    else if (auto move = dynamic_cast<const MoveNode*>(&stmt)) validateMove(*move);
    else if (auto setAddr = dynamic_cast<const SetAddressNode*>(&stmt)) validateSetAddress(*setAddr);
    else if (auto call = dynamic_cast<const CallNode*>(&stmt)) validateCall(*call);
    else if (auto sync = dynamic_cast<const SyncStatementNode*>(&stmt)) validateSync(*sync);
    else if (auto inquire = dynamic_cast<const InquireStatementNode*>(&stmt)) validateInquire(*inquire);
    else if (auto discard = dynamic_cast<const DiscardNode*>(&stmt)) validateDiscard(*discard);
    else if (auto interp = dynamic_cast<const InterpolateNode*>(&stmt)) validateInterpolate(*interp);
    else if (auto start = dynamic_cast<const RayQueryStartNode*>(&stmt)) validateRayQueryStart(*start);
    else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(&stmt)) {
        requireRayQuery(rqRead->queryName, "READ ... NEXT");
        for (const auto& s : rqRead->atEnd) visitStatement(*s);
        for (const auto& s : rqRead->notAtEnd) visitStatement(*s);
    }
    else if (auto confirm = dynamic_cast<const RayQueryConfirmNode*>(&stmt)) requireRayQuery(confirm->queryName, "CONFIRM");
    else if (auto terminate = dynamic_cast<const RayQueryTerminateNode*>(&stmt)) requireRayQuery(terminate->queryName, "TERMINATE");
    else if (auto generate = dynamic_cast<const RayQueryGenerateNode*>(&stmt)) {
        requireRayQuery(generate->queryName, "GENERATE");
        DataType t = getExpressionType(*generate->hitT);
        if (t.baseType != BaseType::FLOAT || t.vectorSize != 0 || t.matrixRows != 0) {
            error("GENERATE ... AT DISTANCE requires a scalar float.", stmt.line, stmt.column);
        }
    }
    else if (auto comp = dynamic_cast<const ComputeNode*>(&stmt)) {
        DataType src = getExpressionType(*comp->expression);
        DataType dst = getExpressionType(*comp->destination);

        if (src.baseType == BaseType::POINTER || dst.baseType == BaseType::POINTER) {
            error("COMPUTE cannot be used with POINTER types; use MOVE or SET ADDRESS OF.", comp->line, comp->column);
        }

        const ExpressionNode* dest = comp->destination.get();
        while (auto swiz = dynamic_cast<const SwizzleNode*>(dest)) dest = swiz->inner.get();
        if (auto ident = dynamic_cast<const IdentifierNode*>(dest)) {
            const auto& sym = getSymbol(ident->name);
            if (sym.isBuiltIn) {
                bool canWrite = false;
                if (sym.storageClass == spirv::StorageClassOutput) {
                    canWrite = true;
                }
                if (!canWrite) {
                    error("Cannot assign to read-only built-in variable: " + ident->name, 0, 0);
                }
            }
        }

        if (!areTypesCompatible(src, dst)) {
            error("Type mismatch in COMPUTE. Source type " + std::to_string((int)src.baseType) + "v" + std::to_string(src.vectorSize) + " not compatible with destination type " + std::to_string((int)dst.baseType) + "v" + std::to_string(dst.vectorSize), 0, 0);
        }
    }
}

void SemanticAnalyzer::validateRead(const ReadNode& read) {
    if (!symbolTable.count(read.imageName)) {
        error("Read from undeclared resource: " + read.imageName, 0, 0); 
    }
    const auto& sym = getSymbol(read.imageName);
    if (sym.type.baseType == BaseType::RAY_QUERY) {
        error("READ of ray query '" + read.imageName + "' must use READ ... NEXT.", read.line, read.column);
    }
    
    // Check Coordinates
    DataType coordType = getExpressionType(*read.coordinates);
    OrganizationType org = sym.resourceInfo.organization;

    if (read.isFetch) {
        if (coordType.baseType != BaseType::INT) {
            error("FETCH requires integer coordinates.", 0, 0);
        }
    }

    if (read.isProjective) {
        if (read.isFetch || read.isGather) {
            error("PROJECTION cannot be used with FETCH or GATHER.", 0, 0);
        }
        if (org == OrganizationType::IMAGE_CUBE || org == OrganizationType::TEXTURE_CUBE || org == OrganizationType::STORAGE_CUBE ||
            org == OrganizationType::IMAGE_CUBE_ARRAY || org == OrganizationType::TEXTURE_CUBE_ARRAY || org == OrganizationType::STORAGE_CUBE_ARRAY) {
            error("Projective texturing is not supported for CUBE images.", 0, 0);
        }
        int stdSize = getExpectedCoordinateSize(org);
        int expectedProjSize = (stdSize == 0) ? 2 : stdSize + 1;
        if (coordType.vectorSize != expectedProjSize) {
            error("Projective READ requires " + std::to_string(expectedProjSize) + " coordinates, but got " + std::to_string(coordType.vectorSize), 0, 0);
        }
    } else {
        int expectedSize = getExpectedCoordinateSize(org);
        if (coordType.vectorSize != expectedSize) {
            std::string expectedStr = (expectedSize == 0) ? "scalar" : "v" + std::to_string(expectedSize);
            error("Image read for this organization requires " + expectedStr + " coordinates, but got vector size " + std::to_string(coordType.vectorSize), 0, 0);
        }
    }

    // Check Target
    DataType targetType = getExpressionType(*read.target);
    
    if (read.isGather) {
        if (targetType.vectorSize != 4) {
            error("GATHER target must be a vec4.", 0, 0);
        }
        if (read.component) {
            getExpressionType(*read.component);
        }
    } else {
        if (read.compareValue) {
            if (targetType.vectorSize != 0) {
                error("READ with COMPARING must INTO a scalar target.", 0, 0);
            }
        } else if (!areTypesCompatible(sym.resourceInfo.recordType, targetType)) {
            error("Type mismatch in READ. Image record type (" + std::to_string((int)sym.resourceInfo.recordType.baseType) + ", v" + std::to_string(sym.resourceInfo.recordType.vectorSize) + 
                  ") does not match target (" + std::to_string((int)targetType.baseType) + ", v" + std::to_string(targetType.vectorSize) + ")", 0, 0);
        }
    }

    if (read.compareValue) {
        if (read.isFetch || read.isGather) {
            error("COMPARING cannot be used with FETCH or GATHER.", 0, 0);
        }
        DataType cv = getExpressionType(*read.compareValue);
        if (cv.vectorSize != 0 || cv.baseType != BaseType::FLOAT) {
            error("Comparison value must be a scalar float.", 0, 0);
        }
    }
    
    if (read.lod) {
        visitNode(*read.lod);
    }

    if (read.gradX || read.gradY) {
        if (!read.gradX || !read.gradY) {
            error("Both GRADIENTS (X and Y) must be provided.", 0, 0);
        }
        if (read.isFetch || read.isGather) {
            error("GRADIENTS cannot be used with FETCH or GATHER.", 0, 0);
        }
        if (read.lod) {
            error("Cannot specify both GRADIENTS and AT LOD in the same READ statement.", 0, 0);
        }
        DataType gx = getExpressionType(*read.gradX);
        DataType gy = getExpressionType(*read.gradY);
        int expectedGradDim = getExpectedGradientSize(org);
        if (gx.vectorSize != expectedGradDim || gy.vectorSize != expectedGradDim) {
            error("Gradients must match image dimensionality.", 0, 0);
        }
        if (gx.baseType != BaseType::FLOAT || gy.baseType != BaseType::FLOAT) {
            error("Gradients must be of float type.", 0, 0);
        }
    }

    if (read.lodBias) {
        if (shaderStage != ShaderStage::FRAGMENT) {
            error("WITH BIAS is only supported in the FRAGMENT stage.", 0, 0);
        }
        if (read.lod || read.gradX || read.gradY || read.isFetch) {
            error("WITH BIAS cannot be used with explicit LOD, GRADIENTS, or FETCH.", 0, 0);
        }
        DataType biasType = getExpressionType(*read.lodBias);
        if (biasType.baseType != BaseType::FLOAT || biasType.vectorSize != 0) {
            error("LOD bias must be a scalar float.", 0, 0);
        }
    }
}

void SemanticAnalyzer::validateWrite(const WriteNode& write) {
    if (!symbolTable.count(write.imageName)) {
        error("Write to undeclared resource: " + write.imageName, 0, 0);
    }
    const auto& sym = getSymbol(write.imageName);
    if (sym.resourceInfo.organization < OrganizationType::STORAGE_1D || sym.resourceInfo.organization > OrganizationType::STORAGE_CUBE_ARRAY) {
        error("WRITE statement only supported for STORAGE resources.", 0, 0);
    }

    // Check Coordinates
    DataType coordType = getExpressionType(*write.coordinates);
    int expectedSize = getExpectedCoordinateSize(sym.resourceInfo.organization);
    if (coordType.vectorSize != expectedSize) {
        std::string expectedStr = (expectedSize == 0) ? "scalar" : "v" + std::to_string(expectedSize);
        error("Image write for this organization requires " + expectedStr + " coordinates, but got vector size " + std::to_string(coordType.vectorSize), 0, 0);
    }

    DataType sourceType = getExpressionType(*write.source);
    if (!areTypesCompatible(sourceType, sym.resourceInfo.recordType)) {
        error("Type mismatch in WRITE. Source type does not match image record format.", 0, 0);
    }
}

void SemanticAnalyzer::validateAtomicOp(const AtomicOpNode& atomic) {
    DataType targetType = {BaseType::UNKNOWN, 0, 0, 0};
    bool isImage = false;
    OrganizationType org = OrganizationType::UNKNOWN;

    if (auto ident = dynamic_cast<const IdentifierNode*>(atomic.target.get())) {
        if (symbolTable.count(ident->name)) {
            const auto& sym = getSymbol(ident->name);
            if (sym.isResource && sym.resourceInfo.organization >= OrganizationType::STORAGE_1D && sym.resourceInfo.organization <= OrganizationType::STORAGE_CUBE_ARRAY) {
                isImage = true;
                org = sym.resourceInfo.organization;
                targetType = {sym.resourceInfo.sampledType, 0, 0, 0};
            }
        }
    }

    if (!isImage) {
        targetType = getExpressionType(*atomic.target);
    }

    if (isImage) {
        if (!atomic.coordinates) {
            error("Atomic operation on image requires AT [coords] clause.", 0, 0);
        }
        DataType coordType = getExpressionType(*atomic.coordinates);
        int expectedSize = getExpectedCoordinateSize(org);
        if (coordType.vectorSize != expectedSize) {
            std::string expectedStr = (expectedSize == 0) ? "scalar" : "v" + std::to_string(expectedSize);
            error("Atomic operation for this organization requires " + expectedStr + " coordinates, but got vector size " + std::to_string(coordType.vectorSize), 0, 0);
        }
    } else {
        if (atomic.coordinates) {
            error("Atomic operation on non-image target does not support AT [coords] clause.", 0, 0);
        }
    }

    if (targetType.baseType != BaseType::INT && targetType.baseType != BaseType::UINT) {
        error("Atomic operations require integer target.", 0, 0);
    }
    
    if (targetType.vectorSize != 0) {
        error("Atomic operations only supported for scalar integer targets.", 0, 0);
    }

    DataType valType = getExpressionType(*atomic.value);
    if (valType.baseType != targetType.baseType) {
        if (!((valType.baseType == BaseType::INT || valType.baseType == BaseType::UINT) &&
              (targetType.baseType == BaseType::INT || targetType.baseType == BaseType::UINT))) {
            error("Value type must match target type in atomic operation.", 0, 0);
        }
    }
    
    if (atomic.comparator) {
        DataType compType = getExpressionType(*atomic.comparator);
        if (compType.baseType != targetType.baseType) {
            if (!((compType.baseType == BaseType::INT || compType.baseType == BaseType::UINT) &&
                  (targetType.baseType == BaseType::INT || targetType.baseType == BaseType::UINT))) {
                error("Comparator type must match target type in ATOMIC-COMPARE-EXCHANGE.", 0, 0);
            }
        }
    }
    
    if (atomic.destination) {
        DataType destType = getExpressionType(*atomic.destination);
        if (!areTypesCompatible(targetType, destType)) {
            error("GIVING target type is not compatible with atomic operation result type.", 0, 0);
        }
    }
}

void SemanticAnalyzer::validateCohortOp(const CohortOpNode& cohort) {
    requiredCapabilities.insert(spirv::CapabilityGroupNonUniform);
    
    DataType valType = {BaseType::UNKNOWN, 0, 0, 0};
    if (cohort.value) {
        valType = getExpressionType(*cohort.value);
    }

    switch (cohort.opType) {
        case CohortOpType::SUM:
        case CohortOpType::PRODUCT:
        case CohortOpType::MIN:
        case CohortOpType::MAX:
        case CohortOpType::AND:
        case CohortOpType::OR:
        case CohortOpType::XOR:
            requiredCapabilities.insert(spirv::CapabilityGroupNonUniformArithmetic);
            break;
        case CohortOpType::BALLOT:
            requiredCapabilities.insert(spirv::CapabilityGroupNonUniformBallot);
            break;
        case CohortOpType::BROADCAST:
        case CohortOpType::BROADCAST_FIRST:
            requiredCapabilities.insert(spirv::CapabilityGroupNonUniformBallot);
            break;
        case CohortOpType::ANY:
        case CohortOpType::ALL:
            requiredCapabilities.insert(spirv::CapabilityGroupNonUniformVote);
            break;
        case CohortOpType::ELECT:
            break;
    }

    DataType destType = getExpressionType(*cohort.destination);
    
    if (cohort.opType == CohortOpType::ELECT || cohort.opType == CohortOpType::ANY || cohort.opType == CohortOpType::ALL) {
        if (destType.baseType != BaseType::BOOL) {
            error("Cohort query (ELECT, ANY, ALL) requires boolean target.", 0, 0);
        }
    } else if (cohort.opType == CohortOpType::BALLOT) {
        if (destType.baseType != BaseType::UINT || destType.vectorSize != 4) {
            error("Cohort BALLOT requires PIC UV(4) target.", 0, 0);
        }
    } else {
        if (!areTypesCompatible(valType, destType)) {
             error("Cohort operation result type is not compatible with GIVING target.", 0, 0);
        }
    }
}

void SemanticAnalyzer::validateMove(const MoveNode& move) {
    DataType src = getExpressionType(*move.source);
    DataType dst = getExpressionType(*move.destination);

    const ExpressionNode* dest = move.destination.get();
    while (auto swiz = dynamic_cast<const SwizzleNode*>(dest)) dest = swiz->inner.get();
    if (auto ident = dynamic_cast<const IdentifierNode*>(dest)) {
        const auto& sym = getSymbol(ident->name);
        if (sym.isBuiltIn) {
            bool canWrite = false;
            if (sym.storageClass == spirv::StorageClassOutput) {
                canWrite = true;
            }
            if (!canWrite) {
                error("Cannot assign to read-only built-in variable: " + ident->name, 0, 0);
            }
        }
    }

    if (!areTypesCompatible(src, dst)) {
        error("Type mismatch in MOVE. Source type " + std::to_string((int)src.baseType) + "v" + std::to_string(src.vectorSize) + " not compatible with destination type " + std::to_string((int)dst.baseType) + "v" + std::to_string(dst.vectorSize), 0, 0);
    }
}

void SemanticAnalyzer::validateSetAddress(const SetAddressNode& setAddr) {
    if (!basedRecords.count(setAddr.recordName)) {
        error("SET ADDRESS OF target '" + setAddr.recordName + "' is not a declared BASED record.", setAddr.line, setAddr.column);
    }
    const std::string& canonicalType = basedRecordTypes.at(setAddr.recordName);
    DataType exprType = getExpressionType(*setAddr.expr);
    if (setAddr.mode == SetAddressNode::Mode::ASSIGN) {
        if (exprType.baseType != BaseType::POINTER || (!exprType.pointerTo.empty() && exprType.pointerTo != canonicalType)) {
            error("SET ADDRESS OF '" + setAddr.recordName + "' requires a POINTER TO " + canonicalType + ", an untyped POINTER, or NULL.", setAddr.line, setAddr.column);
        }
    } else {
        if (symbolTable[setAddr.recordName].hasUnboundedMember) {
            error("Cannot advance pointer of BASED record '" + setAddr.recordName + "' because it contains an OCCURS UNBOUNDED TIMES array.", setAddr.line, setAddr.column);
        }
        if ((exprType.baseType != BaseType::INT && exprType.baseType != BaseType::UINT) || exprType.vectorSize != 0 || exprType.matrixRows != 0) {
            error("SET ADDRESS OF ... UP/DOWN BY requires a scalar integer offset.", setAddr.line, setAddr.column);
        }
        requiredCapabilities.insert(spirv::CapabilityInt64);
    }
}

bool SemanticAnalyzer::isRelational(TokenType op) {
    return op == TokenType::EQUALS || op == TokenType::EQUAL ||
           op == TokenType::NOT_EQUAL_SYM || op == TokenType::NOT_EQUAL ||
           op == TokenType::GREATER_SYM || op == TokenType::GREATER ||
           op == TokenType::LESS_SYM || op == TokenType::LESS ||
           op == TokenType::GREATER_EQUAL_SYM || op == TokenType::GREATER_EQUAL ||
           op == TokenType::LESS_EQUAL_SYM || op == TokenType::LESS_EQUAL;
}

bool SemanticAnalyzer::isBitwise(TokenType op) {
    return op == TokenType::BIT_AND || op == TokenType::BIT_OR || op == TokenType::BIT_XOR ||
           op == TokenType::BIT_LSHIFT || op == TokenType::BIT_RSHIFT;
}

DataType SemanticAnalyzer::getExpressionType(const ExpressionNode& expr) {
    if (auto ident = dynamic_cast<const IdentifierNode*>(&expr)) {
        const auto& sym = getSymbol(ident->name);
        if (sym.type.baseType == BaseType::RAY_QUERY) {
            error("Ray query '" + ident->name + "' cannot be used as a value; use START, READ ... NEXT, CONFIRM, GENERATE, TERMINATE or INQUIRE.", 0, 0);
        }
        if (sym.isBased || typedefRecords.count(ident->name)) {
            error("BASED record or TYPEDEF '" + ident->name + "' cannot be used as a value; use ADDRESS OF <based-record> or qualify a member.", 0, 0);
        }
        if (ident->subscript) {
            if (sym.occursCount == 0) {
                error("Cannot subscript non-array variable: " + ident->name, 0, 0);
            }
            DataType subType = getExpressionType(*ident->subscript);
            if (subType.baseType != BaseType::INT && subType.baseType != BaseType::UINT) {
                error("Subscript must be an integer.", 0, 0);
            }
            DataType type = sym.type;
            type.vectorSize = 0; // It's an element access
            return type;
        }
        return sym.type;
    }
    if (auto addr = dynamic_cast<const AddressOfNode*>(&expr)) {
        if (!basedRecords.count(addr->recordName)) {
            error("ADDRESS OF target '" + addr->recordName + "' is not a declared BASED record.", addr->line, addr->column);
        }
        DataType ptrType;
        ptrType.baseType = BaseType::POINTER;
        ptrType.pointerTo = basedRecordTypes.at(addr->recordName);
        return ptrType;
    }
    if (dynamic_cast<const NullLiteralNode*>(&expr)) {
        requiredCapabilities.insert(spirv::CapabilityPhysicalStorageBufferAddresses);
        requiredCapabilities.insert(spirv::CapabilityInt64);
        return {BaseType::POINTER, 0, 0, 0, ""};
    }
    if (auto pcast = dynamic_cast<const PointerCastNode*>(&expr)) {
        bool validTypedef = typedefRecords.count(pcast->targetName) > 0;
        bool validStandaloneBased = basedRecords.count(pcast->targetName) > 0 && basedRecords.at(pcast->targetName)->typeName.empty();
        if (!validTypedef && !validStandaloneBased) {
            if (basedRecords.count(pcast->targetName)) {
                error("POINTER-TO target should be TYPEDEF '" + basedRecords.at(pcast->targetName)->typeName + "' rather than BASED instance '" + pcast->targetName + "'.", pcast->line, pcast->column);
            }
            error("POINTER-TO target '" + pcast->targetName + "' is not a declared BASED record or TYPEDEF.", pcast->line, pcast->column);
        }
        DataType inner = getExpressionType(*pcast->expr);
        if (inner.baseType != BaseType::POINTER) {
            error("POINTER-TO requires a POINTER operand.", pcast->line, pcast->column);
        }
        return {BaseType::POINTER, 0, 0, 0, pcast->targetName};
    }
    if (auto qident = dynamic_cast<const QualifiedIdentifierNode*>(&expr)) {
        if (auto parentIdent = dynamic_cast<const IdentifierNode*>(qident->parent.get())) {
            if (basedRecords.count(parentIdent->name)) {
                const DataItemNode* rec = getBasedLayoutNode(parentIdent->name);
                if (parentIdent->subscript) {
                    if (symbolTable[parentIdent->name].hasUnboundedMember) {
                        error("Cannot index BASED record '" + parentIdent->name + "' because it contains an OCCURS UNBOUNDED TIMES array.", parentIdent->line, parentIdent->column);
                    }
                    DataType subType = getExpressionType(*parentIdent->subscript);
                    if ((subType.baseType != BaseType::INT && subType.baseType != BaseType::UINT) || subType.vectorSize != 0) {
                        error("BASED record subscript must be a scalar integer.", parentIdent->line, parentIdent->column);
                    }
                    requiredCapabilities.insert(spirv::CapabilityInt64);
                }
                const DataItemNode* member = nullptr;
                for (const auto& child : rec->children) {
                    if (child->name == qident->name) {
                        member = child.get();
                        break;
                    }
                }
                if (!member) {
                    error("Member '" + qident->name + "' not found in BASED record '" + parentIdent->name + "'.", qident->line, qident->column);
                }
                if (qident->subscript) {
                    if (member->occursCount == 0 && !member->isUnbounded) {
                        error("Cannot subscript non-array member: " + qident->name, qident->line, qident->column);
                    }
                    DataType subType = getExpressionType(*qident->subscript);
                    if (subType.baseType != BaseType::INT && subType.baseType != BaseType::UINT) {
                        error("Subscript must be an integer.", qident->line, qident->column);
                    }
                    return member->dataType;
                }
                return member->dataType;
            }
        }
        const auto& sym = getSymbol(qident->name);
        if (qident->subscript) {
            if (sym.occursCount == 0) {
                error("Cannot subscript non-array member: " + qident->name, 0, 0);
            }
            DataType subType = getExpressionType(*qident->subscript);
            if (subType.baseType != BaseType::INT && subType.baseType != BaseType::UINT) {
                error("Subscript must be an integer.", 0, 0);
            }
            DataType type = sym.type;
            type.vectorSize = 0; // It's an element access
            return type;
        }
        return sym.type;
    }
    if (auto lit = dynamic_cast<const LiteralNode*>(&expr)) {
        DataType type = {BaseType::FLOAT, 0, 0, 0};
        if (lit->token.type == TokenType::NUMBER && lit->token.lexeme.find('.') == std::string::npos) type.baseType = BaseType::INT;
        return type;
    }
    if (auto swiz = dynamic_cast<const SwizzleNode*>(&expr)) {
        DataType varType = getExpressionType(*swiz->inner);
        if (varType.baseType == BaseType::POINTER) {
            error("Cannot swizzle a POINTER expression.", swiz->line, swiz->column);
        }
        DataType resType = varType;
        resType.vectorSize = (int)swiz->components.size();
        if (resType.vectorSize == 1) resType.vectorSize = 0;
        return resType;
    }
    if (auto vec = dynamic_cast<const VectorLiteralNode*>(&expr)) {
        DataType res = {BaseType::UNKNOWN, 0, 0, 0};
        int totalSize = 0;
        for (const auto& el : vec->elements) {
            DataType et = getExpressionType(*el);
            if (et.baseType == BaseType::POINTER) {
                error("POINTER values cannot be elements of a vector literal.", vec->line, vec->column);
            }
            if (res.baseType == BaseType::UNKNOWN) res.baseType = et.baseType;
            totalSize += (et.vectorSize == 0 ? 1 : et.vectorSize);
        }
        res.vectorSize = (totalSize == 1 ? 0 : totalSize);
        return res;
    }
    if (auto unary = dynamic_cast<const UnaryExpressionNode*>(&expr)) {
        DataType inner = getExpressionType(*unary->expr);
        if (inner.baseType == BaseType::POINTER) {
            error("Unary operators cannot be applied to POINTER values.", unary->line, unary->column);
        }
        if (unary->op == TokenType::NOT) return {BaseType::BOOL, 0, 0, 0};
        if (unary->op == TokenType::BIT_NOT) {
            if (inner.baseType != BaseType::INT && inner.baseType != BaseType::UINT) {
                error("BIT-NOT requires integer operand.", 0, 0);
            }
        }
        return inner;
    }
    if (auto conv = dynamic_cast<const ConversionNode*>(&expr)) {
        DataType inner = getExpressionType(*conv->expr);
        DataType res = inner;
        switch (conv->convType) {
            case TokenType::FLOAT_TO_INT:
                if (inner.baseType != BaseType::FLOAT) error("FLOAT-TO-INT requires float operand.", 0, 0);
                res.baseType = BaseType::INT;
                break;
            case TokenType::FLOAT_TO_UINT:
                if (inner.baseType != BaseType::FLOAT) error("FLOAT-TO-UINT requires float operand.", 0, 0);
                res.baseType = BaseType::UINT;
                break;
            case TokenType::INT_TO_FLOAT:
                if (inner.baseType != BaseType::INT) error("INT-TO-FLOAT requires int operand.", 0, 0);
                res.baseType = BaseType::FLOAT;
                break;
            case TokenType::UINT_TO_FLOAT:
                if (inner.baseType != BaseType::UINT) error("UINT-TO-FLOAT requires uint operand.", 0, 0);
                res.baseType = BaseType::FLOAT;
                break;
            case TokenType::INT_TO_UINT:
                if (inner.baseType != BaseType::INT) error("INT-TO-UINT requires int operand.", 0, 0);
                res.baseType = BaseType::UINT;
                break;
            case TokenType::UINT_TO_INT:
                if (inner.baseType != BaseType::UINT) error("UINT-TO-INT requires uint operand.", 0, 0);
                res.baseType = BaseType::INT;
                break;
            case TokenType::FLOAT_TO_BITS:
                if (inner.baseType != BaseType::FLOAT) error("FLOAT-TO-BITS requires float operand.", 0, 0);
                res.baseType = BaseType::UINT;
                break;
            case TokenType::BITS_TO_FLOAT:
                if (inner.baseType != BaseType::UINT && inner.baseType != BaseType::INT) error("BITS-TO-FLOAT requires int or uint operand.", 0, 0);
                res.baseType = BaseType::FLOAT;
                break;
            default:
                break;
        }
        return res;
    }
    if (auto binary = dynamic_cast<const BinaryExpressionNode*>(&expr)) {
        DataType left = getExpressionType(*binary->left);
        DataType right = getExpressionType(*binary->right);

        if (left.baseType == BaseType::POINTER || right.baseType == BaseType::POINTER) {
            bool isEq = (binary->op == TokenType::EQUALS || binary->op == TokenType::EQUAL ||
                         binary->op == TokenType::NOT_EQUAL || binary->op == TokenType::NOT_EQUAL_SYM);
            if (!isEq) {
                error("Only equality (= and <>) comparisons are allowed on POINTER values.", binary->line, binary->column);
            }
            if (left.baseType != BaseType::POINTER || right.baseType != BaseType::POINTER) {
                error("Cannot compare a POINTER value with a non-POINTER value.", binary->line, binary->column);
            }
            if (!left.pointerTo.empty() && !right.pointerTo.empty() && left.pointerTo != right.pointerTo) {
                error("Cannot compare incompatible POINTER types (POINTER TO " + left.pointerTo + " vs POINTER TO " + right.pointerTo + "); use POINTER-TO to cast explicitly.", binary->line, binary->column);
            }
            requiredCapabilities.insert(spirv::CapabilityInt64);
            return {BaseType::BOOL, 0, 0, 0};
        }

        if (isRelational(binary->op) || binary->op == TokenType::AND || binary->op == TokenType::OR) {
            return {BaseType::BOOL, 0, 0, 0};
        }

        if (binary->op == TokenType::STAR) {
            // Matrix-Vector Multiplication
            if (left.matrixRows > 0 && right.matrixRows == 0 && right.vectorSize > 0) {
                if (left.matrixCols != (right.vectorSize == 0 ? 1 : right.vectorSize)) {
                    error("Matrix column count must match vector size for multiplication.", 0, 0);
                }
                return {left.baseType, left.matrixRows, 0, 0};
            }
            // Vector-Matrix Multiplication
            if (left.matrixRows == 0 && left.vectorSize > 0 && right.matrixRows > 0) {
                if (left.vectorSize != right.matrixRows) {
                    error("Vector size must match matrix row count for multiplication.", 0, 0);
                }
                return {left.baseType, right.matrixCols, 0, 0};
            }
            // Matrix-Matrix Multiplication
            if (left.matrixRows > 0 && right.matrixRows > 0) {
                if (left.matrixCols != right.matrixRows) {
                    error("Matrix inner dimensions must match for multiplication.", 0, 0);
                }
                return {left.baseType, 0, left.matrixRows, right.matrixCols};
            }
        }

        if (isBitwise(binary->op)) {
            if (left.baseType != BaseType::INT && left.baseType != BaseType::UINT) {
                error("Bitwise operation requires integer operands.", 0, 0);
            }
            if (right.baseType != BaseType::INT && right.baseType != BaseType::UINT) {
                error("Bitwise operation requires integer operands.", 0, 0);
            }
        }
        // Scalar op vector (in either order) produces the vector type.
        if (left.vectorSize == 0 && left.matrixRows == 0 && right.vectorSize > 0) return right;
        return left; 
    }
    return {BaseType::UNKNOWN, 0, 0, 0};
}

static std::set<std::string> supportedGlslOps = {
    "ROUND", "TRUNC", "ABS", "SIGN", "FLOOR", "CEIL", "FRACT",
    "SIN", "COS", "TAN", "ASIN", "ACOS", "ATAN",
    "POW", "EXP", "LOG", "SQRT", "INVERSESQRT",
    "MIN", "MAX", "CLAMP", "MIX", "STEP", "SMOOTHSTEP",
    "LENGTH", "DISTANCE", "CROSS", "NORMALIZE", "FACEFORWARD",
    "REFLECT", "REFRACT",
    "FREXP", "MODF"
};

static std::set<std::string> derivativeOps = {
    "DERIVATIVE-X", "DERIVATIVE-Y", "TOTAL-DERIVATIVE",
    "DERIVATIVE-X-FINE", "DERIVATIVE-Y-FINE", "TOTAL-DERIVATIVE-FINE",
    "DERIVATIVE-X-COARSE", "DERIVATIVE-Y-COARSE", "TOTAL-DERIVATIVE-COARSE"
};

void SemanticAnalyzer::validateCall(const CallNode& call) {
    std::string fullName = call.functionName;
    std::string name = fullName;
    size_t lastDot = name.find_last_of('.');
    bool hasQualifier = (lastDot != std::string::npos);
    if (hasQualifier) name = name.substr(lastDot + 1);
    std::transform(name.begin(), name.end(), name.begin(), ::toupper);

    std::cerr << "Validating call: " << fullName << " (name: " << name << ", hasQualifier: " << hasQualifier << ")" << std::endl;

    if (!hasQualifier && derivativeOps.count(name)) {
        if (shaderStage != ShaderStage::FRAGMENT) {
            error("Derivative instructions are only valid in the FRAGMENT stage.", 0, 0);
        }
        if (call.arguments.size() != 1) {
            error("Derivative instructions expect exactly one argument.", 0, 0);
        }
        DataType argType = getExpressionType(*call.arguments[0]);
        if (argType.baseType != BaseType::FLOAT) {
            error("Derivative instructions require floating-point arguments.", 0, 0);
        }
    } else if (!hasQualifier && name == "DOT") {
        if (call.arguments.size() != 2 || call.destinations.size() != 1) {
            error("DOT expects two arguments and one GIVING target.", 0, 0);
        }
        DataType a = getExpressionType(*call.arguments[0]);
        DataType b = getExpressionType(*call.arguments[1]);
        if (a.baseType != BaseType::FLOAT || b.baseType != BaseType::FLOAT ||
            a.vectorSize == 0 || a.vectorSize != b.vectorSize || a.matrixRows != 0 || b.matrixRows != 0) {
            error("DOT requires two float vectors of the same size.", 0, 0);
        }
        DataType dest = getExpressionType(*call.destinations[0]);
        if (dest.baseType != BaseType::FLOAT || dest.vectorSize != 0 || dest.matrixRows != 0) {
            error("DOT requires a scalar float GIVING target.", 0, 0);
        }
    } else {
        if (supportedGlslOps.find(name) == supportedGlslOps.end()) {
            error("Unsupported GLSL instruction: " + name, 0, 0); 
        }
    }

    for (const auto& arg : call.arguments) {
        getExpressionType(*arg);
    }
    for (const auto& dest : call.destinations) {
        getExpressionType(*dest);
    }
}

bool SemanticAnalyzer::areTypesCompatible(const DataType& source, const DataType& target) {
    if (source.baseType == BaseType::POINTER || target.baseType == BaseType::POINTER) {
        if (source.baseType != BaseType::POINTER || target.baseType != BaseType::POINTER) return false;
        return source.pointerTo == target.pointerTo || source.pointerTo.empty() || target.pointerTo.empty();
    }
    if (source.baseType != target.baseType) {
        // Allow INT and UINT to be compatible
        bool isSourceInt = (source.baseType == BaseType::INT || source.baseType == BaseType::UINT);
        bool isTargetInt = (target.baseType == BaseType::INT || target.baseType == BaseType::UINT);
        if (!(isSourceInt && isTargetInt)) return false;
    }
    if (source.matrixRows != target.matrixRows) return false;
    if (source.matrixCols != target.matrixCols) return false;
    if (source.vectorSize == target.vectorSize) return true;
    if (source.vectorSize == 0) return true; // Scalar can splat to vector
    return false;
}

int SemanticAnalyzer::getExpectedCoordinateSize(OrganizationType org) {
    if (org == OrganizationType::IMAGE_1D || org == OrganizationType::TEXTURE_1D || org == OrganizationType::STORAGE_1D) return 0; // scalar
    if (org == OrganizationType::IMAGE_2D || org == OrganizationType::TEXTURE_2D || org == OrganizationType::STORAGE_2D) return 2;
    if (org == OrganizationType::IMAGE_3D || org == OrganizationType::TEXTURE_3D || org == OrganizationType::STORAGE_3D) return 3;
    if (org == OrganizationType::IMAGE_1D_ARRAY || org == OrganizationType::TEXTURE_1D_ARRAY || org == OrganizationType::STORAGE_1D_ARRAY) return 2;
    if (org == OrganizationType::IMAGE_2D_ARRAY || org == OrganizationType::TEXTURE_2D_ARRAY || org == OrganizationType::STORAGE_2D_ARRAY) return 3;
    if (org == OrganizationType::IMAGE_CUBE || org == OrganizationType::TEXTURE_CUBE || org == OrganizationType::STORAGE_CUBE) return 3;
    if (org == OrganizationType::IMAGE_CUBE_ARRAY || org == OrganizationType::TEXTURE_CUBE_ARRAY || org == OrganizationType::STORAGE_CUBE_ARRAY) return 4;
    return 2; // Default
}

void SemanticAnalyzer::validateSync(const SyncStatementNode& sync) {
    // Basic validation: SYNC WORKGROUP is always valid in our compute shaders for now.
}


int SemanticAnalyzer::getExpectedGradientSize(OrganizationType org) {
    if (org == OrganizationType::IMAGE_1D || org == OrganizationType::TEXTURE_1D || org == OrganizationType::STORAGE_1D) return 0;
    if (org == OrganizationType::IMAGE_1D_ARRAY || org == OrganizationType::TEXTURE_1D_ARRAY || org == OrganizationType::STORAGE_1D_ARRAY) return 0;
    if (org == OrganizationType::IMAGE_2D || org == OrganizationType::TEXTURE_2D || org == OrganizationType::STORAGE_2D) return 2;
    if (org == OrganizationType::IMAGE_2D_ARRAY || org == OrganizationType::TEXTURE_2D_ARRAY || org == OrganizationType::STORAGE_2D_ARRAY) return 2;
    if (org == OrganizationType::IMAGE_3D || org == OrganizationType::TEXTURE_3D || org == OrganizationType::STORAGE_3D) return 3;
    if (org == OrganizationType::IMAGE_CUBE || org == OrganizationType::TEXTURE_CUBE || org == OrganizationType::STORAGE_CUBE) return 3;
    if (org == OrganizationType::IMAGE_CUBE_ARRAY || org == OrganizationType::TEXTURE_CUBE_ARRAY || org == OrganizationType::STORAGE_CUBE_ARRAY) return 3;
    return 2;
}

void SemanticAnalyzer::validateInquire(const InquireStatementNode& inquire) {
    if (inquire.queryType == InquireQueryType::RAY_QUERY) {
        validateRayQueryInquire(inquire);
        return;
    }

    const auto& sym = getSymbol(inquire.resourceName);
    if (sym.type.baseType == BaseType::RAY_QUERY) {
        error("INQUIRE ... FOR SIZE/LEVELS is not valid on ray query '" + inquire.resourceName + "'.", inquire.line, inquire.column);
    }
    
    if (inquire.lod) {
        visitNode(*inquire.lod);
        if (static_cast<int>(sym.resourceInfo.organization) >= static_cast<int>(OrganizationType::STORAGE_1D) && 
            static_cast<int>(sym.resourceInfo.organization) <= static_cast<int>(OrganizationType::STORAGE_CUBE_ARRAY)) {
             error("AT LOD clause not supported for STORAGE resource queries.", 0, 0);
        }
    }
    
    // Check destination type matches dimensions
    DataType destType = getExpressionType(*inquire.destination);
    
    if (inquire.queryType == InquireQueryType::SIZE) {
        int dims = getExpectedCoordinateSize(sym.resourceInfo.organization);
        
        int expectedResultSize = dims;
        if (sym.resourceInfo.organization == OrganizationType::IMAGE_CUBE || sym.resourceInfo.organization == OrganizationType::TEXTURE_CUBE || sym.resourceInfo.organization == OrganizationType::STORAGE_CUBE) {
            expectedResultSize = 2; // Cube is 2D size
        } else if (sym.resourceInfo.organization == OrganizationType::IMAGE_CUBE_ARRAY || sym.resourceInfo.organization == OrganizationType::TEXTURE_CUBE_ARRAY || sym.resourceInfo.organization == OrganizationType::STORAGE_CUBE_ARRAY) {
            expectedResultSize = 3; // CubeArray is 2D size + layers
        }

        if (destType.vectorSize != expectedResultSize) {
            std::string expectedStr = (expectedResultSize == 0) ? "scalar" : "v" + std::to_string(expectedResultSize);
            error("INQUIRE ... FOR SIZE on this resource requires " + expectedStr + " target, but got vector size " + std::to_string(destType.vectorSize), 0, 0);
        }
    } else if (inquire.queryType == InquireQueryType::LEVELS) {
        if (inquire.lod) {
            error("AT LOD clause not supported for LEVELS query.", 0, 0);
        }
        if (destType.vectorSize != 0 || destType.baseType != BaseType::INT) {
            error("INQUIRE ... FOR LEVELS requires a scalar integer target.", 0, 0);
        }
    }
}

void SemanticAnalyzer::validateDiscard(const DiscardNode& discard) {
    if (shaderStage != ShaderStage::FRAGMENT) {
        error("DISCARD statement is only valid in the FRAGMENT stage.", 0, 0);
    }
}

void SemanticAnalyzer::validateInterpolate(const InterpolateNode& interp) {
    if (shaderStage != ShaderStage::FRAGMENT) {
        error("INTERPOLATE statement is only valid in the FRAGMENT stage.", 0, 0);
    }

    requiredCapabilities.insert(spirv::CapabilityInterpolationFunction);

    // 1. Validate Interpolant
    const ExpressionNode* expr = interp.interpolant.get();
    const IdentifierNode* ident = dynamic_cast<const IdentifierNode*>(expr);
    if (!ident) {
        error("Interpolant must be a simple input variable.", 0, 0);
    }

    const auto& sym = getSymbol(ident->name);
    if (sym.storageClass != spirv::StorageClassInput) {
        error("Interpolant must be an INPUT variable: " + ident->name, 0, 0);
    }
    
    if (sym.isBuiltIn) {
         error("Interpolate instructions cannot be used with built-in variables: " + ident->name, 0, 0);
    }

    // 2. Validate AUX arguments
    if (interp.type == InterpolateType::SAMPLE) {
        DataType it = getExpressionType(*interp.sampleIndex);
        if (it.baseType != BaseType::INT || it.vectorSize != 0) {
            error("Interpolate AT SAMPLE requires a scalar integer index.", 0, 0);
        }
    } else if (interp.type == InterpolateType::OFFSET) {
        DataType ot = getExpressionType(*interp.offset);
        if (ot.baseType != BaseType::FLOAT || ot.vectorSize != 2) {
            error("Interpolate AT OFFSET requires a vec2 (FLOATV2) offset.", 0, 0);
        }
    }

    // 3. Validate Destination
    DataType destType = getExpressionType(*interp.destination);
    if (!areTypesCompatible(sym.type, destType)) {
        error("Type mismatch in INTERPOLATE. Interpolant type does not match destination.", 0, 0);
    }
}

const Symbol& SemanticAnalyzer::requireRayQuery(const std::string& name, const std::string& statement) {
    const auto& sym = getSymbol(name);
    if (sym.type.baseType != BaseType::RAY_QUERY) {
        error(statement + " requires a RAY-QUERY item, but '" + name + "' is not one.", 0, 0);
    }
    return sym;
}

void SemanticAnalyzer::validateRayQueryStart(const RayQueryStartNode& start) {
    requireRayQuery(start.queryName, "START");

    const auto& scene = getSymbol(start.sceneName);
    if (!scene.isResource || scene.resourceInfo.organization != OrganizationType::ACCELERATION_STRUCTURE) {
        error("START ... ON requires an ACCELERATION-STRUCTURE file, but '" + start.sceneName + "' is not one.", start.line, start.column);
    }

    auto requireVec3 = [&](const ExpressionNode& e, const std::string& what) {
        DataType t = getExpressionType(e);
        if (t.baseType != BaseType::FLOAT || t.vectorSize != 3 || t.matrixRows != 0) {
            error("START ray " + what + " must be a PIC V(3).", start.line, start.column);
        }
    };
    auto requireFloat = [&](const ExpressionNode& e, const std::string& what) {
        DataType t = getExpressionType(e);
        if (t.baseType != BaseType::FLOAT || t.vectorSize != 0 || t.matrixRows != 0) {
            error("START ray " + what + " must be a scalar float.", start.line, start.column);
        }
    };
    requireVec3(*start.origin, "origin (FROM)");
    requireVec3(*start.direction, "direction (TOWARDS)");
    requireFloat(*start.tMin, "RANGE minimum");
    requireFloat(*start.tMax, "RANGE maximum (THRU)");

    if (start.cullMask) {
        DataType t = getExpressionType(*start.cullMask);
        if ((t.baseType != BaseType::INT && t.baseType != BaseType::UINT) || t.vectorSize != 0) {
            error("CULL-MASK must be a scalar integer.", start.line, start.column);
        }
    }

    // Vulkan forbids these flag combinations.
    uint32_t f = start.rayFlags;
    auto count = [&](std::initializer_list<uint32_t> bits) {
        int n = 0;
        for (uint32_t b : bits) if (f & b) ++n;
        return n;
    };
    if (count({RayFlags::OPAQUE, RayFlags::NO_OPAQUE, RayFlags::CULL_OPAQUE, RayFlags::CULL_NO_OPAQUE}) > 1) {
        error("At most one of OPAQUE, NO-OPAQUE, CULL-OPAQUE and CULL-NO-OPAQUE may be given.", start.line, start.column);
    }
    if (count({RayFlags::CULL_BACK_FACING, RayFlags::CULL_FRONT_FACING}) > 1) {
        error("CULL-BACK-FACING and CULL-FRONT-FACING cannot be combined.", start.line, start.column);
    }
    if (count({RayFlags::SKIP_TRIANGLES, RayFlags::SKIP_AABBS}) > 1) {
        error("SKIP-TRIANGLES and SKIP-AABBS cannot be combined.", start.line, start.column);
    }
    if ((f & RayFlags::SKIP_TRIANGLES) && (f & (RayFlags::CULL_BACK_FACING | RayFlags::CULL_FRONT_FACING))) {
        error("SKIP-TRIANGLES cannot be combined with CULL-BACK-FACING or CULL-FRONT-FACING.", start.line, start.column);
    }
    if (f & (RayFlags::SKIP_TRIANGLES | RayFlags::SKIP_AABBS)) {
        requiredCapabilities.insert(spirv::CapabilityRayTraversalPrimitiveCullingKHR);
    }
}

void SemanticAnalyzer::validateRayQueryInquire(const InquireStatementNode& inquire) {
    requireRayQuery(inquire.resourceName, "INQUIRE FOR " + inquire.rayPropertyName);
    if (inquire.lod) {
        error("AT LOD is not valid for ray query INQUIRE.", inquire.line, inquire.column);
    }

    const std::string& prop = inquire.rayPropertyName;
    bool perRay = false;
    bool candidateOnly = false;
    switch (inquire.rayProperty) {
        case RayQueryProperty::RAY_TMIN:
        case RayQueryProperty::RAY_FLAGS:
        case RayQueryProperty::WORLD_RAY_DIRECTION:
        case RayQueryProperty::WORLD_RAY_ORIGIN:
            perRay = true;
            break;
        case RayQueryProperty::AABB_OPAQUE:
            candidateOnly = true;
            break;
        default:
            break;
    }
    if (perRay && inquire.intersection != RayQueryIntersection::NONE) {
        error("INQUIRE FOR " + prop + " describes the ray and does not take CANDIDATE or COMMITTED.", inquire.line, inquire.column);
    }
    if (candidateOnly && inquire.intersection != RayQueryIntersection::CANDIDATE) {
        error("INQUIRE FOR " + prop + " requires CANDIDATE.", inquire.line, inquire.column);
    }
    if (!perRay && !candidateOnly && inquire.intersection == RayQueryIntersection::NONE) {
        error("INQUIRE FOR " + prop + " requires CANDIDATE or COMMITTED.", inquire.line, inquire.column);
    }

    DataType t = getExpressionType(*inquire.destination);
    bool isScalar = t.vectorSize == 0 && t.matrixRows == 0;
    bool ok = false;
    std::string expected;
    switch (inquire.rayProperty) {
        case RayQueryProperty::TYPE:
        case RayQueryProperty::INSTANCE_CUSTOM_INDEX:
        case RayQueryProperty::INSTANCE_ID:
        case RayQueryProperty::INSTANCE_SBT_OFFSET:
        case RayQueryProperty::GEOMETRY_INDEX:
        case RayQueryProperty::PRIMITIVE_INDEX:
        case RayQueryProperty::RAY_FLAGS:
            ok = isScalar && (t.baseType == BaseType::INT || t.baseType == BaseType::UINT);
            expected = "a scalar integer (PIC I or PIC U)";
            break;
        case RayQueryProperty::DISTANCE:
        case RayQueryProperty::RAY_TMIN:
            ok = isScalar && t.baseType == BaseType::FLOAT;
            expected = "a scalar float";
            break;
        case RayQueryProperty::FRONT_FACE:
        case RayQueryProperty::AABB_OPAQUE:
            ok = isScalar && t.baseType == BaseType::BOOL;
            expected = "a PIC B";
            break;
        case RayQueryProperty::BARYCENTRICS:
            ok = t.baseType == BaseType::FLOAT && t.vectorSize == 2 && t.matrixRows == 0;
            expected = "a PIC V(2)";
            break;
        case RayQueryProperty::OBJECT_RAY_DIRECTION:
        case RayQueryProperty::OBJECT_RAY_ORIGIN:
        case RayQueryProperty::WORLD_RAY_DIRECTION:
        case RayQueryProperty::WORLD_RAY_ORIGIN:
            ok = t.baseType == BaseType::FLOAT && t.vectorSize == 3 && t.matrixRows == 0;
            expected = "a PIC V(3)";
            break;
        case RayQueryProperty::OBJECT_TO_WORLD:
        case RayQueryProperty::WORLD_TO_OBJECT:
            ok = t.baseType == BaseType::FLOAT && t.matrixRows == 3 && t.matrixCols == 4;
            expected = "a PIC M(3,4)";
            break;
        case RayQueryProperty::NONE:
            break;
    }
    if (!ok) {
        error("INQUIRE FOR " + prop + " requires " + expected + " GIVING target.", inquire.line, inquire.column);
    }
}

void SemanticAnalyzer::error(const std::string& message, int line, int column) {
    std::string loc = "";
    if (line > 0) loc = " (line " + std::to_string(line) + ", column " + std::to_string(column) + ")";
    throw std::runtime_error("Semantic Error: " + message + loc);
}

const Symbol& SemanticAnalyzer::getSymbol(const std::string& name) {
    if (symbolTable.count(name)) return symbolTable.at(name);
    error("Undeclared identifier: " + name, 0, 0);
    throw std::runtime_error("Unreachable");
}

} // namespace cobolv
