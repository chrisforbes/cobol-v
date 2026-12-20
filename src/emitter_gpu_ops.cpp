#include "emitter.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace cobolv {

spirv::Op Emitter::getProjectiveOp(spirv::Op baseOp, bool isProjective) {
    if (!isProjective) return baseOp;
    switch (baseOp) {
        case spirv::OpImageSampleImplicitLod: return spirv::OpImageSampleProjImplicitLod;
        case spirv::OpImageSampleExplicitLod: return spirv::OpImageSampleProjExplicitLod;
        case spirv::OpImageSampleDrefImplicitLod: return spirv::OpImageSampleProjDrefImplicitLod;
        case spirv::OpImageSampleDrefExplicitLod: return spirv::OpImageSampleProjDrefExplicitLod;
        default: return baseOp;
    }
}

void Emitter::emitRayQueryStart(const RayQueryStartNode* start) {
    uint32_t queryPtr = lookupVariableId(start->queryName);
    uint32_t sceneVarId = lookupVariableId(start->sceneName);
    uint32_t sceneTypeId = lookupVariableTypeId(start->sceneName);

    uint32_t floatType = getOrCreateBaseType(BaseType::FLOAT);
    uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
    uint32_t vec3Type = getOrCreateType({BaseType::FLOAT, 3, 0, 0});

    uint32_t sceneId = allocateId();
    emitOp(spirv::OpLoad, {sceneTypeId, sceneId, sceneVarId});

    uint32_t flagsId = getOrCreateConstant((int)start->rayFlags, uintType);
    uint32_t cullMaskId = start->cullMask ? emitExpression(*start->cullMask, uintType)
                                          : getOrCreateConstant(0xFF, uintType);
    uint32_t originId = emitExpression(*start->origin, vec3Type);
    uint32_t tMinId = emitExpression(*start->tMin, floatType);
    uint32_t directionId = emitExpression(*start->direction, vec3Type);
    uint32_t tMaxId = emitExpression(*start->tMax, floatType);

    emitOp(spirv::OpRayQueryInitializeKHR, {queryPtr, sceneId, flagsId, cullMaskId, originId, tMinId, directionId, tMaxId});
}

void Emitter::emitRayQueryRead(const RayQueryReadNode* read) {
    uint32_t queryPtr = lookupVariableId(read->queryName);
    uint32_t boolType = getOrCreateBaseType(BaseType::BOOL);
    uint32_t proceedId = allocateId();
    emitOp(spirv::OpRayQueryProceedKHR, {boolType, proceedId, queryPtr});

    if (read->atEnd.empty() && read->notAtEnd.empty()) return;

    // Proceed returns true while there are candidates (NOT AT END), false at the end.
    uint32_t notAtEndLabel = read->notAtEnd.empty() ? 0 : allocateId();
    uint32_t atEndLabel = read->atEnd.empty() ? 0 : allocateId();
    uint32_t mergeLabel = allocateId();

    emitOp(spirv::OpSelectionMerge, {mergeLabel, 0});
    emitOp(spirv::OpBranchConditional, {proceedId,
                                        notAtEndLabel ? notAtEndLabel : mergeLabel,
                                        atEndLabel ? atEndLabel : mergeLabel});

    if (notAtEndLabel) {
        emitOp(spirv::OpLabel, {notAtEndLabel});
        emitBranchBody(read->notAtEnd, mergeLabel);
    }
    if (atEndLabel) {
        emitOp(spirv::OpLabel, {atEndLabel});
        emitBranchBody(read->atEnd, mergeLabel);
    }

    emitOp(spirv::OpLabel, {mergeLabel});
}

void Emitter::emitRayQueryInquire(const InquireStatementNode* inquire) {
    spirv::Op op = spirv::OpNop;
    switch (inquire->rayProperty) {
        case RayQueryProperty::TYPE: op = spirv::OpRayQueryGetIntersectionTypeKHR; break;
        case RayQueryProperty::DISTANCE: op = spirv::OpRayQueryGetIntersectionTKHR; break;
        case RayQueryProperty::INSTANCE_CUSTOM_INDEX: op = spirv::OpRayQueryGetIntersectionInstanceCustomIndexKHR; break;
        case RayQueryProperty::INSTANCE_ID: op = spirv::OpRayQueryGetIntersectionInstanceIdKHR; break;
        case RayQueryProperty::INSTANCE_SBT_OFFSET: op = spirv::OpRayQueryGetIntersectionInstanceShaderBindingTableRecordOffsetKHR; break;
        case RayQueryProperty::GEOMETRY_INDEX: op = spirv::OpRayQueryGetIntersectionGeometryIndexKHR; break;
        case RayQueryProperty::PRIMITIVE_INDEX: op = spirv::OpRayQueryGetIntersectionPrimitiveIndexKHR; break;
        case RayQueryProperty::BARYCENTRICS: op = spirv::OpRayQueryGetIntersectionBarycentricsKHR; break;
        case RayQueryProperty::FRONT_FACE: op = spirv::OpRayQueryGetIntersectionFrontFaceKHR; break;
        case RayQueryProperty::OBJECT_RAY_DIRECTION: op = spirv::OpRayQueryGetIntersectionObjectRayDirectionKHR; break;
        case RayQueryProperty::OBJECT_RAY_ORIGIN: op = spirv::OpRayQueryGetIntersectionObjectRayOriginKHR; break;
        case RayQueryProperty::OBJECT_TO_WORLD: op = spirv::OpRayQueryGetIntersectionObjectToWorldKHR; break;
        case RayQueryProperty::WORLD_TO_OBJECT: op = spirv::OpRayQueryGetIntersectionWorldToObjectKHR; break;
        case RayQueryProperty::AABB_OPAQUE: op = spirv::OpRayQueryGetIntersectionCandidateAABBOpaqueKHR; break;
        case RayQueryProperty::RAY_TMIN: op = spirv::OpRayQueryGetRayTMinKHR; break;
        case RayQueryProperty::RAY_FLAGS: op = spirv::OpRayQueryGetRayFlagsKHR; break;
        case RayQueryProperty::WORLD_RAY_DIRECTION: op = spirv::OpRayQueryGetWorldRayDirectionKHR; break;
        case RayQueryProperty::WORLD_RAY_ORIGIN: op = spirv::OpRayQueryGetWorldRayOriginKHR; break;
        case RayQueryProperty::NONE: throw std::runtime_error("Internal Error: ray query INQUIRE without a property");
    }

    uint32_t queryPtr = lookupVariableId(inquire->resourceName);
    uint32_t resTypeId = getExpressionType(*inquire->destination);
    uint32_t resId = allocateId();
    std::vector<uint32_t> operands = {resTypeId, resId, queryPtr};
    // The Intersection operand is a constant: 0 = candidate, 1 = committed.
    // AABB-OPAQUE is implicitly about the candidate and takes no operand.
    if (inquire->intersection != RayQueryIntersection::NONE && inquire->rayProperty != RayQueryProperty::AABB_OPAQUE) {
        uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
        operands.push_back(getOrCreateConstant(inquire->intersection == RayQueryIntersection::COMMITTED ? 1 : 0, uintType));
    }
    emitOp(op, operands);

    uint32_t destPtr = emitExpression(*inquire->destination, 0, true);
    emitStore(destPtr, resId);
}

void Emitter::emitRead(const ReadNode* read) {
    uint32_t imgVarId = lookupVariableId(read->imageName);
    uint32_t imgTypeId = 0;
    if (variableTypeIds.count(read->imageName)) imgTypeId = variableTypeIds.at(read->imageName);
    else throw std::runtime_error("Internal Error: Missing type for image: " + read->imageName);

    uint32_t coordId = emitExpression(*read->coordinates);
    uint32_t targetTypeId = getExpressionType(*read->target);
    OrganizationType org = OrganizationType::UNKNOWN;
    if (imageOrgs.count(read->imageName)) org = imageOrgs.at(read->imageName);
    
    uint32_t imgValId = allocateId();
    emitOp(spirv::OpLoad, {imgTypeId, imgValId, imgVarId});
    
    if (imageMetadata.count(read->imageName)) {
        auto& meta = imageMetadata.at(read->imageName);
        if (meta.sampledFlag == 2 && meta.format == spirv::ImageFormatUnknown) {
            currentCapabilities.insert(spirv::CapabilityStorageImageReadWithoutFormat);
        }
    }
    
    uint32_t sampledValId = 0;
    uint32_t lodId = 0;
    if (read->lod) {
        lodId = emitExpression(*read->lod);
    }

    if (read->isFetch) {
        uint32_t imagePortionId = imgValId;
        if (org >= OrganizationType::IMAGE_1D && org <= OrganizationType::IMAGE_CUBE_ARRAY) {
            imagePortionId = allocateId();
            uint32_t rawImgTypeId = imageMetadata.at(read->imageName).imageTypeId;
            emitOp(spirv::OpImage, {rawImgTypeId, imagePortionId, imgValId});
        }
        
        sampledValId = allocateId();
        if (lodId) {
            emitOp(spirv::OpImageFetch, {targetTypeId, sampledValId, imagePortionId, coordId, (uint32_t)spirv::ImageOperandsLodMask, lodId});
        } else {
            emitOp(spirv::OpImageFetch, {targetTypeId, sampledValId, imagePortionId, coordId});
        }
    } else if (read->isGather) {
        uint32_t combinedId = 0;
        if (org >= OrganizationType::IMAGE_1D && org <= OrganizationType::IMAGE_CUBE_ARRAY) {
            combinedId = imgValId;
        } else if (org >= OrganizationType::TEXTURE_1D && org <= OrganizationType::TEXTURE_CUBE_ARRAY && !read->samplerName.empty()) {
            uint32_t smpVarId = lookupVariableId(read->samplerName);
            uint32_t smpTypeId = variableTypeIds.at(read->samplerName);
            uint32_t smpValId = allocateId();
            emitOp(spirv::OpLoad, {smpTypeId, smpValId, smpVarId});
            
            uint32_t rawImgTypeId = imageMetadata.at(read->imageName).imageTypeId;
            uint32_t combinedTypeId = getOrCreateSampledImageType(rawImgTypeId);
            combinedId = allocateId();
            emitOp(spirv::OpSampledImage, {combinedTypeId, combinedId, imgValId, smpValId});
        } else {
            throw std::runtime_error("GATHER requires a sampled image or a texture with a sampler.");
        }
        
        uint32_t compId = 0;
        if (read->component) {
            compId = emitExpression(*read->component);
        } else {
            uint32_t intType = getOrCreateBaseType(BaseType::INT);
            compId = getOrCreateConstant(0, intType);
        }
        
        sampledValId = allocateId();
        emitOp(spirv::OpImageGather, {targetTypeId, sampledValId, combinedId, coordId, compId});
    } else if (org >= OrganizationType::IMAGE_1D && org <= OrganizationType::IMAGE_CUBE_ARRAY) {
        sampledValId = allocateId();
        if (read->compareValue) {
            uint32_t drefId = emitExpression(*read->compareValue);
            if (!read->lod && shaderStage == ShaderStage::FRAGMENT) {
                if (read->lodBias) {
                    uint32_t biasId = emitExpression(*read->lodBias);
                    emitOp(getProjectiveOp(spirv::OpImageSampleDrefImplicitLod, read->isProjective), {targetTypeId, sampledValId, imgValId, coordId, drefId, (uint32_t)spirv::ImageOperandsBiasMask, biasId});
                } else {
                    emitOp(getProjectiveOp(spirv::OpImageSampleDrefImplicitLod, read->isProjective), {targetTypeId, sampledValId, imgValId, coordId, drefId});
                }
            } else {
                if (!lodId) {
                    Token t = {TokenType::NUMBER, "0.0", 0, 0};
                    lodId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::FLOAT));
                }
                emitOp(getProjectiveOp(spirv::OpImageSampleDrefExplicitLod, read->isProjective), {targetTypeId, sampledValId, imgValId, coordId, drefId, (uint32_t)spirv::ImageOperandsLodMask, lodId});
            }
        } else if (read->gradX && read->gradY) {
            uint32_t gxId = emitExpression(*read->gradX);
            uint32_t gyId = emitExpression(*read->gradY);
            emitOp(getProjectiveOp(spirv::OpImageSampleExplicitLod, read->isProjective), {targetTypeId, sampledValId, imgValId, coordId, (uint32_t)spirv::ImageOperandsGradMask, gxId, gyId});
        } else if (!read->lod && shaderStage == ShaderStage::FRAGMENT) {
            if (read->lodBias) {
                uint32_t biasId = emitExpression(*read->lodBias);
                emitOp(getProjectiveOp(spirv::OpImageSampleImplicitLod, read->isProjective), {targetTypeId, sampledValId, imgValId, coordId, (uint32_t)spirv::ImageOperandsBiasMask, biasId});
            } else {
                emitOp(getProjectiveOp(spirv::OpImageSampleImplicitLod, read->isProjective), {targetTypeId, sampledValId, imgValId, coordId});
            }
        } else {
            if (!lodId) {
                Token t = {TokenType::NUMBER, "0.0", 0, 0};
                lodId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::FLOAT));
            }
            emitOp(getProjectiveOp(spirv::OpImageSampleExplicitLod, read->isProjective), {targetTypeId, sampledValId, imgValId, coordId, (uint32_t)spirv::ImageOperandsLodMask, lodId});
        }
    } else if (org >= OrganizationType::TEXTURE_1D && org <= OrganizationType::TEXTURE_CUBE_ARRAY && !read->samplerName.empty()) {
        uint32_t smpVarId = lookupVariableId(read->samplerName);
        uint32_t smpTypeId = 0;
        if (variableTypeIds.count(read->samplerName)) smpTypeId = variableTypeIds.at(read->samplerName);
        else throw std::runtime_error("Internal Error: Missing type for sampler: " + read->samplerName);
        uint32_t smpValId = allocateId();
        emitOp(spirv::OpLoad, {smpTypeId, smpValId, smpVarId});
        
        uint32_t rawImgTypeId = imageMetadata.at(read->imageName).imageTypeId;
        uint32_t combinedTypeId = getOrCreateSampledImageType(rawImgTypeId);
        uint32_t combinedId = allocateId();
        emitOp(spirv::OpSampledImage, {combinedTypeId, combinedId, imgValId, smpValId});
        
        sampledValId = allocateId();
        if (read->compareValue) {
            uint32_t drefId = emitExpression(*read->compareValue);
            if (!read->lod && shaderStage == ShaderStage::FRAGMENT) {
                if (read->lodBias) {
                    uint32_t biasId = emitExpression(*read->lodBias);
                    emitOp(getProjectiveOp(spirv::OpImageSampleDrefImplicitLod, read->isProjective), {targetTypeId, sampledValId, combinedId, coordId, drefId, (uint32_t)spirv::ImageOperandsBiasMask, biasId});
                } else {
                    emitOp(getProjectiveOp(spirv::OpImageSampleDrefImplicitLod, read->isProjective), {targetTypeId, sampledValId, combinedId, coordId, drefId});
                }
            } else {
                if (!lodId) {
                    Token t = {TokenType::NUMBER, "0.0", 0, 0};
                    lodId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::FLOAT));
                }
                emitOp(getProjectiveOp(spirv::OpImageSampleDrefExplicitLod, read->isProjective), {targetTypeId, sampledValId, combinedId, coordId, drefId, (uint32_t)spirv::ImageOperandsLodMask, lodId});
            }
        } else if (read->gradX && read->gradY) {
            uint32_t gxId = emitExpression(*read->gradX);
            uint32_t gyId = emitExpression(*read->gradY);
            emitOp(getProjectiveOp(spirv::OpImageSampleExplicitLod, read->isProjective), {targetTypeId, sampledValId, combinedId, coordId, (uint32_t)spirv::ImageOperandsGradMask, gxId, gyId});
        } else if (!read->lod && shaderStage == ShaderStage::FRAGMENT) {
            if (read->lodBias) {
                uint32_t biasId = emitExpression(*read->lodBias);
                emitOp(getProjectiveOp(spirv::OpImageSampleImplicitLod, read->isProjective), {targetTypeId, sampledValId, combinedId, coordId, (uint32_t)spirv::ImageOperandsBiasMask, biasId});
            } else {
                emitOp(getProjectiveOp(spirv::OpImageSampleImplicitLod, read->isProjective), {targetTypeId, sampledValId, combinedId, coordId});
            }
        } else {
            if (!lodId) {
                Token t = {TokenType::NUMBER, "0.0", 0, 0};
                lodId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::FLOAT));
            }
            emitOp(getProjectiveOp(spirv::OpImageSampleExplicitLod, read->isProjective), {targetTypeId, sampledValId, combinedId, coordId, (uint32_t)spirv::ImageOperandsLodMask, lodId});
        }
    }
 else if (org >= OrganizationType::STORAGE_1D && org <= OrganizationType::STORAGE_CUBE_ARRAY) {
        sampledValId = allocateId();
        if (lodId) {
            emitOp(spirv::OpImageRead, {targetTypeId, sampledValId, imgValId, coordId, (uint32_t)spirv::ImageOperandsLodMask, lodId});
        } else {
            emitOp(spirv::OpImageRead, {targetTypeId, sampledValId, imgValId, coordId});
        }
    }
    
    if (sampledValId != 0) {
        if (auto identTarget = dynamic_cast<const IdentifierNode*>(read->target.get())) {
            uint32_t targetVarId = lookupVariableId(identTarget->name);
            emitStore(targetVarId, sampledValId);
        } else {
            uint32_t targetVarId = emitExpression(*read->target, 0, true);
            emitStore(targetVarId, sampledValId);
        }
    }
}

void Emitter::emitWrite(const WriteNode* write) {
    uint32_t imgVarId = lookupVariableId(write->imageName);
    uint32_t imgTypeId = lookupVariableTypeId(write->imageName);
    uint32_t coordId = emitExpression(*write->coordinates);
    uint32_t sourceId = emitExpression(*write->source);
    
    if (imageMetadata.count(write->imageName)) {
        auto& meta = imageMetadata.at(write->imageName);
        if (meta.sampledFlag == 2 && meta.format == spirv::ImageFormatUnknown) {
            currentCapabilities.insert(spirv::CapabilityStorageImageWriteWithoutFormat);
        }
    }
    
    uint32_t imgValId = allocateId();
    emitOp(spirv::OpLoad, {imgTypeId, imgValId, imgVarId});
    
    emitOp(spirv::OpImageWrite, {imgValId, coordId, sourceId});
}

void Emitter::emitAtomicOp(const AtomicOpNode* atomic) {
    uint32_t ptrId = 0;
    uint32_t texelTypeId = 0;
    spirv::StorageClass sc = spirv::StorageClassUniform;

    // 1. Get Pointer
    if (atomic->coordinates) {
        // It's an image
        const auto* ident = dynamic_cast<const IdentifierNode*>(atomic->target.get());
        if (!ident) throw std::runtime_error("Atomic operation with coordinates must target an image identifier.");
        
        uint32_t imgVarId = lookupVariableId(ident->name);
        uint32_t imgTypeId = 0;
        if (variableTypeIds.count(ident->name)) imgTypeId = variableTypeIds.at(ident->name);
        else throw std::runtime_error("Internal Error: Missing type for image: " + ident->name);
        
        uint32_t coordId = emitExpression(*atomic->coordinates);
        if (imageMetadata.find(ident->name) == imageMetadata.end()) throw std::runtime_error("Internal Error: Missing metadata for image: " + ident->name);
        const auto& meta = imageMetadata.at(ident->name);
        texelTypeId = meta.pixelTypeId;
        
        uint32_t intType = getOrCreateBaseType(BaseType::INT);
        uint32_t zeroId = getOrCreateConstant(0, intType);
        uint32_t ptrTypeId = getOrCreatePointerType(texelTypeId, spirv::StorageClassImage);
        ptrId = allocateId();
        emitOp(spirv::OpImageTexelPointer, {ptrTypeId, ptrId, imgVarId, coordId, zeroId});
        sc = spirv::StorageClassImage;
        usesImageAtomics = true;
    } else {
        // It's a buffer variable
        ptrId = emitExpression(*atomic->target, 0, true);
        texelTypeId = getExpressionType(*atomic->target);
        if (idStorageClasses.count(ptrId)) sc = idStorageClasses.at(ptrId);
    }

    if (typeToDataType.find(texelTypeId) == typeToDataType.end()) throw std::runtime_error("Internal Error: Missing texel type metadata");
    DataType baseType = typeToDataType.at(texelTypeId);
    uint32_t valId = emitExpression(*atomic->value, texelTypeId);
    
    // 2. Determine Opcode
    spirv::Op op;
    switch (atomic->opType) {
        case AtomicOpType::ADD: op = spirv::OpAtomicIAdd; break;
        case AtomicOpType::SUB: op = spirv::OpAtomicISub; break;
        case AtomicOpType::AND: op = spirv::OpAtomicAnd; break;
        case AtomicOpType::OR:  op = spirv::OpAtomicOr; break;
        case AtomicOpType::XOR: op = spirv::OpAtomicXor; break;
        case AtomicOpType::MIN: op = (baseType.baseType == BaseType::UINT) ? spirv::OpAtomicUMin : spirv::OpAtomicSMin; break;
        case AtomicOpType::MAX: op = (baseType.baseType == BaseType::UINT) ? spirv::OpAtomicUMax : spirv::OpAtomicSMax; break;
        case AtomicOpType::EXCHANGE: op = spirv::OpAtomicExchange; break;
        case AtomicOpType::COMPARE_EXCHANGE: op = spirv::OpAtomicCompareExchange; break;
        default: throw std::runtime_error("Unknown atomic op type");
    }

    uint32_t intType = getOrCreateBaseType(BaseType::INT);
    uint32_t scopeId = getOrCreateConstant(1, intType); // ScopeDevice (1)
    uint32_t semanticsId = getOrCreateConstant(0, intType); // MemorySemanticsNone (0)
    
    uint32_t resId = allocateId();
    if (atomic->opType == AtomicOpType::COMPARE_EXCHANGE) {
        uint32_t compId = emitExpression(*atomic->comparator, texelTypeId);
        emitOp(op, {texelTypeId, resId, ptrId, scopeId, semanticsId, semanticsId, valId, compId});
    } else {
        emitOp(op, {texelTypeId, resId, ptrId, scopeId, semanticsId, valId});
    }

    if (atomic->destination) {
        uint32_t targetPtr = emitExpression(*atomic->destination, 0, true);
        emitStore(targetPtr, resId);
    }
}

void Emitter::emitCohortOp(const CohortOpNode* cohort) {
    uint32_t intType = getOrCreateBaseType(BaseType::INT);
    uint32_t scopeSubgroup = getOrCreateConstant(3, intType); // Subgroup (3)
    
    uint32_t valId = 0;
    uint32_t valTypeId = 0;
    if (cohort->value) {
        valTypeId = getExpressionType(*cohort->value);
        valId = emitExpression(*cohort->value, valTypeId);
    }

    uint32_t resTypeId = getExpressionType(*cohort->destination);
    uint32_t resId = allocateId();
    
    spirv::Op op = spirv::OpNop;
    
    switch (cohort->opType) {
        case CohortOpType::ELECT:
            op = spirv::OpGroupNonUniformElect;
            emitOp(op, {resTypeId, resId, scopeSubgroup});
            break;
        case CohortOpType::ANY:
            op = spirv::OpGroupNonUniformAny;
            emitOp(op, {resTypeId, resId, scopeSubgroup, valId});
            break;
        case CohortOpType::ALL:
            op = spirv::OpGroupNonUniformAll;
            emitOp(op, {resTypeId, resId, scopeSubgroup, valId});
            break;
        case CohortOpType::BALLOT:
            op = spirv::OpGroupNonUniformBallot;
            emitOp(op, {resTypeId, resId, scopeSubgroup, valId});
            break;
        case CohortOpType::BROADCAST:
            op = spirv::OpGroupNonUniformBroadcast;
            {
                uint32_t sourceId = emitExpression(*cohort->sourceId, intType);
                emitOp(op, {resTypeId, resId, scopeSubgroup, valId, sourceId});
            }
            break;
        case CohortOpType::BROADCAST_FIRST:
            op = spirv::OpGroupNonUniformBroadcastFirst;
            emitOp(op, {resTypeId, resId, scopeSubgroup, valId});
            break;
        case CohortOpType::SUM:
        case CohortOpType::PRODUCT:
        case CohortOpType::MIN:
        case CohortOpType::MAX:
        case CohortOpType::AND:
        case CohortOpType::OR:
        case CohortOpType::XOR:
            {
            if (typeToDataType.find(valTypeId) == typeToDataType.end()) throw std::runtime_error("Internal Error: Missing value type metadata");
            DataType dt = typeToDataType.at(valTypeId);
                uint32_t modeId = 0; // Reduce
                if (cohort->mode == CohortMode::INCLUSIVE_SCAN) modeId = 1;
                else if (cohort->mode == CohortMode::EXCLUSIVE_SCAN) modeId = 2;

                if (cohort->opType == CohortOpType::SUM) {
                    op = (dt.baseType == BaseType::FLOAT) ? spirv::OpGroupNonUniformFAdd : spirv::OpGroupNonUniformIAdd;
                } else if (cohort->opType == CohortOpType::PRODUCT) {
                    op = (dt.baseType == BaseType::FLOAT) ? spirv::OpGroupNonUniformFMul : spirv::OpGroupNonUniformIMul;
                } else if (cohort->opType == CohortOpType::MIN) {
                    if (dt.baseType == BaseType::FLOAT) op = spirv::OpGroupNonUniformFMin;
                    else op = (dt.baseType == BaseType::UINT) ? spirv::OpGroupNonUniformUMin : spirv::OpGroupNonUniformSMin;
                } else if (cohort->opType == CohortOpType::MAX) {
                    if (dt.baseType == BaseType::FLOAT) op = spirv::OpGroupNonUniformFMax;
                    else op = (dt.baseType == BaseType::UINT) ? spirv::OpGroupNonUniformUMax : spirv::OpGroupNonUniformSMax;
                } else if (cohort->opType == CohortOpType::AND) {
                    op = (dt.baseType == BaseType::BOOL) ? spirv::OpGroupNonUniformLogicalAnd : spirv::OpGroupNonUniformBitwiseAnd;
                } else if (cohort->opType == CohortOpType::OR) {
                    op = (dt.baseType == BaseType::BOOL) ? spirv::OpGroupNonUniformLogicalOr : spirv::OpGroupNonUniformBitwiseOr;
                } else if (cohort->opType == CohortOpType::XOR) {
                    op = (dt.baseType == BaseType::BOOL) ? spirv::OpGroupNonUniformLogicalXor : spirv::OpGroupNonUniformBitwiseXor;
                }
                
                emitOp(op, {resTypeId, resId, scopeSubgroup, modeId, valId});
            }
            break;
        default: break;
    }

    uint32_t destPtrId = emitExpression(*cohort->destination, 0, true);
    emitStore(destPtrId, resId);
}

void Emitter::emitSyncStatement(const SyncStatementNode* sync) {
    uint32_t intType = getOrCreateBaseType(BaseType::INT);
    uint32_t scopeWorkgroup = getOrCreateConstant(2, intType); // Workgroup (2)
    
    // WorkgroupMemory (0x100) | AcquireRelease (0x8) | UniformMemory (0x40) | ImageMemory (0x800)
    uint32_t semantics = 0x100 | 0x8 | 0x40 | 0x800;
    uint32_t semanticsId = getOrCreateConstant(semantics, intType);
    
    emitOp(spirv::OpControlBarrier, {scopeWorkgroup, scopeWorkgroup, semanticsId});
}

void Emitter::emitInquireStatement(const InquireStatementNode* inquire) {
    if (inquire->queryType == InquireQueryType::RAY_QUERY) {
        emitRayQueryInquire(inquire);
        return;
    }
    currentCapabilities.insert(spirv::CapabilityImageQuery);
    uint32_t imgVarId = lookupVariableId(inquire->resourceName);
    uint32_t imgTypeId = lookupVariableTypeId(inquire->resourceName);

    uint32_t imgValId = allocateId();
    emitOp(spirv::OpLoad, {imgTypeId, imgValId, imgVarId});
    
    uint32_t resId = allocateId();
    uint32_t resTypeId = 0; 
    
    if (auto destIdent = dynamic_cast<const IdentifierNode*>(inquire->destination.get())) {
        if (variableTypeIds.count(destIdent->name)) resTypeId = variableTypeIds.at(destIdent->name);
        else throw std::runtime_error("Internal Error: Missing type for destination: " + destIdent->name);
    }

    if (imageMetadata.count(inquire->resourceName)) {
        auto& meta = imageMetadata.at(inquire->resourceName);
        uint32_t finalImgValId = imgValId;
        
        // If it's a sampled image (combined), we need to extract the base image for queries
        if (meta.sampledFlag == 1) {
            uint32_t imageOnlyId = allocateId();
            // Note: We need the image type ID without the 'Sampled' property.
            emitOp(spirv::OpImage, {meta.imageTypeId, imageOnlyId, imgValId});
            finalImgValId = imageOnlyId;
        }

        if (inquire->queryType == InquireQueryType::SIZE) {
            if (inquire->lod) {
                uint32_t lodId = emitExpression(*inquire->lod);
                emitOp(spirv::OpImageQuerySizeLod, {resTypeId, resId, finalImgValId, lodId});
            } else {
                if (meta.sampledFlag == 2) {
                    emitOp(spirv::OpImageQuerySize, {resTypeId, resId, finalImgValId});
                } else {
                    uint32_t intType = getOrCreateBaseType(BaseType::INT);
                    uint32_t lod0Id = getOrCreateConstant(0, intType);
                    emitOp(spirv::OpImageQuerySizeLod, {resTypeId, resId, finalImgValId, lod0Id});
                }
            }
        } else if (inquire->queryType == InquireQueryType::LEVELS) {
            emitOp(spirv::OpImageQueryLevels, {resTypeId, resId, finalImgValId});
        }
    }

    uint32_t destPtr = emitExpression(*inquire->destination, 0, true);
    emitStore(destPtr, resId);
}

void Emitter::emitInterpolate(const InterpolateNode* interp) {
    currentCapabilities.insert(spirv::CapabilityInterpolationFunction);
    
    // 1. Get interpolant address (it MUST be an input variable)
    uint32_t interpolantId = emitExpression(*interp->interpolant, 0, true);
    uint32_t interpolantTypeId = getExpressionType(*interp->interpolant);
    
    uint32_t resId = allocateId();
    uint32_t resTypeId = interpolantTypeId;
    
    switch (interp->type) {
        case InterpolateType::CENTROID:
            emitOp(spirv::OpExtInst, {resTypeId, resId, extInstSetId, 76, interpolantId});
            break;
        case InterpolateType::SAMPLE:
            {
                uint32_t intType = getOrCreateBaseType(BaseType::INT);
                uint32_t sampleId = emitExpression(*interp->sampleIndex, intType);
                emitOp(spirv::OpExtInst, {resTypeId, resId, extInstSetId, 77, interpolantId, sampleId});
            }
            break;
        case InterpolateType::OFFSET:
            {
                uint32_t floatType = getOrCreateBaseType(BaseType::FLOAT);
                uint32_t v2Type = getOrCreateType({BaseType::FLOAT, 2, 0, 0});
                uint32_t offsetId = emitExpression(*interp->offset, v2Type);
                emitOp(spirv::OpExtInst, {resTypeId, resId, extInstSetId, 78, interpolantId, offsetId});
            }
            break;
    }
    
    uint32_t destPtr = emitExpression(*interp->destination, 0, true);
    emitStore(destPtr, resId);
}

} // namespace cobolv
