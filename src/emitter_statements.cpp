#include "emitter.hpp"
#include <spirv/unified1/GLSL.std.450.h>
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace cobolv {

static std::map<std::string, uint32_t> glslOps = {
    {"ROUND", GLSLstd450Round}, {"TRUNC", GLSLstd450Trunc}, {"ABS", GLSLstd450FAbs},
    {"SIGN", GLSLstd450FSign}, {"FLOOR", GLSLstd450Floor}, {"CEIL", GLSLstd450Ceil},
    {"FRACT", GLSLstd450Fract},
    {"SIN", GLSLstd450Sin}, {"COS", GLSLstd450Cos}, {"TAN", GLSLstd450Tan},
    {"ASIN", GLSLstd450Asin}, {"ACOS", GLSLstd450Acos}, {"ATAN", GLSLstd450Atan},
    {"POW", GLSLstd450Pow}, {"EXP", GLSLstd450Exp}, {"LOG", GLSLstd450Log},
    {"SQRT", GLSLstd450Sqrt}, {"INVERSESQRT", GLSLstd450InverseSqrt},
    {"MIN", GLSLstd450FMin}, {"MAX", GLSLstd450FMax}, {"CLAMP", GLSLstd450FClamp},
    {"MIX", GLSLstd450FMix}, {"STEP", GLSLstd450Step}, {"SMOOTHSTEP", GLSLstd450SmoothStep},
    {"LENGTH", GLSLstd450Length}, {"DISTANCE", GLSLstd450Distance}, {"CROSS", GLSLstd450Cross},
    {"NORMALIZE", GLSLstd450Normalize}, {"FACEFORWARD", GLSLstd450FaceForward},
    {"REFLECT", GLSLstd450Reflect}, {"REFRACT", GLSLstd450Refract},
    {"FREXP", GLSLstd450FrexpStruct}, {"MODF", GLSLstd450ModfStruct}
};

static std::map<std::string, uint32_t> coreOps = {
    {"DERIVATIVE-X", 207}, {"DERIVATIVE-Y", 208}, {"TOTAL-DERIVATIVE", 209},
    {"DERIVATIVE-X-FINE", 210}, {"DERIVATIVE-Y-FINE", 211}, {"TOTAL-DERIVATIVE-FINE", 212},
    {"DERIVATIVE-X-COARSE", 213}, {"DERIVATIVE-Y-COARSE", 214}, {"TOTAL-DERIVATIVE-COARSE", 215}
};

void Emitter::scanForLoops(const ProgramNode& program) {
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::PROCEDURE) {
            for (const auto& section : div->sections) {
                std::vector<const StatementNode*> stmts;
                for (const auto& node : section->children) {
                    if (auto stmt = dynamic_cast<const StatementNode*>(node.get())) {
                        if (auto perf = dynamic_cast<const PerformStatementNode*>(stmt)) {
                            if (perf->timesExpr) timesCounterIds.push_back({perf, allocateId()});
                            scanStatements(perf->body);
                        } else if (auto ifStmt = dynamic_cast<const IfStatementNode*>(stmt)) {
                            scanStatements(ifStmt->thenBranch);
                            scanStatements(ifStmt->elseBranch);
                        } else if (auto evalStmt = dynamic_cast<const EvaluateStatementNode*>(stmt)) {
                            for (const auto& c : evalStmt->cases) scanStatements(c.body);
                            scanStatements(evalStmt->otherBranch);
                        } else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(stmt)) {
                            scanStatements(rqRead->atEnd);
                            scanStatements(rqRead->notAtEnd);
                        }
                    }
                }
            }
        }
    }
}

void Emitter::scanStatements(const std::vector<std::unique_ptr<StatementNode>>& statements) {
    for (const auto& stmt : statements) {
        if (auto perf = dynamic_cast<const PerformStatementNode*>(stmt.get())) {
            if (perf->timesExpr) timesCounterIds.push_back({perf, allocateId()});
            scanStatements(perf->body);
        } else if (auto ifStmt = dynamic_cast<const IfStatementNode*>(stmt.get())) {
            scanStatements(ifStmt->thenBranch);
            scanStatements(ifStmt->elseBranch);
        } else if (auto evalStmt = dynamic_cast<const EvaluateStatementNode*>(stmt.get())) {
            for (const auto& c : evalStmt->cases) scanStatements(c.body);
            scanStatements(evalStmt->otherBranch);
        } else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(stmt.get())) {
            scanStatements(rqRead->atEnd);
            scanStatements(rqRead->notAtEnd);
        } else if (auto atomic = dynamic_cast<const AtomicOpNode*>(stmt.get())) {
            usesImageAtomics = true;
        }
    }
}

void Emitter::emitFunctions(const ProgramNode& program) {
    inFunctionBody = true;
    emitOp(spirv::OpFunction, {voidTypeId, mainFuncId, 0, voidFuncTypeId});
    uint32_t labelId = allocateId();
    emitOp(spirv::OpLabel, {labelId});
    
    if (debugInfo && debugSetId != 0 && debugMainFuncId != 0) {
        int mainFuncLine = 1;
        for (const auto& div : program.divisions) {
            if (div->divisionType == TokenType::PROCEDURE) {
                if (div->line > 0) {
                    mainFuncLine = div->line;
                }
                break;
            }
        }
        uint32_t activeScopeId = (debugMainBlockId != 0) ? debugMainBlockId : debugMainFuncId;
        // 1. Emit DebugScope
        emitOp(spirv::OpExtInst, { voidTypeId, allocateId(), debugSetId, 23, activeScopeId }); // 23 = DebugScope
        
        // 2. Emit initial OpLine & DebugLine mapping to function header line
        uint32_t mainFuncLineConstId = getOrCreateConstant(mainFuncLine, uintTypeId);
        uint32_t colStartId = getOrCreateConstant(0, uintTypeId);
        uint32_t colEndId = getOrCreateConstant(0, uintTypeId);
        
        emitOp(spirv::OpExtInst, {
            voidTypeId, allocateId(), debugSetId, 103, // 103 = DebugLine
            debugSourceId, mainFuncLineConstId, mainFuncLineConstId, colStartId, colEndId
        });
        
        // 3. Emit DebugFunctionDefinition
        emitOp(spirv::OpExtInst, { voidTypeId, allocateId(), debugSetId, 101, debugMainFuncId, mainFuncId }); // 101 = DebugFunctionDefinition
    }
    
    // MAIN runs the paragraphs in order, as COBOL falls through from one paragraph to
    // the next; a PERFORMed paragraph is reached by calling its function.
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::PROCEDURE) {
            for (const auto& section : div->sections) {
                if (blockTerminated) break;
                if (auto para = findParagraphFunction(section->name)) {
                    emitLine(section->line, section->column);
                    emitOp(spirv::OpFunctionCall, {voidTypeId, allocateId(), para->functionId});
                } else {
                    emitSectionStatements(*section);
                }
            }
        }
    }
    if (!blockTerminated) emitOp(spirv::OpReturn, {});
    emitOp(spirv::OpFunctionEnd, {});

    for (const auto& para : paragraphFunctions) {
        emitOp(spirv::OpFunction, {voidTypeId, para.functionId, 0, voidFuncTypeId});
        emitOp(spirv::OpLabel, {allocateId()});
        if (debugInfo && debugSetId != 0 && para.debugFunctionId != 0) {
            emitOp(spirv::OpExtInst, { voidTypeId, allocateId(), debugSetId, 23, para.debugFunctionId }); // 23 = DebugScope
            emitOp(spirv::OpExtInst, { voidTypeId, allocateId(), debugSetId, 101, para.debugFunctionId, para.functionId }); // 101 = DebugFunctionDefinition
        }
        emitSectionStatements(*para.section);
        if (!blockTerminated) emitOp(spirv::OpReturn, {});
        emitOp(spirv::OpFunctionEnd, {});
    }
    inFunctionBody = false;
}

const Emitter::ParagraphFunction* Emitter::findParagraphFunction(const std::string& name) const {
    for (const auto& para : paragraphFunctions) {
        if (para.section->name == name) return &para;
    }
    return nullptr;
}

void Emitter::collectPerformTargets(const std::vector<std::unique_ptr<StatementNode>>& statements, std::set<std::string>& targets) {
    for (const auto& stmt : statements) {
        if (auto call = dynamic_cast<const PerformParagraphNode*>(stmt.get())) targets.insert(call->paragraphName);
        else if (auto perf = dynamic_cast<const PerformStatementNode*>(stmt.get())) collectPerformTargets(perf->body, targets);
        else if (auto ifStmt = dynamic_cast<const IfStatementNode*>(stmt.get())) {
            collectPerformTargets(ifStmt->thenBranch, targets);
            collectPerformTargets(ifStmt->elseBranch, targets);
        } else if (auto evalStmt = dynamic_cast<const EvaluateStatementNode*>(stmt.get())) {
            for (const auto& c : evalStmt->cases) collectPerformTargets(c.body, targets);
            collectPerformTargets(evalStmt->otherBranch, targets);
        } else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(stmt.get())) {
            collectPerformTargets(rqRead->atEnd, targets);
            collectPerformTargets(rqRead->notAtEnd, targets);
        }
    }
}

void Emitter::emitStatements(const std::vector<std::unique_ptr<StatementNode>>& statements) {
    for (const auto& stmt : statements) {
        if (blockTerminated) break; // unreachable after GOBACK or DISCARD
        emitStatement(*stmt);
    }
}

void Emitter::emitSectionStatements(const SectionNode& section) {
    for (const auto& node : section.children) {
        if (blockTerminated) break;
        if (auto stmt = dynamic_cast<const StatementNode*>(node.get())) emitStatement(*stmt);
    }
}

void Emitter::emitStatement(const StatementNode& stmt) {
    emitLine(stmt.line, stmt.column);
    if (auto goback = dynamic_cast<const GoBackNode*>(&stmt)) {
        if (debugInfo && debugSetId != 0) {
            emitOp(spirv::OpExtInst, { voidTypeId, allocateId(), debugSetId, 24 }); // 24 = DebugNoScope
        }
        emitOp(spirv::OpReturn, {});
    }
    else if (auto ifStmt = dynamic_cast<const IfStatementNode*>(&stmt)) emitIfStatement(*ifStmt);
    else if (auto evalStmt = dynamic_cast<const EvaluateStatementNode*>(&stmt)) emitEvaluateStatement(*evalStmt);
    else if (auto perf = dynamic_cast<const PerformStatementNode*>(&stmt)) emitPerformStatement(*perf);
    else if (auto call = dynamic_cast<const PerformParagraphNode*>(&stmt)) {
        emitOp(spirv::OpFunctionCall, {voidTypeId, allocateId(), findParagraphFunction(call->paragraphName)->functionId});
    }
    else if (auto move = dynamic_cast<const MoveNode*>(&stmt)) emitMove(move->source.get(), move->destination.get());
    else if (auto setAddr = dynamic_cast<const SetAddressNode*>(&stmt)) emitSetAddress(setAddr);
    else if (auto compute = dynamic_cast<const ComputeNode*>(&stmt)) emitMove(compute->expression.get(), compute->destination.get());
    else if (auto read = dynamic_cast<const ReadNode*>(&stmt)) emitRead(read);
    else if (auto write = dynamic_cast<const WriteNode*>(&stmt)) emitWrite(write);
    else if (auto atomic = dynamic_cast<const AtomicOpNode*>(&stmt)) emitAtomicOp(atomic);
    else if (auto call = dynamic_cast<const CallNode*>(&stmt)) emitCall(call);
    else if (auto cohort = dynamic_cast<const CohortOpNode*>(&stmt)) emitCohortOp(cohort);
    else if (auto sync = dynamic_cast<const SyncStatementNode*>(&stmt)) emitSyncStatement(sync);
    else if (auto inquire = dynamic_cast<const InquireStatementNode*>(&stmt)) emitInquireStatement(inquire);
    else if (auto discard = dynamic_cast<const DiscardNode*>(&stmt)) emitOp(spirv::OpKill, {});
    else if (auto interp = dynamic_cast<const InterpolateNode*>(&stmt)) emitInterpolate(interp);
    else if (auto start = dynamic_cast<const RayQueryStartNode*>(&stmt)) emitRayQueryStart(start);
    else if (auto rqRead = dynamic_cast<const RayQueryReadNode*>(&stmt)) emitRayQueryRead(rqRead);
    else if (auto confirm = dynamic_cast<const RayQueryConfirmNode*>(&stmt)) {
        emitOp(spirv::OpRayQueryConfirmIntersectionKHR, {lookupVariableId(confirm->queryName)});
    }
    else if (auto generate = dynamic_cast<const RayQueryGenerateNode*>(&stmt)) {
        uint32_t hitTId = emitExpression(*generate->hitT, getOrCreateBaseType(BaseType::FLOAT));
        emitOp(spirv::OpRayQueryGenerateIntersectionKHR, {lookupVariableId(generate->queryName), hitTId});
    }
    else if (auto terminate = dynamic_cast<const RayQueryTerminateNode*>(&stmt)) {
        emitOp(spirv::OpRayQueryTerminateKHR, {lookupVariableId(terminate->queryName)});
    }

}

void Emitter::emitIfStatement(const IfStatementNode& node) {
    uint32_t condId = emitExpression(*node.condition);
    uint32_t thenLabel = allocateId();
    uint32_t elseLabel = node.elseBranch.empty() ? 0 : allocateId();
    uint32_t mergeLabel = allocateId();

    emitOp(spirv::OpSelectionMerge, {mergeLabel, 0});
    if (elseLabel) {
        emitOp(spirv::OpBranchConditional, {condId, thenLabel, elseLabel});
    } else {
        emitOp(spirv::OpBranchConditional, {condId, thenLabel, mergeLabel});
    }

    emitOp(spirv::OpLabel, {thenLabel});
    emitBranchBody(node.thenBranch, mergeLabel);

    if (elseLabel) {
        emitOp(spirv::OpLabel, {elseLabel});
        emitBranchBody(node.elseBranch, mergeLabel);
    }

    emitOp(spirv::OpLabel, {mergeLabel});
}

void Emitter::emitBranchBody(const std::vector<std::unique_ptr<StatementNode>>& body, uint32_t mergeLabel) {
    emitStatements(body);
    if (!blockTerminated) emitOp(spirv::OpBranch, {mergeLabel});
}

void Emitter::emitEvaluateStatement(const EvaluateStatementNode& node) {
    uint32_t selId = emitExpression(*node.selector);
    uint32_t mergeLabel = allocateId();
    uint32_t defaultLabel = node.hasOther ? allocateId() : mergeLabel;

    std::vector<uint32_t> caseLabels;
    caseLabels.reserve(node.cases.size());
    for (size_t i = 0; i < node.cases.size(); ++i) {
        caseLabels.push_back(allocateId());
    }

    emitOp(spirv::OpSelectionMerge, {mergeLabel, 0});
    std::vector<uint32_t> switchOperands = {selId, defaultLabel};
    for (size_t i = 0; i < node.cases.size(); ++i) {
        for (int64_t val : node.cases[i].values) {
            switchOperands.push_back(static_cast<uint32_t>(val));
            switchOperands.push_back(caseLabels[i]);
        }
    }
    emitOp(spirv::OpSwitch, switchOperands);

    for (size_t i = 0; i < node.cases.size(); ++i) {
        emitOp(spirv::OpLabel, {caseLabels[i]});
        emitBranchBody(node.cases[i].body, mergeLabel);
    }
    if (node.hasOther) {
        emitOp(spirv::OpLabel, {defaultLabel});
        emitBranchBody(node.otherBranch, mergeLabel);
    }
    emitOp(spirv::OpLabel, {mergeLabel});
}

void Emitter::emitPerformStatement(const PerformStatementNode& node) {
    if (node.timesExpr) {
        uint32_t counterId = 0;
        for (const auto& pair : timesCounterIds) {
            if (pair.first == &node) {
                counterId = pair.second;
                break;
            }
        }
        if (counterId == 0) throw std::runtime_error("Loop counter not found for PERFORM TIMES");
        uint32_t timesId = emitExpression(*node.timesExpr);
        uint32_t intType = getOrCreateBaseType(BaseType::INT);
        uint32_t zeroId = getOrCreateConstant(LiteralNode{Token{TokenType::NUMBER, "0", 0, 0}}, intType);
        emitOp(spirv::OpStore, {counterId, zeroId});

        uint32_t headerLabel = allocateId();
        uint32_t condLabel = allocateId();
        uint32_t bodyLabel = allocateId();
        uint32_t continueLabel = allocateId();
        uint32_t mergeLabel = allocateId();

        emitOp(spirv::OpBranch, {headerLabel});
        emitOp(spirv::OpLabel, {headerLabel});
        emitOp(spirv::OpLoopMerge, {mergeLabel, continueLabel, 0});
        emitOp(spirv::OpBranch, {condLabel});

        emitOp(spirv::OpLabel, {condLabel});
        uint32_t counterValId = allocateId();
        emitOp(spirv::OpLoad, {intType, counterValId, counterId});
        uint32_t condId = allocateId();
        emitOp(spirv::OpSLessThan, {getOrCreateBaseType(BaseType::BOOL), condId, counterValId, timesId});
        emitOp(spirv::OpBranchConditional, {condId, bodyLabel, mergeLabel});

        emitOp(spirv::OpLabel, {bodyLabel});
        emitStatements(node.body);
        if (!blockTerminated) emitOp(spirv::OpBranch, {continueLabel});

        emitOp(spirv::OpLabel, {continueLabel});
        uint32_t nextCounterValId = allocateId();
        uint32_t oneId = getOrCreateConstant(LiteralNode{Token{TokenType::NUMBER, "1", 0, 0}}, intType);
        emitOp(spirv::OpIAdd, {intType, nextCounterValId, counterValId, oneId});
        emitOp(spirv::OpStore, {counterId, nextCounterValId});
        emitOp(spirv::OpBranch, {headerLabel});

        emitOp(spirv::OpLabel, {mergeLabel});
        return;
    }

    if (node.varyingVar) {
        emitMove(node.fromExpr.get(), node.varyingVar.get());
    }

    uint32_t headerLabel = allocateId();
    uint32_t condLabel = allocateId();
    uint32_t bodyLabel = allocateId();
    uint32_t continueLabel = allocateId();
    uint32_t mergeLabel = allocateId();

    emitOp(spirv::OpBranch, {headerLabel});
    emitOp(spirv::OpLabel, {headerLabel});
    emitOp(spirv::OpLoopMerge, {mergeLabel, continueLabel, 0});
    emitOp(spirv::OpBranch, {condLabel});

    emitOp(spirv::OpLabel, {condLabel});
    if (node.untilExpr) {
        uint32_t untilId = emitExpression(*node.untilExpr);
        emitOp(spirv::OpBranchConditional, {untilId, mergeLabel, bodyLabel});
    } else {
        emitOp(spirv::OpBranch, {bodyLabel});
    }

    emitOp(spirv::OpLabel, {bodyLabel});
    emitStatements(node.body);
    if (!blockTerminated) emitOp(spirv::OpBranch, {continueLabel});

    emitOp(spirv::OpLabel, {continueLabel});
    if (node.varyingVar) {
        uint32_t varId = emitExpression(*node.varyingVar, 0, true);
        uint32_t varValId = emitExpression(*node.varyingVar);
        uint32_t byId = emitExpression(*node.byExpr);
        uint32_t resId = allocateId();
        uint32_t typeId = getExpressionType(*node.varyingVar);
        if (!typeToDataType.count(typeId)) throw std::runtime_error("Internal Error: Missing type metadata for loop variable");
        DataType type = typeToDataType.at(typeId);
        if (type.baseType == BaseType::FLOAT) emitOp(spirv::OpFAdd, {typeId, resId, varValId, byId});
        else emitOp(spirv::OpIAdd, {typeId, resId, varValId, byId});
        emitStore(varId, resId);
    }
    emitOp(spirv::OpBranch, {headerLabel});

    emitOp(spirv::OpLabel, {mergeLabel});
}

void Emitter::emitMove(const ExpressionNode* sourceExpr, const ExpressionNode* destExpr) {
    uint32_t targetTypeId = getExpressionType(*destExpr);
    uint32_t sourceId = emitExpression(*sourceExpr, targetTypeId);
    uint32_t sourceTypeId = getExpressionType(*sourceExpr);

    // Implicit bitcast between untyped USAGE IS POINTER and typed POINTER TO <T>
    if (targetTypeId != 0 && sourceTypeId != 0 && sourceTypeId != targetTypeId &&
        typeToDataType.count(targetTypeId) && typeToDataType.at(targetTypeId).baseType == BaseType::POINTER &&
        typeToDataType.count(sourceTypeId) && typeToDataType.at(sourceTypeId).baseType == BaseType::POINTER) {
        sourceId = emitPointerBitcast(sourceId, sourceTypeId, targetTypeId);
    }
    
    // Splat scalar to vector if needed
    if (targetTypeId != 0 && typeToDataType.count(targetTypeId)) {
        const auto& targetDT = typeToDataType.at(targetTypeId);
        if (targetDT.vectorSize > 0) {
            if (typeToDataType.count(sourceTypeId)) {
                const auto& sourceDT = typeToDataType.at(sourceTypeId);
                if (sourceDT.vectorSize == 0) {
                    sourceId = splatScalar(sourceId, targetTypeId, targetDT.vectorSize);
                }
            } else {
                // If it's a base type (like FLOAT from a literal)
                sourceId = splatScalar(sourceId, targetTypeId, targetDT.vectorSize);
            }
        }
    }
    
    if (auto identDest = dynamic_cast<const IdentifierNode*>(destExpr)) {
        uint32_t destVarId = emitExpression(*identDest, 0, true);
        emitStore(destVarId, sourceId);
    } else if (auto qidentDest = dynamic_cast<const QualifiedIdentifierNode*>(destExpr)) {
        uint32_t ptrId = emitExpression(*qidentDest, 0, true);
        emitStore(ptrId, sourceId);
    } else if (auto swizDest = dynamic_cast<const SwizzleNode*>(destExpr)) {
        uint32_t varId = emitExpression(*swizDest->inner, 0, true);
        uint32_t varTypeId = getExpressionType(*swizDest->inner);
        if (swizDest->components.size() == 1) {
            uint32_t ptrId = emitSwizzle(*swizDest, true);
            emitStore(ptrId, sourceId);
        } else {
            uint32_t oldValId = emitLoad(varTypeId, varId);
            uint32_t resId = allocateId();
            std::vector<uint32_t> shuffleOperands = {varTypeId, resId, oldValId, sourceId};
            int varSize = 1;
            if (typeToDataType.count(varTypeId)) {
                varSize = typeToDataType.at(varTypeId).vectorSize;
                if (varSize == 0) varSize = 1;
            }
            for (int i = 0; i < varSize; ++i) {
                int swizIdx = -1;
                for (int j = 0; j < (int)swizDest->components.size(); ++j) { if (swizDest->components[j] == i) { swizIdx = j; break; } }
                if (swizIdx != -1) shuffleOperands.push_back((uint32_t)(varSize + swizIdx));
                else shuffleOperands.push_back((uint32_t)i);
            }
            emitOp(spirv::OpVectorShuffle, shuffleOperands);
            emitStore(varId, resId);
        }
    }
}

void Emitter::emitSetAddress(const SetAddressNode* setAddr) {
    const auto& info = basedRecords.at(setAddr->recordName);
    if (setAddr->mode == SetAddressNode::Mode::ASSIGN) {
        uint32_t ptrVal = emitExpression(*setAddr->expr, info.physPtrTypeId);
        uint32_t exprTypeId = getExpressionType(*setAddr->expr);
        if (exprTypeId != 0 && exprTypeId != info.physPtrTypeId) {
            ptrVal = emitPointerBitcast(ptrVal, exprTypeId, info.physPtrTypeId);
        }
        emitStore(info.varId, ptrVal);
    } else {
        uint32_t curPtr = emitLoad(info.physPtrTypeId, info.varId);
        uint32_t offsetId = emitExpression(*setAddr->expr);
        uint32_t offsetTypeId = getExpressionType(*setAddr->expr);
        uint32_t newPtr = emitAdvanceBasedPointer(
            setAddr->recordName, curPtr, offsetId, offsetTypeId,
            setAddr->mode == SetAddressNode::Mode::DOWN_BY);
        emitStore(info.varId, newPtr);
    }
}

void Emitter::emitCall(const CallNode* call) {
    std::string name = call->functionName;
    // Handle "GLSL.std.450.SIN" or just "SIN"
    size_t lastDot = name.find_last_of('.');
    if (lastDot != std::string::npos) name = name.substr(lastDot + 1);
    std::transform(name.begin(), name.end(), name.begin(), ::toupper);

    if (name == "DOT") {
        // Dot product is a core instruction rather than a GLSL.std.450 one.
        uint32_t aId = emitExpression(*call->arguments[0]);
        uint32_t bId = emitExpression(*call->arguments[1]);
        uint32_t resultId = allocateId();
        emitOp(spirv::OpDot, { getOrCreateBaseType(BaseType::FLOAT), resultId, aId, bId });
        uint32_t destPtr = emitExpression(*call->destinations[0], 0, true);
        emitStore(destPtr, resultId);
        return;
    }

    if (coreOps.count(name)) {
        uint32_t opcode = coreOps[name];
        if (opcode >= 210 && opcode <= 215) {
            currentCapabilities.insert(spirv::CapabilityDerivativeControl);
        }
        
        uint32_t valId = emitExpression(*call->arguments[0]);
        uint32_t resultTypeId = getExpressionType(*call->arguments[0]);
        if (!call->destinations.empty()) {
            resultTypeId = getExpressionType(*call->destinations[0]);
        }
        
        uint32_t resultId = allocateId();
        emitOp((spirv::Op)opcode, { resultTypeId, resultId, valId });
        
        if (!call->destinations.empty()) {
            uint32_t destPtr = emitExpression(*call->destinations[0], 0, true);
            emitStore(destPtr, resultId);
        }
        return;
    }

    if (glslOps.find(name) == glslOps.end()) {
        throw std::runtime_error("Unsupported GLSL instruction: " + name);
    }
    uint32_t opcode = glslOps[name];

    std::vector<uint32_t> argIds;
    for (const auto& arg : call->arguments) {
        argIds.push_back(emitExpression(*arg));
    }

    if (call->destinations.size() <= 1) {
        // Single result
        uint32_t resultTypeId = 0;
        if (!call->destinations.empty()) {
            resultTypeId = getExpressionType(*call->destinations[0]);
        } else {
            // No destination? Default to first arg type.
            resultTypeId = getExpressionType(*call->arguments[0]);
        }

        uint32_t resultId = allocateId();
        std::vector<uint32_t> operands = { resultTypeId, resultId, extInstSetId, opcode };
        operands.insert(operands.end(), argIds.begin(), argIds.end());
        emitOp(spirv::OpExtInst, operands);

        if (!call->destinations.empty()) {
            uint32_t destPtr = emitExpression(*call->destinations[0], 0, true);
            emitStore(destPtr, resultId);
        }
    } else {
        // Multi-result (Destructuring Struct)
        // We need the struct type. This is tricky without a full type system.
        // For Frexp/Modf, we know the types.
        std::vector<uint32_t> memberTypes;
        for (const auto& dest : call->destinations) {
            memberTypes.push_back(getExpressionType(*dest));
        }
        
        uint32_t structTypeId = getOrCreateStructType(memberTypes);

        uint32_t resultId = allocateId();
        std::vector<uint32_t> operands = { structTypeId, resultId, extInstSetId, opcode };
        operands.insert(operands.end(), argIds.begin(), argIds.end());
        emitOp(spirv::OpExtInst, operands);

        for (size_t i = 0; i < call->destinations.size(); ++i) {
            uint32_t memberId = allocateId();
            emitOp(spirv::OpCompositeExtract, { memberTypes[i], memberId, resultId, (uint32_t)i });
            uint32_t destPtr = emitExpression(*call->destinations[i], 0, true);
            emitStore(destPtr, memberId);
        }
    }
}

} // namespace cobolv
