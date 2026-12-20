#include "emitter.hpp"
#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace cobolv {

static spirv::ImageFormat stringToFormat(const std::string& format) {
    if (format == "RGBA32F") return spirv::ImageFormatRgba32f;
    if (format == "R32F") return spirv::ImageFormatR32f;
    if (format == "RGBA8") return spirv::ImageFormatRgba8;
    if (format == "R32I") return spirv::ImageFormatR32i;
    if (format == "R32UI") return spirv::ImageFormatR32ui;
    if (format == "RGBA16") return spirv::ImageFormatRgba16;
    if (format == "RGBA16F") return spirv::ImageFormatRgba16f;
    if (format == "R16F") return spirv::ImageFormatR16f;
    if (format == "RG32F") return spirv::ImageFormatRg32f;
    if (format == "RG16F") return spirv::ImageFormatRg16f;
    if (format == "R8") return spirv::ImageFormatR8;
    if (format == "R8Snorm") return spirv::ImageFormatR8Snorm;
    if (format == "RG8") return spirv::ImageFormatRg8;
    if (format == "RG8Snorm") return spirv::ImageFormatRg8Snorm;
    if (format == "RGBA8Snorm") return spirv::ImageFormatRgba8Snorm;
    if (format == "R16") return spirv::ImageFormatR16;
    if (format == "R16Snorm") return spirv::ImageFormatR16Snorm;
    if (format == "RG16") return spirv::ImageFormatRg16;
    if (format == "RG16Snorm") return spirv::ImageFormatRg16Snorm;
    if (format == "R32I") return spirv::ImageFormatR32i;
    if (format == "R32UI") return spirv::ImageFormatR32ui;
    if (format == "RG32I") return spirv::ImageFormatRg32i;
    if (format == "RG32UI") return spirv::ImageFormatRg32ui;
    if (format == "RGBA32I") return spirv::ImageFormatRgba32i;
    if (format == "RGBA32UI") return spirv::ImageFormatRgba32ui;
    if (format == "R16I") return spirv::ImageFormatR16i;
    if (format == "R16UI") return spirv::ImageFormatR16ui;
    if (format == "RG16I") return spirv::ImageFormatRg16i;
    if (format == "RG16UI") return spirv::ImageFormatRg16ui;
    if (format == "RGBA16I") return spirv::ImageFormatRgba16i;
    if (format == "RGBA16UI") return spirv::ImageFormatRgba16ui;
    if (format == "R8I") return spirv::ImageFormatR8i;
    if (format == "R8UI") return spirv::ImageFormatR8ui;
    if (format == "RG8I") return spirv::ImageFormatRg8i;
    if (format == "RG8UI") return spirv::ImageFormatRg8ui;
    if (format == "RGBA8I") return spirv::ImageFormatRgba8i;
    if (format == "RGBA8UI") return spirv::ImageFormatRgba8ui;
    if (format == "RGB10A2") return spirv::ImageFormatRgb10A2;
    if (format == "RGB10A2UI") return spirv::ImageFormatRgb10a2ui;
    if (format == "R11FG11FB10F") return spirv::ImageFormatR11fG11fB10f;
    
    return spirv::ImageFormatUnknown;
}

static bool isExtendedFormat(spirv::ImageFormat fmt) {
    switch (fmt) {
        case spirv::ImageFormatRgba32f:
        case spirv::ImageFormatRgba16f:
        case spirv::ImageFormatR32f:
        case spirv::ImageFormatRgba8:
        case spirv::ImageFormatRgba8Snorm:
        case spirv::ImageFormatRgba32i:
        case spirv::ImageFormatRgba16i:
        case spirv::ImageFormatRgba8i:
        case spirv::ImageFormatR32i:
        case spirv::ImageFormatRgba32ui:
        case spirv::ImageFormatRgba16ui:
        case spirv::ImageFormatRgba8ui:
        case spirv::ImageFormatR32ui:
        case spirv::ImageFormatUnknown:
            return false;
        default:
            return true;
    }
}

void Emitter::emitInputOutput(const ProgramNode& program) {}

void Emitter::emitInputOutputWithAdvancedTypes(const ProgramNode& program, const std::map<std::string, FDMeta>& fdMetas) {
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::INPUT_OUTPUT) {
            for (const auto& section : div->sections) {
                for (const auto& node : section->children) {
                    if (auto sel = dynamic_cast<SelectNode*>(node.get())) {
                        imageOrgs[sel->name] = sel->organization;

                        if (sel->organization == OrganizationType::SAMPLER) {
                            uint32_t varId = lookupVariableId(sel->name);
                            if (samplerTypeId == 0) {
                                samplerTypeId = allocateId();
                                emitOp(spirv::OpTypeSampler, {samplerTypeId});
                            }
                            uint32_t ptrTypeId = getOrCreatePointerType(samplerTypeId, spirv::StorageClassUniformConstant);
                            variableTypeIds[sel->name] = samplerTypeId;
                            emitOp(spirv::OpVariable, {ptrTypeId, varId, (uint32_t)spirv::StorageClassUniformConstant});
                        } else if (sel->organization == OrganizationType::ACCELERATION_STRUCTURE) {
                            uint32_t varId = lookupVariableId(sel->name);
                            if (accelStructTypeId == 0) {
                                accelStructTypeId = allocateId();
                                emitOp(spirv::OpTypeAccelerationStructureKHR, {accelStructTypeId});
                            }
                            uint32_t ptrTypeId = getOrCreatePointerType(accelStructTypeId, spirv::StorageClassUniformConstant);
                            variableTypeIds[sel->name] = accelStructTypeId;
                            emitOp(spirv::OpVariable, {ptrTypeId, varId, (uint32_t)spirv::StorageClassUniformConstant});
                        } else if (sel->organization == OrganizationType::ACCESS_PUSH) {
                            pushConstantSelectName = sel->name;
                        } else if (sel->organization >= OrganizationType::IMAGE_1D && sel->organization <= OrganizationType::STORAGE_CUBE_ARRAY) {
                            uint32_t varId = lookupVariableId(sel->name);
                            BaseType sType = BaseType::FLOAT;
                            spirv::ImageFormat fmt = spirv::ImageFormatUnknown;
                            if (fdMetas.count(sel->name)) {
                                sType = fdMetas.at(sel->name).sampledType;
                                fmt = stringToFormat(fdMetas.at(sel->name).format);
                            }
                            
                            uint32_t sampledId = getOrCreateBaseType(sType);
                            
                            // Map OrganizationType to SPIR-V parameters
                            spirv::Dim dim = spirv::Dim2D;
                            uint32_t arrayed = 0;
                            uint32_t sampledFlag = 1; // 1=Sampled, 2=Storage
                            bool isCombined = false;
                            
                            OrganizationType org = sel->organization;
                            if (org >= OrganizationType::IMAGE_1D && org <= OrganizationType::IMAGE_CUBE_ARRAY) {
                                sampledFlag = 1; isCombined = true;
                            } else if (org >= OrganizationType::TEXTURE_1D && org <= OrganizationType::TEXTURE_CUBE_ARRAY) {
                                sampledFlag = 1; isCombined = false;
                            } else if (org >= OrganizationType::STORAGE_1D && org <= OrganizationType::STORAGE_CUBE_ARRAY) {
                                sampledFlag = 2; isCombined = false;
                            }
                            
                            if (isExtendedFormat(fmt)) {
                                currentCapabilities.insert(spirv::CapabilityStorageImageExtendedFormats);
                            }
                            
                            
                            // Determine dimension and arrayed flag
                            if (org == OrganizationType::IMAGE_1D || org == OrganizationType::TEXTURE_1D || org == OrganizationType::STORAGE_1D) {
                                dim = spirv::Dim1D;
                                currentCapabilities.insert(spirv::CapabilitySampled1D);
                                currentCapabilities.insert(spirv::CapabilityImage1D);
                            } else if (org == OrganizationType::IMAGE_3D || org == OrganizationType::TEXTURE_3D || org == OrganizationType::STORAGE_3D) {
                                dim = spirv::Dim3D;
                            } else if (org == OrganizationType::IMAGE_1D_ARRAY || org == OrganizationType::TEXTURE_1D_ARRAY || org == OrganizationType::STORAGE_1D_ARRAY) {
                                dim = spirv::Dim1D; arrayed = 1;
                                currentCapabilities.insert(spirv::CapabilitySampled1D);
                                currentCapabilities.insert(spirv::CapabilityImage1D);
                            } else if (org == OrganizationType::IMAGE_2D_ARRAY || org == OrganizationType::TEXTURE_2D_ARRAY || org == OrganizationType::STORAGE_2D_ARRAY) {
                                dim = spirv::Dim2D; arrayed = 1;
                            } else if (org == OrganizationType::IMAGE_CUBE || org == OrganizationType::TEXTURE_CUBE || org == OrganizationType::STORAGE_CUBE) {
                                dim = spirv::DimCube;
                            } else if (org == OrganizationType::IMAGE_CUBE_ARRAY || org == OrganizationType::TEXTURE_CUBE_ARRAY || org == OrganizationType::STORAGE_CUBE_ARRAY) {
                                dim = spirv::DimCube; arrayed = 1;
                                currentCapabilities.insert(spirv::CapabilitySampledCubeArray);
                                currentCapabilities.insert(spirv::CapabilityImageCubeArray);
                            }
                            
                            std::string imgKey = std::to_string(sampledId) + "," + std::to_string(sampledFlag) + "," + 
                                               std::to_string((uint32_t)dim) + "," + std::to_string(arrayed) + "," + 
                                               std::to_string((uint32_t)fmt);
                            
                            uint32_t imgTypeId = 0;
                            if (imageTypeCache.count(imgKey)) {
                                imgTypeId = imageTypeCache[imgKey];
                            } else {
                                imgTypeId = allocateId();
                                imageTypeCache[imgKey] = imgTypeId;
                                emitOp(spirv::OpTypeImage, {imgTypeId, sampledId, (uint32_t)dim, 0, arrayed, 0, sampledFlag, (uint32_t)fmt});
                            }
                            
                            imageMetadata[sel->name] = {fmt, sampledFlag, sampledId, imgTypeId, org};
                            
                            uint32_t finalTypeId = imgTypeId;
                            if (isCombined) {
                                finalTypeId = getOrCreateSampledImageType(imgTypeId);
                            }
                            
                            uint32_t ptrTypeId = getOrCreatePointerType(finalTypeId, spirv::StorageClassUniformConstant);
                            variableTypeIds[sel->name] = finalTypeId;
                            emitOp(spirv::OpVariable, {ptrTypeId, varId, (uint32_t)spirv::StorageClassUniformConstant});
                        }
                    }
                }
            }
        }
    }
}

uint32_t Emitter::getOrCreateBasedRecordPointerType(const std::string& recordName) {
    if (recordName.empty()) return getOrCreateGenericPointerType();
    auto it = basedRecords.find(recordName);
    if (it == basedRecords.end()) {
        throw std::runtime_error("Internal Error: Unknown BASED record: " + recordName);
    }
    BasedRecordInfo& info = it->second;
    if (info.physPtrTypeId != 0) {
        return info.physPtrTypeId;
    }
    info.physPtrTypeId = allocateId();
    emitOp(spirv::OpTypeForwardPointer, {info.physPtrTypeId, (uint32_t)spirv::StorageClassPhysicalStorageBuffer});
    typeToDataType[info.physPtrTypeId] = {BaseType::POINTER, 0, 0, 0, recordName};
    return info.physPtrTypeId;
}

uint32_t Emitter::getOrCreateGenericPointerType() {
    if (genericPtrTypeId != 0) return genericPtrTypeId;
    uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
    uint32_t blockTypeId = allocateId();
    emitOp(spirv::OpTypeStruct, {blockTypeId, uintType});
    emitOp(spirv::OpDecorate, {blockTypeId, (uint32_t)spirv::DecorationBlock});
    emitOp(spirv::OpMemberDecorate, {blockTypeId, 0, (uint32_t)spirv::DecorationOffset, 0});
    blockDecs[blockTypeId] = spirv::DecorationBlock;
    emitOpName(blockTypeId, "_GenericPointerBlock");

    genericPtrTypeId = allocateId();
    emitOp(spirv::OpTypePointer, {genericPtrTypeId, (uint32_t)spirv::StorageClassPhysicalStorageBuffer, blockTypeId});
    std::string ptrKey = std::to_string(blockTypeId) + "_" + std::to_string((int)spirv::StorageClassPhysicalStorageBuffer);
    typeCache[ptrKey] = genericPtrTypeId;
    pointerBaseTypeIds[genericPtrTypeId] = blockTypeId;
    typeToDataType[genericPtrTypeId] = {BaseType::POINTER, 0, 0, 0, ""};
    return genericPtrTypeId;
}

uint32_t Emitter::getOrCreateNullConstant(uint32_t ptrTypeId) {
    uint32_t zeroId = getOrCreateUint64Constant(0);
    uint32_t id = allocateId();
    emitOp(spirv::OpConvertUToPtr, {ptrTypeId, id, zeroId});
    return id;
}

uint32_t Emitter::emitPointerBitcast(uint32_t valId, uint32_t srcTypeId, uint32_t dstTypeId) {
    if (dstTypeId == 0 || srcTypeId == dstTypeId) return valId;
    uint32_t resId = allocateId();
    emitOp(spirv::OpBitcast, {dstTypeId, resId, valId});
    return resId;
}

uint32_t Emitter::getOrCreateUint64Type() {
    if (uint64TypeId != 0) return uint64TypeId;
    uint64TypeId = allocateId();
    emitOp(spirv::OpTypeInt, {uint64TypeId, 64, 0});
    return uint64TypeId;
}

uint32_t Emitter::getOrCreateUint64Constant(uint64_t value) {
    std::string key = "u64_" + std::to_string(value);
    if (constantIds.count(key)) return constantIds[key];
    uint32_t typeId = getOrCreateUint64Type();
    uint32_t id = allocateId();
    uint32_t lo = (uint32_t)(value & 0xFFFFFFFFULL);
    uint32_t hi = (uint32_t)(value >> 32);
    emitOp(spirv::OpConstant, {typeId, id, lo, hi});
    constantIds[key] = id;
    return id;
}

uint32_t Emitter::emitAdvanceBasedPointer(const std::string& recordName, uint32_t basePtrId, uint32_t offsetId, uint32_t offsetTypeId, bool negate) {
    const auto& info = basedRecords.at(recordName);
    uint32_t u64Type = getOrCreateUint64Type();
    uint32_t off64 = allocateId();
    bool isSigned = !typeToDataType.count(offsetTypeId) || typeToDataType.at(offsetTypeId).baseType == BaseType::INT;
    emitOp(isSigned ? spirv::OpSConvert : spirv::OpUConvert, {u64Type, off64, offsetId});
    if (negate) {
        uint32_t negId = allocateId();
        emitOp(spirv::OpSNegate, {u64Type, negId, off64});
        off64 = negId;
    }
    uint32_t strideId = getOrCreateUint64Constant(info.stride);
    uint32_t byteOffId = allocateId();
    emitOp(spirv::OpIMul, {u64Type, byteOffId, off64, strideId});
    uint32_t addrId = allocateId();
    emitOp(spirv::OpConvertPtrToU, {u64Type, addrId, basePtrId});
    uint32_t newAddrId = allocateId();
    emitOp(spirv::OpIAdd, {u64Type, newAddrId, addrId, byteOffId});
    uint32_t newPtrId = allocateId();
    emitOp(spirv::OpConvertUToPtr, {info.physPtrTypeId, newPtrId, newAddrId});
    return newPtrId;
}

void Emitter::emitBasedRecords(const ProgramNode& program) {
    // Pass 1: register all layout definitions (TYPEDEFs and standalone BASED records)
    // so forward pointers can resolve any order or cycles, and collect typed BASED windows.
    std::vector<const DataItemNode*> layoutRecords;
    std::vector<const DataItemNode*> typedInstances;
    for (const auto& div : program.divisions) {
        if (div->divisionType != TokenType::DATA) continue;
        for (const auto& section : div->sections) {
            if (section->getSectionType() != SectionType::LINKAGE) continue;
            for (const auto& node : section->children) {
                if (auto dataItem = dynamic_cast<const DataItemNode*>(node.get())) {
                    if (dataItem->isTypedef || (dataItem->isBased && dataItem->typeName.empty())) {
                        BasedRecordInfo info;
                        info.layout = (dataItem->layout == LayoutType::DEFAULT) ? LayoutType::STD430 : dataItem->layout;
                        basedRecords[dataItem->name] = info;
                        layoutRecords.push_back(dataItem);
                    } else if (dataItem->isBased && !dataItem->typeName.empty()) {
                        typedInstances.push_back(dataItem);
                    }
                }
            }
        }
    }

    // Pass 2: emit struct types, PhysicalStorageBuffer pointer types, and Private pointer variables for standalone BASED records.
    for (const DataItemNode* dataItem : layoutRecords) {
        BasedRecordInfo& info = basedRecords[dataItem->name];
        LayoutType lt = info.layout;

        struct MemberTmp {
            std::string name;
            uint32_t typeId;
            uint32_t elemAlign;
            DataType dt;
            const DataItemNode* node;
        };
        std::vector<uint32_t> memberTypeIds;
        std::vector<MemberTmp> members;
        bool hasUnbounded = false;

        for (const auto& rec : dataItem->children) {
            uint32_t tid = getOrCreateType(rec->dataType);

            uint32_t elemSize = 0, elemAlign = 4;
            if (lt == LayoutType::STD140) calculateStd140Layout(rec->dataType, elemSize, elemAlign);
            else if (lt == LayoutType::SCALAR) calculateScalarLayout(rec->dataType, elemSize, elemAlign);
            else calculateStd430Layout(rec->dataType, elemSize, elemAlign);

            if (rec->occursCount > 0 || rec->isUnbounded) {
                uint32_t arrayTypeId = allocateId();
                if (rec->isUnbounded) {
                    hasUnbounded = true;
                    emitOp(spirv::OpTypeRuntimeArray, {arrayTypeId, tid});
                } else {
                    uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
                    uint32_t countId = getOrCreateConstant(rec->occursCount, uintType);
                    emitOp(spirv::OpTypeArray, {arrayTypeId, tid, countId});
                }
                arrayElementTypeIds[arrayTypeId] = tid;

                uint32_t stride = elemSize;
                if (stride % elemAlign != 0) stride += elemAlign - (stride % elemAlign);
                if (lt == LayoutType::STD140 && stride < 16) stride = 16;
                emitOp(spirv::OpDecorate, {arrayTypeId, (uint32_t)spirv::DecorationArrayStride, stride});
                tid = arrayTypeId;
            }

            memberTypeIds.push_back(tid);
            members.push_back({rec->name, tid, elemAlign, rec->dataType, rec.get()});
        }

        uint32_t blockTypeId = allocateId();
        std::vector<uint32_t> structOperands = {blockTypeId};
        structOperands.insert(structOperands.end(), memberTypeIds.begin(), memberTypeIds.end());
        emitOp(spirv::OpTypeStruct, structOperands);
        emitOp(spirv::OpDecorate, {blockTypeId, (uint32_t)spirv::DecorationBlock});
        blockDecs[blockTypeId] = spirv::DecorationBlock;
        emitOpName(blockTypeId, "_" + dataItem->name + "Block");
        for (size_t i = 0; i < members.size(); ++i) {
            emitOpMemberName(blockTypeId, (uint32_t)i, members[i].name);
        }

        uint32_t offset = 0;
        uint32_t maxAlign = 1;
        for (uint32_t i = 0; i < (uint32_t)members.size(); ++i) {
            uint32_t mSize = 0, mAlign = 4;
            if (lt == LayoutType::STD140) calculateStd140Layout(members[i].dt, mSize, mAlign);
            else if (lt == LayoutType::SCALAR) calculateScalarLayout(members[i].dt, mSize, mAlign);
            else calculateStd430Layout(members[i].dt, mSize, mAlign);

            if (lt == LayoutType::STD140 && (members[i].node->occursCount > 0 || members[i].node->isUnbounded)) {
                if (mAlign < 16) mAlign = 16;
            }
            if (mAlign > maxAlign) maxAlign = mAlign;

            if (offset % mAlign != 0) offset += mAlign - (offset % mAlign);
            emitOp(spirv::OpMemberDecorate, {blockTypeId, i, (uint32_t)spirv::DecorationOffset, offset});

            if (members[i].dt.matrixRows > 0) {
                emitOp(spirv::OpMemberDecorate, {blockTypeId, i, (uint32_t)spirv::DecorationColMajor});
                uint32_t colStride = (uint32_t)members[i].dt.matrixRows * 4;
                if (lt == LayoutType::STD140 && colStride < 16) colStride = 16;
                emitOp(spirv::OpMemberDecorate, {blockTypeId, i, (uint32_t)spirv::DecorationMatrixStride, colStride});
            }

            info.members[members[i].name] = {i, members[i].typeId, members[i].elemAlign, members[i].node};

            if (members[i].node->occursCount > 0) {
                uint32_t stride = mSize;
                if (stride % members[i].elemAlign != 0) stride += members[i].elemAlign - (stride % members[i].elemAlign);
                if (lt == LayoutType::STD140 && stride < 16) stride = 16;
                offset += stride * members[i].node->occursCount;
            } else if (!members[i].node->isUnbounded) {
                offset += mSize;
            }
        }

        if (!hasUnbounded) {
            if (lt == LayoutType::STD140 && maxAlign < 16) maxAlign = 16;
            if (offset % maxAlign != 0) offset += maxAlign - (offset % maxAlign);
            info.stride = offset;
        }

        if (info.physPtrTypeId == 0) {
            info.physPtrTypeId = allocateId();
        }
        emitOp(spirv::OpTypePointer, {info.physPtrTypeId, (uint32_t)spirv::StorageClassPhysicalStorageBuffer, blockTypeId});
        std::string ptrKey = std::to_string(blockTypeId) + "_" + std::to_string((int)spirv::StorageClassPhysicalStorageBuffer);
        typeCache[ptrKey] = info.physPtrTypeId;
        pointerBaseTypeIds[info.physPtrTypeId] = blockTypeId;
        typeToDataType[info.physPtrTypeId] = {BaseType::POINTER, 0, 0, 0, dataItem->name};

        if (!dataItem->isTypedef) {
            uint32_t varPtrTypeId = getOrCreatePointerType(info.physPtrTypeId, spirv::StorageClassPrivate);
            uint32_t varId = allocateId();
            emitOp(spirv::OpVariable, {varPtrTypeId, varId, (uint32_t)spirv::StorageClassPrivate});
            emitOpName(varId, dataItem->name);
            idStorageClasses[varId] = spirv::StorageClassPrivate;
            info.varId = varId;
        }

        info.structTypeId = blockTypeId;
        info.structEmitted = true;
    }

    // Pass 3: emit Private pointer variables for TYPE <typedef> BASED windows, sharing the typedef's SPIR-V types.
    for (const DataItemNode* inst : typedInstances) {
        BasedRecordInfo info = basedRecords.at(inst->typeName);
        uint32_t varPtrTypeId = getOrCreatePointerType(info.physPtrTypeId, spirv::StorageClassPrivate);
        uint32_t varId = allocateId();
        emitOp(spirv::OpVariable, {varPtrTypeId, varId, (uint32_t)spirv::StorageClassPrivate});
        emitOpName(varId, inst->name);
        idStorageClasses[varId] = spirv::StorageClassPrivate;
        info.varId = varId;
        basedRecords[inst->name] = info;
    }
}

void Emitter::emitTypesAndConstants(const ProgramNode& program) {
    voidTypeId = allocateId();
    emitOp(spirv::OpTypeVoid, {voidTypeId});
    
    voidFuncTypeId = allocateId();
    emitOp(spirv::OpTypeFunction, {voidFuncTypeId, voidTypeId});

    if (usesPhysicalStorageBuffer) {
        emitBasedRecords(program);
    }

    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::DATA) {
            for (const auto& section : div->sections) {
                if (section->getSectionType() == SectionType::FILE_SECTION) continue;
                
                for (const auto& node : section->children) {
                    if (auto dataItem = dynamic_cast<DataItemNode*>(node.get())) {
                        if (dataItem->isBased || dataItem->isTypedef) continue;
                        uint32_t typeId = getOrCreateType(dataItem->dataType);
                        spirv::StorageClass sc = spirv::StorageClassPrivate;
                        
                        if (dataItem->isBuiltIn && builtInMappings.count(dataItem->name)) {
                            std::string hw = builtInMappings[dataItem->name];
                            if (builtInTable.count(hw)) {
                                const auto& info = builtInTable.at(hw);
                                if (info.isConstant) {
                                    uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
                                    uint32_t x = getOrCreateConstant(localSize.x, uintType);
                                    uint32_t y = getOrCreateConstant(localSize.y, uintType);
                                    uint32_t z = getOrCreateConstant(localSize.z, uintType);
                                    uint32_t constId = allocateId();
                                    emitOp(spirv::OpConstantComposite, {typeId, constId, x, y, z});
                                    emitOpName(constId, dataItem->name);
                                    emitOp(spirv::OpDecorate, {constId, (uint32_t)spirv::DecorationBuiltIn, (uint32_t)info.builtInId});
                                    variableIds[dataItem->name] = constId;
                                    variableTypeIds[dataItem->name] = typeId;
                                    variableDataTypes[dataItem->name] = dataItem->dataType;
                                    continue;
                                }
                                
                                if (info.stageInterfaces.count(shaderStage)) {
                                    sc = info.stageInterfaces.at(shaderStage);
                                } else if (!info.stageInterfaces.empty()) {
                                    sc = info.stageInterfaces.begin()->second;
                                }
                            }
                        } else if (dataItem->isInput || section->getSectionType() == SectionType::INPUT_SECTION) {
                            sc = spirv::StorageClassInput;
                        } else if (dataItem->isOutput || section->getSectionType() == SectionType::OUTPUT_SECTION) {
                            sc = spirv::StorageClassOutput;
                        } else if (section->getSectionType() == SectionType::LOCAL_STORAGE) {
                            sc = spirv::StorageClassWorkgroup;
                        }
                        uint32_t varId;
                        if (variableIds.count(dataItem->name)) varId = variableIds[dataItem->name];
                        else { 
                            varId = allocateId(); 
                            variableIds[dataItem->name] = varId;
                            emitOpName(varId, dataItem->name);
                        }

                        // Handle BuiltIn arrays: Vulkan requires these to be arrays
                        if (dataItem->isBuiltIn && builtInMappings.count(dataItem->name)) {
                            std::string hw = builtInMappings[dataItem->name];
                            if (builtInTable.count(hw)) {
                                spirv::BuiltIn bi = builtInTable.at(hw).builtInId;
                                if (bi == spirv::BuiltInSampleMask || bi == spirv::BuiltInClipDistance || bi == spirv::BuiltInCullDistance) {
                                    // If not already an array (or if it's SampleMask which must be size 1), wrap it
                                    if (dataItem->occursCount == 0) {
                                        uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
                                        uint32_t oneId = getOrCreateConstant(1, uintType);
                                        uint32_t arrayTypeId = allocateId();
                                        emitOp(spirv::OpTypeArray, {arrayTypeId, typeId, oneId});
                                        arrayElementTypeIds[arrayTypeId] = typeId;
                                        typeId = arrayTypeId;
                                    }
                                }
                            }
                        }

                        if (dataItem->occursCount > 0) {
                            uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
                            uint32_t countId = getOrCreateConstant(dataItem->occursCount, uintType);
                            uint32_t arrayTypeId = allocateId();
                            emitOp(spirv::OpTypeArray, {arrayTypeId, typeId, countId});
                            
                            arrayElementTypeIds[arrayTypeId] = typeId;
                            typeId = arrayTypeId;
                        }

                        uint32_t ptrTypeId = getOrCreatePointerType(typeId, sc);
                        variableTypeIds[dataItem->name] = typeId;
                        variableDataTypes[dataItem->name] = dataItem->dataType;
                        std::vector<uint32_t> operands = {ptrTypeId, varId, (uint32_t)sc};
                        if (dataItem->initialValue) operands.push_back(emitExpression(*dataItem->initialValue, typeId));
                        emitOp(spirv::OpVariable, operands);
                        idStorageClasses[varId] = sc;
                    }
                }
            }
        }
    }

    // Emit hidden loop counters (Private storage class)
    if (!timesCounterIds.empty()) {
        uint32_t intType = getOrCreateBaseType(BaseType::INT);
        uint32_t ptrType = getOrCreatePointerType(intType, spirv::StorageClassPrivate);
        int index = 0;
        for (auto const& [node, id] : timesCounterIds) {
            emitOp(spirv::OpVariable, {ptrType, id, (uint32_t)spirv::StorageClassPrivate});
            emitOpName(id, "_loop_counter_" + std::to_string(index++));
        }
    }

    // Handle Push Constants, Uniform Blocks, and Storage Blocks
    std::string pushConstantSelectName;
    std::vector<std::string> uniformSelectNames;
    std::vector<std::string> storageSelectNames;
    
    for (const auto& div : program.divisions) {
        if (div->divisionType == TokenType::INPUT_OUTPUT) {
            for (const auto& section : div->sections) {
                for (const auto& node : section->children) {
                    if (auto sel = dynamic_cast<SelectNode*>(node.get())) {
                        if (sel->organization == OrganizationType::ACCESS_PUSH) pushConstantSelectName = sel->name;
                        else if (sel->organization == OrganizationType::ACCESS_UNIFORM) uniformSelectNames.push_back(sel->name);
                        else if (sel->organization == OrganizationType::ACCESS_STORAGE) storageSelectNames.push_back(sel->name);
                    }
                }
            }
        }
    }

    // I'll combine the block emission logic into a helper or just refactor.
    auto emitBlock = [&](const std::string& selName, spirv::StorageClass sc, spirv::Decoration blockDec) {
        for (const auto& div : program.divisions) {
            if (div->divisionType == TokenType::DATA) {
                for (const auto& section : div->sections) {
                    if (section->getSectionType() == SectionType::FILE_SECTION) {
                        for (const auto& child : section->children) {
                            if (auto fd = dynamic_cast<FileDescriptionNode*>(child.get())) {
                                if (fd->name == selName) {
                                    std::vector<uint32_t> memberTypeIds;
                                    struct MemberInfo { std::string name; uint32_t typeId; DataType dt; const DataItemNode* node; };
                                    std::vector<MemberInfo> members;
                                    for (const auto& rec : fd->records) {
                                        if (rec->dataType.baseType != BaseType::UNKNOWN) {
                                            uint32_t tid = getOrCreateType(rec->dataType);
                                            
                                            if (rec->occursCount > 0) {
                                                uint32_t uintType = getOrCreateBaseType(BaseType::UINT);
                                                uint32_t countId = getOrCreateConstant(rec->occursCount, uintType);
                                                uint32_t arrayTypeId = allocateId();
                                                emitOp(spirv::OpTypeArray, {arrayTypeId, tid, countId});
                                                
                                                arrayElementTypeIds[arrayTypeId] = tid;
                                                
                                                // Apply ArrayStride to the array type itself
                                                uint32_t strideSize, strideAlign;
                                                LayoutType lt = fd->layout;
                                                if (lt == LayoutType::DEFAULT) {
                                                    if (sc == spirv::StorageClassUniform) lt = LayoutType::STD140;
                                                    else lt = LayoutType::STD430;
                                                }

                                                if (lt == LayoutType::STD140) calculateStd140Layout(rec->dataType, strideSize, strideAlign);
                                                else if (lt == LayoutType::SCALAR) calculateScalarLayout(rec->dataType, strideSize, strideAlign);
                                                else calculateStd430Layout(rec->dataType, strideSize, strideAlign);
                                                
                                                uint32_t stride = strideSize;
                                                if (stride % strideAlign != 0) stride += strideAlign - (stride % strideAlign);
                                                if (lt == LayoutType::STD140 && stride < 16) stride = 16;

                                                emitOp(spirv::OpDecorate, {arrayTypeId, (uint32_t)spirv::DecorationArrayStride, stride});

                                                tid = arrayTypeId;
                                            }

                                            memberTypeIds.push_back(tid);
                                            MemberInfo mi;
                                            mi.name = rec->name;
                                            mi.typeId = tid;
                                            mi.dt = rec->dataType;
                                            mi.node = rec.get();
                                            members.push_back(mi);
                                        }
                                    }

                                    if (!memberTypeIds.empty()) {
                                        uint32_t blockTypeId = allocateId();
                                        std::vector<uint32_t> structOperands = { blockTypeId };
                                        structOperands.insert(structOperands.end(), memberTypeIds.begin(), memberTypeIds.end());
                                        emitOp(spirv::OpTypeStruct, structOperands);
                                        emitOp(spirv::OpDecorate, {blockTypeId, (uint32_t)blockDec});
                                        blockDecs[blockTypeId] = blockDec;
                                        emitOpName(blockTypeId, "_" + selName + "Block");
                                        for (size_t i = 0; i < members.size(); ++i) {
                                            emitOpMemberName(blockTypeId, (uint32_t)i, members[i].name);
                                        }

                                        uint32_t offset = 0;
                                        UniformBlockInfo info;
                                        info.typeId = blockTypeId;
                                        for (uint32_t i = 0; i < (uint32_t)memberTypeIds.size(); ++i) {
                                            uint32_t mSize, mAlign;
                                            LayoutType lt = fd->layout;
                                            if (lt == LayoutType::DEFAULT) {
                                                if (sc == spirv::StorageClassUniform) lt = LayoutType::STD140;
                                                else lt = LayoutType::STD430;
                                            }
                                            
                                            if (lt == LayoutType::STD140) calculateStd140Layout(members[i].dt, mSize, mAlign);
                                            else if (lt == LayoutType::SCALAR) calculateScalarLayout(members[i].dt, mSize, mAlign);
                                            else calculateStd430Layout(members[i].dt, mSize, mAlign);
                                            
                                            // In std140, arrays and structs always align to 16 bytes
                                            if (lt == LayoutType::STD140 && (members[i].node->occursCount > 0)) {
                                                if (mAlign < 16) mAlign = 16;
                                            }
                                            
                                            if (offset % mAlign != 0) offset += mAlign - (offset % mAlign);
                                            emitOp(spirv::OpMemberDecorate, {blockTypeId, i, (uint32_t)spirv::DecorationOffset, offset});

                                            // Matrix members need ColMajor + MatrixStride
                                            if (members[i].dt.matrixRows > 0) {
                                                emitOp(spirv::OpMemberDecorate, {blockTypeId, i, (uint32_t)spirv::DecorationColMajor});
                                                // MatrixStride = size of one column vector (rows * 4 bytes), >= 16 in std140
                                                uint32_t colStride = (uint32_t)members[i].dt.matrixRows * 4;
                                                if (lt == LayoutType::STD140 && colStride < 16) colStride = 16;
                                                emitOp(spirv::OpMemberDecorate, {blockTypeId, i, (uint32_t)spirv::DecorationMatrixStride, colStride});
                                            }
                                            
                                            info.members[members[i].name] = {i, members[i].typeId, members[i].node};
                                            
                                            if (members[i].node->occursCount > 0) {
                                                uint32_t strideSize, strideAlign;
                                                if (lt == LayoutType::STD140) calculateStd140Layout(members[i].dt, strideSize, strideAlign);
                                                else if (lt == LayoutType::SCALAR) calculateScalarLayout(members[i].dt, strideSize, strideAlign);
                                                else calculateStd430Layout(members[i].dt, strideSize, strideAlign);
                                                
                                                uint32_t stride = strideSize;
                                                if (stride % strideAlign != 0) stride += strideAlign - (stride % strideAlign);
                                                if (lt == LayoutType::STD140 && stride < 16) stride = 16;
                                                
                                                offset += stride * members[i].node->occursCount;
                                            } else {
                                                offset += mSize;
                                            }
                                        }

                                        uint32_t varId;
                                        if (sc == spirv::StorageClassPushConstant) {
                                            pushConstantId = allocateId(); varId = pushConstantId;
                                            pushConstantTypeId = blockTypeId;
                                            for(auto const& [k, v] : info.members) pushConstantMembers[k] = v;
                                        } else {
                                            varId = lookupVariableId(selName);
                                            info.varId = varId;
                                            uniformBlocks[selName] = info;
                                        }
                                        
                                        uint32_t ptrId = getOrCreatePointerType(blockTypeId, sc);
                                        emitOp(spirv::OpVariable, {ptrId, varId, (uint32_t)sc});
                                        emitOpName(varId, selName);
                                        idStorageClasses[varId] = sc;
                                        variableTypeIds[selName] = blockTypeId;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    };

    if (!pushConstantSelectName.empty()) emitBlock(pushConstantSelectName, spirv::StorageClassPushConstant, spirv::DecorationBlock);
    for (const auto& name : uniformSelectNames) emitBlock(name, spirv::StorageClassUniform, spirv::DecorationBlock);
    for (const auto& name : storageSelectNames) {
        if (spirv14) emitBlock(name, spirv::StorageClassStorageBuffer, spirv::DecorationBlock);
        else emitBlock(name, spirv::StorageClassUniform, spirv::DecorationBufferBlock);
    }

    if (debugInfo && fileStringId != 0 && debugSetId != 0) {
        auto oldStream = currentStream;
        currentStream = &typeStream;

        uintTypeId = getOrCreateBaseType(BaseType::UINT);

        debugNoneId = allocateId();
        emitOp(spirv::OpExtInst, { voidTypeId, debugNoneId, debugSetId, 0 }); // 0 = DebugInfoNone

        debugSourceId = allocateId();
        if (sourceTextId != 0) {
            emitOp(spirv::OpExtInst, { voidTypeId, debugSourceId, debugSetId, 35, fileStringId, sourceTextId }); // 35 = DebugSource with embedded source
        } else {
            emitOp(spirv::OpExtInst, { voidTypeId, debugSourceId, debugSetId, 35, fileStringId }); // 35 = DebugSource without embedded source
        }

        uint32_t versionId = getOrCreateConstant(1, uintTypeId);
        uint32_t dwarfVersionId = getOrCreateConstant(4, uintTypeId);
        uint32_t languageId = getOrCreateConstant(0, uintTypeId); // 0 = Unknown

        compUnitId = allocateId();
        emitOp(spirv::OpExtInst, { voidTypeId, compUnitId, debugSetId, 1, versionId, dwarfVersionId, debugSourceId, languageId }); // 1 = DebugCompilationUnit

        // 1. Emit DebugFunction for MAIN entry point
        int mainFuncLine = 1;
        for (const auto& div : program.divisions) {
            if (div->divisionType == TokenType::PROCEDURE) {
                if (div->line > 0) {
                    mainFuncLine = div->line;
                }
                break;
            }
        }

        uint32_t flagsZeroId = getOrCreateConstant(0, uintTypeId);

        uint32_t voidDebugTypeId = getOrCreateDebugType(voidTypeId);
        uint32_t mainFuncTypeDebugId = allocateId();
        emitOp(spirv::OpExtInst, { voidTypeId, mainFuncTypeDebugId, debugSetId, 8, flagsZeroId, voidDebugTypeId }); // 8 = DebugTypeFunction

        uint32_t mainFuncNameId = allocateId();
        emitOpString(spirv::OpString, mainFuncNameId, "MAIN");
        uint32_t mainFuncLineId = getOrCreateConstant(mainFuncLine, uintTypeId);
        uint32_t mainFuncColId = getOrCreateConstant(1, uintTypeId);

        uint32_t flagsPublicId = getOrCreateConstant(3, uintTypeId);
        debugMainFuncId = allocateId();
        emitOp(spirv::OpExtInst, {
            voidTypeId, debugMainFuncId, debugSetId, 20, // 20 = DebugFunction
            mainFuncNameId, mainFuncTypeDebugId, debugSourceId,
            mainFuncLineId, mainFuncColId, compUnitId, mainFuncNameId,
            flagsPublicId, mainFuncLineId
        });

        // One DebugFunction per PERFORMed paragraph.
        for (auto& para : paragraphFunctions) {
            uint32_t nameId = allocateId();
            emitOpString(spirv::OpString, nameId, para.section->name);
            uint32_t lineId = getOrCreateConstant(para.section->line > 0 ? para.section->line : mainFuncLine, uintTypeId);
            para.debugFunctionId = allocateId();
            emitOp(spirv::OpExtInst, {
                voidTypeId, para.debugFunctionId, debugSetId, 20, // 20 = DebugFunction
                nameId, mainFuncTypeDebugId, debugSourceId,
                lineId, mainFuncColId, compUnitId, nameId,
                flagsPublicId, lineId
            });
        }



        uint32_t compilerSigId = allocateId();
        emitOpString(spirv::OpString, compilerSigId, "cobolv");
        uint32_t compilerArgsId = allocateId();
        emitOpString(spirv::OpString, compilerArgsId, "-g");



        // 2. Emit DebugGlobalVariable for all program variables
        std::map<std::string, int> variableLines;
        std::map<std::string, int> variableColumns;
        for (const auto& div : program.divisions) {
            if (div->divisionType == TokenType::DATA) {
                for (const auto& section : div->sections) {
                    for (const auto& node : section->children) {
                        if (auto dataItem = dynamic_cast<DataItemNode*>(node.get())) {
                            variableLines[dataItem->name] = dataItem->line;
                            variableColumns[dataItem->name] = dataItem->column;
                        }
                    }
                }
            }
        }

        for (const auto& [name, varId] : variableIds) {
            uint32_t spirvTypeId = variableTypeIds.count(name) ? variableTypeIds.at(name) : 0;
            uint32_t valTypeId = pointerBaseTypeIds.count(spirvTypeId) ? pointerBaseTypeIds.at(spirvTypeId) : spirvTypeId;
            
            uint32_t debugTypeId = getOrCreateDebugType(valTypeId);
            
            uint32_t varNameId = allocateId();
            emitOpString(spirv::OpString, varNameId, name);
            
            int varLine = variableLines.count(name) ? variableLines.at(name) : 1;
            int varCol = variableColumns.count(name) ? variableColumns.at(name) : 1;
            uint32_t varLineId = getOrCreateConstant(varLine, uintTypeId);
            uint32_t varColId = getOrCreateConstant(varCol, uintTypeId);
            
            uint32_t flagsDefinitionId = getOrCreateConstant(8, uintTypeId);
            uint32_t debugGlobalVarId = allocateId();
            emitOp(spirv::OpExtInst, {
                voidTypeId, debugGlobalVarId, debugSetId, 18, // 18 = DebugGlobalVariable
                varNameId, debugTypeId, debugSourceId, varLineId, varColId,
                compUnitId, varNameId, varId, flagsDefinitionId
            });
        }

        if (pushConstantId != 0 && pushConstantTypeId != 0) {
            uint32_t debugTypeId = getOrCreateDebugType(pushConstantTypeId);
            uint32_t varNameId = allocateId();
            emitOpString(spirv::OpString, varNameId, pushConstantSelectName);
            
            uint32_t varLineId = getOrCreateConstant(1, uintTypeId);
            uint32_t varColId = getOrCreateConstant(1, uintTypeId);
            uint32_t flagsDefinitionId = getOrCreateConstant(8, uintTypeId);
            
            uint32_t debugGlobalVarId = allocateId();
            emitOp(spirv::OpExtInst, {
                voidTypeId, debugGlobalVarId, debugSetId, 18, // 18 = DebugGlobalVariable
                varNameId, debugTypeId, debugSourceId, varLineId, varColId,
                compUnitId, varNameId, pushConstantId, flagsDefinitionId
            });
        }

        for (const auto& [blockName, blockInfo] : uniformBlocks) {
            if (blockInfo.varId != 0 && blockInfo.typeId != 0) {
                uint32_t debugTypeId = getOrCreateDebugType(blockInfo.typeId);
                uint32_t varNameId = allocateId();
                emitOpString(spirv::OpString, varNameId, blockName);
                
                uint32_t varLineId = getOrCreateConstant(1, uintTypeId);
                uint32_t varColId = getOrCreateConstant(1, uintTypeId);
                uint32_t flagsDefinitionId = getOrCreateConstant(8, uintTypeId);
                
                uint32_t debugGlobalVarId = allocateId();
                emitOp(spirv::OpExtInst, {
                    voidTypeId, debugGlobalVarId, debugSetId, 18, // 18 = DebugGlobalVariable
                    varNameId, debugTypeId, debugSourceId, varLineId, varColId,
                    compUnitId, varNameId, blockInfo.varId, flagsDefinitionId
                });
            }
        }

        currentStream = oldStream;
    }
}

uint32_t Emitter::getOrCreateBaseType(BaseType type) {
    if (baseTypeIds.count(type)) return baseTypeIds[type];
    uint32_t id = allocateId();
    baseTypeIds[type] = id;
    switch (type) {
        case BaseType::FLOAT: emitOp(spirv::OpTypeFloat, {id, 32}); break;
        case BaseType::INT: emitOp(spirv::OpTypeInt, {id, 32, 1}); break;
        case BaseType::UINT: emitOp(spirv::OpTypeInt, {id, 32, 0}); break;
        case BaseType::BOOL: emitOp(spirv::OpTypeBool, {id}); break;
        case BaseType::RAY_QUERY: emitOp(spirv::OpTypeRayQueryKHR, {id}); break;
        default: break;
    }
    typeToDataType[id] = {type, 0, 0, 0};
    return id;
}

uint32_t Emitter::getOrCreateType(const DataType& type) {
    if (type.baseType == BaseType::POINTER) {
        return getOrCreateBasedRecordPointerType(type.pointerTo);
    }
    std::string key = std::to_string((int)type.baseType) + "," + std::to_string(type.vectorSize) + "," + std::to_string(type.matrixRows) + "," + std::to_string(type.matrixCols);
    if (typeCache.count(key)) return typeCache[key];
    uint32_t baseId = getOrCreateBaseType(type.baseType);
    // Note: resultId might be baseId if it's a scalar.
    // I'll populate the map after I have the final resultId.
    uint32_t resultId = baseId;

    if (type.vectorSize > 0) {
        resultId = allocateId();
        emitOp(spirv::OpTypeVector, {resultId, baseId, (uint32_t)type.vectorSize});
    } else if (type.matrixRows > 0) {
        // Reuse the existing vector type for the column — don't emit a fresh OpTypeVector.
        DataType colVecType = {type.baseType, type.matrixRows, 0, 0};
        uint32_t colVecId = getOrCreateType(colVecType);
        resultId = allocateId();
        emitOp(spirv::OpTypeMatrix, {resultId, colVecId, (uint32_t)type.matrixCols});
    }
    typeCache[key] = resultId;
    typeToDataType[resultId] = type;
    return resultId;
}

uint32_t Emitter::getOrCreateStructType(const std::vector<uint32_t>& memberTypeIds) {
    if (structTypeCache.count(memberTypeIds)) return structTypeCache[memberTypeIds];

    uint32_t id = allocateId();
    std::vector<uint32_t> operands = { id };
    operands.insert(operands.end(), memberTypeIds.begin(), memberTypeIds.end());
    
    // We need to emit this in the types section.
    // If we are currently in a function, this will be invalid.
    // For now, we assume it's called during emitTypesAndConstants.
    emitOp(spirv::OpTypeStruct, operands);
    structTypeCache[memberTypeIds] = id;
    return id;
}

uint32_t Emitter::getOrCreatePointerType(uint32_t typeId, spirv::StorageClass storageClass) {
    std::string key = std::to_string(typeId) + "_" + std::to_string((int)storageClass);
    if (typeCache.count(key)) return typeCache[key];
    uint32_t id = allocateId();
    emitOp(spirv::OpTypePointer, {id, (uint32_t)storageClass, typeId});
    typeCache[key] = id;
    pointerBaseTypeIds[id] = typeId;
    return id;
}

uint32_t Emitter::getOrCreateDebugType(uint32_t typeId) {
    if (typeId == 0) return debugNoneId;
    if (debugTypeCache.count(typeId)) return debugTypeCache[typeId];
    
    uint32_t debugTypeId = 0;
    uint32_t flagsZeroId = getOrCreateConstant(0, uintTypeId);
    
    if (typeId == voidTypeId) {
        return typeId;
    }
    
    if (typeToDataType.count(typeId) && typeToDataType.at(typeId).baseType != BaseType::RAY_QUERY) {
        const auto& dt = typeToDataType.at(typeId);
        
        if (dt.vectorSize > 0) {
            uint32_t baseDebugTypeId = getOrCreateDebugType(getOrCreateBaseType(dt.baseType));
            uint32_t componentCountId = getOrCreateConstant(dt.vectorSize, uintTypeId);
            
            debugTypeId = allocateId();
            emitOp(spirv::OpExtInst, { voidTypeId, debugTypeId, debugSetId, 6, baseDebugTypeId, componentCountId }); // 6 = DebugTypeVector
        } else if (dt.matrixRows > 0) {
            DataType colVecType = {dt.baseType, dt.matrixRows, 0, 0};
            uint32_t colVecDebugTypeId = getOrCreateDebugType(getOrCreateType(colVecType));
            uint32_t colCountId = getOrCreateConstant(dt.matrixCols, uintTypeId);
            uint32_t colMajorId = getOrCreateConstant(1, uintTypeId); // 1 = true
            
            debugTypeId = allocateId();
            emitOp(spirv::OpExtInst, { voidTypeId, debugTypeId, debugSetId, 108, colVecDebugTypeId, colCountId, colMajorId }); // 108 = DebugTypeMatrix
        } else {
            uint32_t nameId = allocateId();
            uint32_t encodingValue = 0;
            uint32_t bitSize = 32;
            if (dt.baseType == BaseType::INT) {
                emitOpString(spirv::OpString, nameId, "int");
                encodingValue = 4; // Signed
            } else if (dt.baseType == BaseType::UINT) {
                emitOpString(spirv::OpString, nameId, "uint");
                encodingValue = 6; // Unsigned
            } else if (dt.baseType == BaseType::FLOAT) {
                emitOpString(spirv::OpString, nameId, "float");
                encodingValue = 3; // Float
            } else if (dt.baseType == BaseType::BOOL) {
                emitOpString(spirv::OpString, nameId, "bool");
                encodingValue = 2; // Boolean
            } else if (dt.baseType == BaseType::POINTER) {
                emitOpString(spirv::OpString, nameId, "uint64_t");
                encodingValue = 6; // Unsigned
                bitSize = 64;
            } else {
                emitOpString(spirv::OpString, nameId, "void");
                encodingValue = 0; // Unspecified
            }
            uint32_t sizeId = getOrCreateConstant(bitSize, uintTypeId);
            uint32_t encodingId = getOrCreateConstant(encodingValue, uintTypeId);
            
            debugTypeId = allocateId();
            emitOp(spirv::OpExtInst, { voidTypeId, debugTypeId, debugSetId, 2, nameId, sizeId, encodingId, flagsZeroId }); // 2 = DebugTypeBasic
        }
    }
    
    if (debugTypeId == 0) {
        uint32_t nameId = allocateId();
        emitOpString(spirv::OpString, nameId, "structure");
        uint32_t tagId = getOrCreateConstant(1, uintTypeId); // 1 = Structure
        uint32_t lineId = getOrCreateConstant(1, uintTypeId);
        uint32_t colId = getOrCreateConstant(1, uintTypeId);
        uint32_t sizeId = getOrCreateConstant(0, uintTypeId);
        
        debugTypeId = allocateId();
        emitOp(spirv::OpExtInst, {
            voidTypeId, debugTypeId, debugSetId, 10, // 10 = DebugTypeComposite
            nameId, tagId, debugSourceId, lineId, colId, compUnitId, nameId, sizeId, flagsZeroId
        });
    }
    
    debugTypeCache[typeId] = debugTypeId;
    return debugTypeId;
}

uint32_t Emitter::getOrCreateSampledImageType(uint32_t imageTypeId) {
    if (sampledImageTypeCache.count(imageTypeId)) {
        return sampledImageTypeCache[imageTypeId];
    }
    uint32_t id = allocateId();
    sampledImageTypeCache[imageTypeId] = id;
    emitOp(spirv::OpTypeSampledImage, {id, imageTypeId});
    return id;
}

uint32_t Emitter::getOrCreateConstant(int value, uint32_t typeId) {
    std::string key = std::to_string(value) + "_" + std::to_string(typeId);
    if (constantIds.count(key)) return constantIds[key];
    uint32_t id = allocateId();
    constantIds[key] = id;
    emitOp(spirv::OpConstant, {typeId, id, (uint32_t)value});
    return id;
}

uint32_t Emitter::getOrCreateConstant(const LiteralNode& literal, uint32_t typeId) {
    if (typeId == 0) {
        if (literal.token.lexeme.find('.') != std::string::npos) typeId = getOrCreateBaseType(BaseType::FLOAT);
        else typeId = getOrCreateBaseType(BaseType::INT);
    } else if (typeToDataType.count(typeId) && typeToDataType.at(typeId).vectorSize > 0) {
        typeId = getOrCreateBaseType(typeToDataType.at(typeId).baseType);
    }
    
    std::string key = literal.token.lexeme + "_" + std::to_string(typeId);
    if (constantIds.count(key)) return constantIds[key];
    
    uint32_t id = allocateId();
    constantIds[key] = id;
    
    if (literal.token.type == TokenType::NUMBER) {
        DataType dt = {BaseType::INT, 0, 0, 0};
        if (typeToDataType.count(typeId)) dt = typeToDataType.at(typeId);

        if (dt.baseType == BaseType::FLOAT) {
            float val = std::stof(literal.token.lexeme);
            uint32_t uval; std::memcpy(&uval, &val, 4);
            emitOp(spirv::OpConstant, {typeId, id, uval});
        } else if (dt.baseType == BaseType::UINT) {
            uint32_t val = (uint32_t)std::stoul(literal.token.lexeme);
            emitOp(spirv::OpConstant, {typeId, id, val});
        } else {
            int32_t val = (int32_t)std::stol(literal.token.lexeme);
            emitOp(spirv::OpConstant, {typeId, id, (uint32_t)val});
        }
    }
    return id;
}

void Emitter::calculateStd430Layout(const DataType& type, uint32_t& size, uint32_t& align) {
    if (type.baseType == BaseType::POINTER) {
        size = 8;
        align = 8;
        return;
    }
    uint32_t baseSize = 4; // float, int, uint are all 4 bytes
    
    if (type.matrixRows > 0) {
        // Matrix
        uint32_t colAlign = (type.matrixRows == 2) ? 8 : 16;
        align = colAlign;
        size = colAlign * type.matrixCols;
    } else if (type.vectorSize > 0) {
        // Vector
        if (type.vectorSize == 2) {
            align = 8;
            size = 8;
        } else {
            align = 16;
            size = type.vectorSize * 4;
        }
    } else {
        // Scalar
        align = baseSize;
        size = baseSize;
    }
}

void Emitter::calculateStd140Layout(const DataType& type, uint32_t& size, uint32_t& align) {
    if (type.baseType == BaseType::POINTER) {
        size = 8;
        align = 8;
        return;
    }
    uint32_t baseSize = 4;
    
    if (type.matrixRows > 0) {
        // Matrix in std140: columns are always 16-byte aligned
        align = 16;
        size = 16 * type.matrixCols;
    } else if (type.vectorSize > 0) {
        if (type.vectorSize == 2) {
            align = 8;
            size = 8;
        } else {
            // vec3 and vec4 are both aligned to 16
            align = 16;
            size = (type.vectorSize == 3) ? 12 : 16;
        }
    } else {
        align = baseSize;
        size = baseSize;
    }
}

void Emitter::calculateScalarLayout(const DataType& type, uint32_t& size, uint32_t& align) {
    if (type.baseType == BaseType::POINTER) {
        size = 8;
        align = 8;
        return;
    }
    // SCALAR layout (VK_EXT_scalar_block_layout): all 32-bit types align to 4 bytes.
    align = 4;
    if (type.matrixRows > 0) {
        size = type.matrixRows * type.matrixCols * 4;
    } else if (type.vectorSize > 0) {
        size = type.vectorSize * 4;
    } else {
        size = 4;
    }
}

} // namespace cobolv
