#include "emitter.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace cobolv {

Emitter::Emitter() {}

uint32_t Emitter::allocateId() {
    return nextId++;
}

std::vector<uint32_t> Emitter::emit(const ProgramNode& program, const std::set<spirv::Capability>& capabilities, bool debugInfoVal, const std::string& sourceFilename) {
    nextId = 1;
    debugInfo = debugInfoVal;
    fileStringId = 0;
    sourceTextId = 0;
    debugSetId = 0;
    debugSourceId = 0;
    debugNoneId = 0;
    uintTypeId = 0;
    compUnitId = 0;
    debugMainFuncId = 0;
    pointerBaseTypeIds.clear();
    debugTypeCache.clear();
    sourceText.clear();
    variableIds.clear();
    variableTypeIds.clear();
    variableDataTypes.clear();
    idStorageClasses.clear();
    typeToDataType.clear();
    baseTypeIds.clear();
    typeCache.clear();
    structTypeCache.clear();
    constantIds.clear();
    imageTypeCache.clear();
    sampledImageTypeCache.clear();
    imageOrgs.clear();
    samplerTypeId = 0;
    pushConstantId = 0;
    pushConstantTypeId = 0;
    pushConstantSelectName = "";
    pushConstantMembers.clear();
    uniformBlocks.clear();
    basedRecords.clear();
    idAlignments.clear();
    timesCounterIds.clear();
    imageMetadata.clear();
    blockDecs.clear();
    usesImageAtomics = false;
    usesPhysicalStorageBuffer = false;
    currentCapabilities.clear();

    capabilityStream.clear();
    extensionStream.clear();
    importStream.clear();
    memoryModelStream.clear();
    entryStream.clear();
    debugStream.clear();
    nameStream.clear();
    annoStream.clear();
    typeStream.clear();
    bodyStream.clear();
    entryPointInterfaces.clear();
    globalVariableIds.clear();
    accelStructTypeId = 0;
    uint64TypeId = 0;
    genericPtrTypeId = 0;

    currentStream = &capabilityStream;
    currentCapabilities = capabilities;
    shaderStage = program.shaderStage;
    spirv14 = currentCapabilities.count(spirv::CapabilityRayQueryKHR) > 0;
    usesPhysicalStorageBuffer = currentCapabilities.count(spirv::CapabilityPhysicalStorageBufferAddresses) > 0;
    
    std::map<std::string, FDMeta> fdMetas;

    // Phase 0: Extract Environment and File Info
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::ENVIRONMENT) {
            for (const auto& section : div->sections) {
                for (const auto& child : section->children) {
                    if (auto specNames = dynamic_cast<const SpecialNamesNode*>(child.get())) {
                        localSize = specNames->localSize;
                        for (const auto& [hw, cob] : specNames->builtInMappings) builtInMappings[cob] = hw;
                    }
                }
            }
        } else if (div->divisionType == TokenType::DATA) {
            for (const auto& section : div->sections) {
                if (section->getSectionType() == SectionType::FILE_SECTION) {
                    for (const auto& child : section->children) {
                        if (auto fd = dynamic_cast<const FileDescriptionNode*>(child.get())) {
                            FDMeta meta = {BaseType::FLOAT, fd->format, fd->isCoherent, fd->isVolatile};
                            if (!fd->records.empty()) meta.sampledType = fd->records[0]->dataType.baseType;
                            fdMetas[fd->name] = meta;
                        }
                    }
                }
            }
        }
    }

    scanForLoops(program);

    // Phase 1: Emit Sections
    mainFuncId = allocateId();

    paragraphFunctions.clear();
    for (const auto& div : program.divisions) {
        if (div->divisionType != TokenType::PROCEDURE) continue;
        std::set<std::string> targets;
        for (const auto& section : div->sections) {
            for (const auto& child : section->children) {
                if (auto stmt = dynamic_cast<const StatementNode*>(child.get())) {
                    if (auto call = dynamic_cast<const PerformParagraphNode*>(stmt)) targets.insert(call->paragraphName);
                    else if (auto perf = dynamic_cast<const PerformStatementNode*>(stmt)) collectPerformTargets(perf->body, targets);
                    else if (auto ifStmt = dynamic_cast<const IfStatementNode*>(stmt)) {
                        collectPerformTargets(ifStmt->thenBranch, targets);
                        collectPerformTargets(ifStmt->elseBranch, targets);
                    } else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(stmt)) {
                        collectPerformTargets(rqRead->atEnd, targets);
                        collectPerformTargets(rqRead->notAtEnd, targets);
                    }
                }
            }
        }
        for (const auto& section : div->sections) {
            if (targets.count(section->name)) paragraphFunctions.push_back({section.get(), allocateId(), 0});
        }
    }
    if (debugInfo && !sourceFilename.empty()) {
        std::ifstream f(sourceFilename);
        if (f.is_open()) {
            sourceText = std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        }

        fileStringId = allocateId();
        std::string normalizedPath = sourceFilename;
        std::replace(normalizedPath.begin(), normalizedPath.end(), '\\', '/');
        emitOpString(spirv::OpString, fileStringId, normalizedPath);

        if (!sourceText.empty()) {
            sourceTextId = allocateId();
            emitOpString(spirv::OpString, sourceTextId, sourceText);
        }

        // Emit NonSemantic DebugInfo extension
        std::vector<uint32_t> extOperands;
        const char* extStr = "SPV_KHR_non_semantic_info";
        size_t extLen = strlen(extStr) + 1;
        for (size_t i = 0; i < extLen; i += 4) {
            uint32_t word = 0;
            std::memcpy(&word, extStr + i, std::min((size_t)4, extLen - i));
            extOperands.push_back(word);
        }
        emitOp(spirv::OpExtension, extOperands);

        // Import NonSemantic DebugInfo extended instruction set
        debugSetId = allocateId();
        emitOpString(spirv::OpExtInstImport, debugSetId, "NonSemantic.Shader.DebugInfo.100");
    }
    emitOpName(mainFuncId, "MAIN");
    for (const auto& para : paragraphFunctions) emitOpName(para.functionId, para.section->name);

    extInstSetId = allocateId();
    emitOpString(spirv::OpExtInstImport, extInstSetId, "GLSL.std.450");

    emitAnnotationsWithAccess(program);
    emitInputOutputWithAdvancedTypes(program, fdMetas);
    emitTypesAndConstants(program);

    currentStream = &bodyStream;
    emitFunctions(program);
    currentStream = &capabilityStream; // Just in case

    // Entry points go to their own stream, so emitting them last does not change the
    // module layout; it lets the interface list see every global variable.
    emitEntryPoints(program);
    emitExecutionModes(program);

    // Capture capabilities and other headers
    emitCapabilities();
    emitMemoryModel();

    // Phase 2: Finalize Assembly
    std::vector<uint32_t> finalSpirv;
    finalSpirv.push_back(spv::MagicNumber);
    uint32_t spirvVersion = 0x00010000; // Default to SPIR-V 1.0
    if (spirv14) spirvVersion = 0x00010400; // Ray query
    else for (auto cap : currentCapabilities) {
        if (cap == spirv::CapabilityGroupNonUniform || cap == spirv::CapabilityGroupNonUniformBallot ||
            cap == spirv::CapabilityGroupNonUniformVote || cap == spirv::CapabilityGroupNonUniformArithmetic ||
            cap == spirv::CapabilityGroupNonUniformClustered || cap == spirv::CapabilityGroupNonUniformShuffle ||
            cap == spirv::CapabilityGroupNonUniformShuffleRelative || cap == spirv::CapabilityGroupNonUniformQuad ||
            cap == spirv::CapabilityDrawParameters) {
            spirvVersion = 0x00010300; // Require SPIR-V 1.3 for Subgroup and DrawParameters operations
            break;
        }
    }
    finalSpirv.push_back(spirvVersion);
    finalSpirv.push_back(0); // Generator
    finalSpirv.push_back(nextId); // Bound
    finalSpirv.push_back(0); // Reserved

    finalSpirv.insert(finalSpirv.end(), capabilityStream.begin(), capabilityStream.end());
    finalSpirv.insert(finalSpirv.end(), extensionStream.begin(), extensionStream.end());
    finalSpirv.insert(finalSpirv.end(), importStream.begin(), importStream.end());
    finalSpirv.insert(finalSpirv.end(), memoryModelStream.begin(), memoryModelStream.end());
    finalSpirv.insert(finalSpirv.end(), entryStream.begin(), entryStream.end());
    finalSpirv.insert(finalSpirv.end(), debugStream.begin(), debugStream.end());
    finalSpirv.insert(finalSpirv.end(), nameStream.begin(), nameStream.end());
    finalSpirv.insert(finalSpirv.end(), annoStream.begin(), annoStream.end());
    finalSpirv.insert(finalSpirv.end(), typeStream.begin(), typeStream.end());
    finalSpirv.insert(finalSpirv.end(), bodyStream.begin(), bodyStream.end());
    
    return finalSpirv;
}

void Emitter::emitOp(spirv::Op op, const std::vector<uint32_t>& operands) {
    std::vector<uint32_t>* target = currentStream ? currentStream : &capabilityStream;
    uint32_t opInt = (uint32_t)op;

    switch (op) {
        case spirv::OpLabel:
            blockTerminated = false;
            break;
        case spirv::OpReturn:
        case spirv::OpReturnValue:
        case spirv::OpKill:
        case spirv::OpTerminateInvocation:
        case spirv::OpUnreachable:
        case spirv::OpBranch:
        case spirv::OpBranchConditional:
        case spirv::OpSwitch:
            blockTerminated = true;
            break;
        default:
            break;
    }

    switch (op) {
        case spirv::OpCapability:
            target = &capabilityStream;
            break;
        case spirv::OpExtension:
            target = &extensionStream;
            break;
        case spirv::OpExtInstImport:
            target = &importStream;
            break;
        case spirv::OpMemoryModel:
            target = &memoryModelStream;
            break;
        case spirv::OpEntryPoint:
        case spirv::OpExecutionMode:
            target = &entryStream;
            break;
        case spirv::OpString:
        case spirv::OpSource:
            target = &debugStream;
            break;
        case spirv::OpName:
        case spirv::OpMemberName:
            target = &nameStream;
            break;
        case spirv::OpDecorate:
        case spirv::OpMemberDecorate:
            target = &annoStream;
            break;
        case spirv::OpTypeVoid:
        case spirv::OpTypeBool:
        case spirv::OpTypeInt:
        case spirv::OpTypeFloat:
        case spirv::OpTypeVector:
        case spirv::OpTypeMatrix:
        case spirv::OpTypeImage:
        case spirv::OpTypeSampledImage:
        case spirv::OpTypeSampler:
        case spirv::OpTypeStruct:
        case spirv::OpTypeArray:
        case spirv::OpTypeRuntimeArray:
        case spirv::OpTypeAccelerationStructureKHR:
        case spirv::OpTypeRayQueryKHR:
        case spirv::OpTypePointer:
        case spirv::OpTypeForwardPointer:
        case spirv::OpTypeFunction:
        case spirv::OpConstant:
        case spirv::OpConstantComposite:
        case spirv::OpConstantTrue:
        case spirv::OpConstantFalse:
        case spirv::OpConstantNull:
            target = &typeStream;
            break;
        case spirv::OpVariable:
            // Route local variables to bodyStream if they use Function storage class
            if (operands.size() >= 3 && operands[2] == (uint32_t)spirv::StorageClassFunction) {
                target = &bodyStream;
            } else {
                target = &typeStream;
                if (operands.size() >= 2) globalVariableIds.push_back(operands[1]);
            }
            break;
        case spirv::OpExtInst:
            if (currentStream) target = currentStream;
            else target = &typeStream;
            break;
        default:
            if (currentStream == &bodyStream) target = &bodyStream;
            else target = &typeStream;
            break;
    }

    uint16_t wordCount = (uint16_t)operands.size() + 1;
    target->push_back(((uint32_t)wordCount << 16) | opInt);
    for (uint32_t operand : operands) {
        target->push_back(operand);
    }
}

void Emitter::emitOpString(spirv::Op op, uint32_t id, const std::string& str) {
    std::vector<uint32_t> operands;
    operands.push_back(id);
    const char* cstr = str.c_str();
    size_t len = str.length() + 1;
    for (size_t i = 0; i < len; i += 4) {
        uint32_t word = 0;
        std::memcpy(&word, cstr + i, std::min((size_t)4, len - i));
        operands.push_back(word);
    }
    emitOp(op, operands);
}

void Emitter::emitLine(int line, int col) {
    if (debugInfo && fileStringId != 0 && line > 0) {
        if (debugSetId != 0 && debugSourceId != 0 && uintTypeId != 0) {
            uint32_t lineStartId = getOrCreateConstant(line, uintTypeId);
            uint32_t lineEndId = lineStartId;
            uint32_t colStartId = getOrCreateConstant(0, uintTypeId);
            uint32_t colEndId = getOrCreateConstant(0, uintTypeId);

            uint32_t resultId = allocateId();
            emitOp(spirv::OpExtInst, {
                voidTypeId,
                resultId,
                debugSetId,
                103, // 103 = DebugLine
                debugSourceId,
                lineStartId,
                lineEndId,
                colStartId,
                colEndId
            });
        }
    }
}

void Emitter::emitOpName(uint32_t id, const std::string& name) {
    if (debugInfo && !name.empty()) {
        emitOpString(spirv::OpName, id, name);
    }
}

void Emitter::emitOpMemberName(uint32_t structTypeId, uint32_t memberIndex, const std::string& memberName) {
    if (debugInfo && !memberName.empty()) {
        std::vector<uint32_t> operands;
        operands.push_back(structTypeId);
        operands.push_back(memberIndex);
        const char* cstr = memberName.c_str();
        size_t len = memberName.length() + 1;
        for (size_t i = 0; i < len; i += 4) {
            uint32_t word = 0;
            std::memcpy(&word, cstr + i, std::min((size_t)4, len - i));
            operands.push_back(word);
        }
        emitOp(spirv::OpMemberName, operands);
    }
}

void Emitter::emitExtension(const std::string& name) {
    std::vector<uint32_t> operands;
    size_t len = name.length() + 1;
    for (size_t i = 0; i < len; i += 4) {
        uint32_t word = 0;
        std::memcpy(&word, name.c_str() + i, std::min((size_t)4, len - i));
        operands.push_back(word);
    }
    emitOp(spirv::OpExtension, operands);
}

void Emitter::emitCapabilities() {
    emitOp(spirv::OpCapability, {(uint32_t)spirv::CapabilityShader});
    for (auto cap : currentCapabilities) {
        emitOp(spirv::OpCapability, {(uint32_t)cap});
    }
    if (currentCapabilities.count(spirv::CapabilityRayQueryKHR)) {
        emitExtension("SPV_KHR_ray_query");
    }
    if (usesPhysicalStorageBuffer) {
        emitExtension("SPV_KHR_physical_storage_buffer");
    }
    if (usesImageAtomics) {
        // No special capability needed for OpImageTexelPointer on standard images?
        // Or maybe CapabilityImageQuery? We'll see.
    }
}

void Emitter::emitMemoryModel() {
    emitOp(spirv::OpMemoryModel, {
        (uint32_t)(usesPhysicalStorageBuffer ? spirv::AddressingModelPhysicalStorageBuffer64 : spirv::AddressingModelLogical),
        (uint32_t)spirv::MemoryModelGLSL450
    });
}

void Emitter::emitEntryPoints(const ProgramNode& program) {
    std::vector<uint32_t> operands;
    spirv::ExecutionModel em = spirv::ExecutionModelGLCompute;
    if (shaderStage == ShaderStage::VERTEX) em = spirv::ExecutionModelVertex;
    else if (shaderStage == ShaderStage::FRAGMENT) em = spirv::ExecutionModelFragment;
    
    operands.push_back((uint32_t)em);
    operands.push_back(mainFuncId);
    
    std::string name = "MAIN";
    size_t len = name.length() + 1;
    size_t stringWords = (len + 3) / 4;
    size_t start = operands.size();
    operands.resize(start + stringWords, 0);
    std::memcpy(&operands[start], name.c_str(), name.length());
    
    // Add interfaces (SPIR-V 1.0 requires Input/Output variables)
    for (uint32_t id : entryPointInterfaces) {
        operands.push_back(id);
    }
    // SPIR-V 1.4+ requires every global variable the entry point uses.
    if (spirv14) {
        std::set<uint32_t> listed(entryPointInterfaces.begin(), entryPointInterfaces.end());
        for (uint32_t id : globalVariableIds) {
            if (listed.insert(id).second) operands.push_back(id);
        }
    }
    
    emitOp(spirv::OpEntryPoint, operands);
}

void Emitter::emitExecutionModes(const ProgramNode& program) {
    if (shaderStage == ShaderStage::COMPUTE) {
        emitOp(spirv::OpExecutionMode, {mainFuncId, 17, (uint32_t)localSize.x, (uint32_t)localSize.y, (uint32_t)localSize.z}); // LocalSize
    } else if (shaderStage == ShaderStage::FRAGMENT) {
        emitOp(spirv::OpExecutionMode, {mainFuncId, (uint32_t)spirv::ExecutionModeOriginUpperLeft});
    }
}

void Emitter::emitAnnotationsWithAccess(const ProgramNode& program) {
    currentStream = &annoStream;
    // 1. Built-ins and Data Items
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::DATA) {
            for (const auto& section : div->sections) {
                for (const auto& node : section->children) {
                    if (auto dataItem = dynamic_cast<DataItemNode*>(node.get())) {
                        if (dataItem->isBuiltIn || dataItem->location != -1) {
                            uint32_t varId = allocateId();
                            variableIds[dataItem->name] = varId;
                            emitOpName(varId, dataItem->name);
                            
                            if (dataItem->isBuiltIn) {
                                if (builtInMappings.count(dataItem->name)) {
                                    std::string hw = builtInMappings[dataItem->name];
                                    if (builtInTable.count(hw)) {
                                        const auto& info = builtInTable.at(hw);
                                        if (info.isConstant) continue;
                                        
                                        if (info.stageInterfaces.count(shaderStage) == 0) continue;
                                        
                                        entryPointInterfaces.push_back(varId);
                                        for (auto cap : info.requiredCapabilities) {
                                            currentCapabilities.insert(cap);
                                        }
                                        
                                        emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationBuiltIn, (uint32_t)info.builtInId});
                                        if (shaderStage == ShaderStage::FRAGMENT && 
                                            info.stageInterfaces.at(shaderStage) == spirv::StorageClassInput &&
                                            (dataItem->dataType.baseType == BaseType::INT || dataItem->dataType.baseType == BaseType::UINT)) {
                                            emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationFlat});
                                        }
                                    }
                                }
                            } else if (dataItem->location != -1) {
                                emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationLocation, (uint32_t)dataItem->location});
                                if (dataItem->interpolation != InterpolationMode::NONE) {
                                    if (dataItem->interpolation == InterpolationMode::FLAT)
                                        emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationFlat});
                                    else if (dataItem->interpolation == InterpolationMode::NOPERSPECTIVE)
                                        emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationNoPerspective});
                                } else if (shaderStage == ShaderStage::FRAGMENT && 
                                           (dataItem->dataType.baseType == BaseType::INT || dataItem->dataType.baseType == BaseType::UINT)) {
                                    // Vulkan requires Flat decoration for integer fragment inputs
                                    emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationFlat});
                                }
                                entryPointInterfaces.push_back(varId);
                            }
                        }
                    }
                }
            }
        }
    }

    // 2. IO Resources (SELECT)
    std::regex ioRegex("GPU-(IMAGE|SAMPLER|BUFFER|TEXTURE|SCENE)-(\\d+)-(\\d+)");
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::INPUT_OUTPUT) {
            for (const auto& section : div->sections) {
                for (const auto& node : section->children) {
                    if (auto sel = dynamic_cast<SelectNode*>(node.get())) {
                        std::smatch match;
                        if (std::regex_search(sel->assignTo, match, ioRegex)) {
                            uint32_t ds = std::stoul(match[2].str());
                            uint32_t bin = std::stoul(match[3].str());
                            uint32_t varId = allocateId();
                            variableIds[sel->name] = varId;
                            emitOpName(varId, sel->name);
                            // NOTE: prior to SPIRV 1.4, we don't include UniformConstant in OpEntryPoint -- only Input,Output.
                            //entryPointInterfaces.push_back(varId);
                            emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationDescriptorSet, ds});
                            emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationBinding, bin});
                            
                            if (sel->accessMode == AccessMode::READ_ONLY) emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationNonWritable});
                            else if (sel->accessMode == AccessMode::WRITE_ONLY) emitOp(spirv::OpDecorate, {varId, (uint32_t)spirv::DecorationNonReadable});
                        }
                    }
                }
            }
        }
    }
}

uint32_t Emitter::lookupVariableId(const std::string& name) {
    if (variableIds.count(name)) return variableIds.at(name);
    throw std::runtime_error("Undeclared variable: " + name);
}

uint32_t Emitter::lookupVariableTypeId(const std::string& name) {
    if (variableTypeIds.count(name)) return variableTypeIds.at(name);
    throw std::runtime_error("Undeclared variable type: " + name);
}

bool Emitter::isConstant(uint32_t id) {
    return idStorageClasses.find(id) == idStorageClasses.end();
}

uint32_t Emitter::getPointerAlignment(uint32_t ptrId, uint32_t valueTypeId) {
    if (idAlignments.count(ptrId)) return idAlignments.at(ptrId);
    if (valueTypeId != 0 && typeToDataType.count(valueTypeId)) {
        uint32_t sz = 0, al = 4;
        calculateStd430Layout(typeToDataType.at(valueTypeId), sz, al);
        return al;
    }
    return 4;
}

uint32_t Emitter::emitLoad(uint32_t typeId, uint32_t ptrId) {
    uint32_t resId = allocateId();
    if (idStorageClasses.count(ptrId) && idStorageClasses.at(ptrId) == spirv::StorageClassPhysicalStorageBuffer) {
        uint32_t align = getPointerAlignment(ptrId, typeId);
        emitOp(spirv::OpLoad, {typeId, resId, ptrId, (uint32_t)spirv::MemoryAccessAlignedMask, align});
    } else {
        emitOp(spirv::OpLoad, {typeId, resId, ptrId});
    }
    return resId;
}

void Emitter::emitStore(uint32_t ptrId, uint32_t valId) {
    if (idStorageClasses.count(ptrId) && idStorageClasses.at(ptrId) == spirv::StorageClassPhysicalStorageBuffer) {
        uint32_t align = getPointerAlignment(ptrId);
        emitOp(spirv::OpStore, {ptrId, valId, (uint32_t)spirv::MemoryAccessAlignedMask, align});
    } else {
        emitOp(spirv::OpStore, {ptrId, valId});
    }
}

} // namespace cobolv
