// Headless Vulkan runner for the self-hosted COBOL-V compiler (demo/selfhost).
//
// Zero descriptor sets: all compiler buffers (source, output SPIR-V, scratch
// streams, tokens, symbols, status) are passed via 64-bit VkDeviceAddress
// push constants.
//
// Usage:
//   selfhost_runner <compiler.spv> <input.cob> [output.spv]
//   selfhost_runner --bootstrap <stage1.spv> <cobolv_self.cob> [out_dir]
//
// In --bootstrap mode:
//   Stage 1 (GPU): stage1.spv compiles cobolv_self.cob -> stage2.spv
//   Stage 2 (GPU): stage2.spv compiles cobolv_self.cob -> stage3.spv
//   Verifies stage2.spv == stage3.spv byte-for-byte (fixed point!).

#include <vulkan/vulkan.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kOutCapWords     = 262144; // 1 MB output SPIR-V
constexpr uint32_t kScratchWords    = 262144; // 1 MB (4 x 64K-word streams)
constexpr uint32_t kTokBufWords     = 262144; // 1 MB (64K tokens x 4 words)
constexpr uint32_t kSymBufWords     = 65536;  // 256 KB symbol/const/type tables

struct StatusRec {
    uint32_t outWords;
    uint32_t status;
    uint32_t errLine;
    uint32_t errTok;
    uint32_t tokCount;
    uint32_t symCount;
    uint32_t boundId;
    uint32_t pad;
};
static_assert(sizeof(StatusRec) == 32, "StatusRec std430 layout");

struct PushConstants {
    uint64_t srcPtr;
    uint64_t outPtr;
    uint64_t scratchPtr;
    uint64_t tokPtr;
    uint64_t symPtr;
    uint64_t statusPtr;
    uint32_t srcLen;
    uint32_t outCap;
};
static_assert(sizeof(PushConstants) == 56, "PushConstants std430 layout");

void vkCheck(VkResult r, const char* what) {
    if (r != VK_SUCCESS) {
        throw std::runtime_error(std::string(what) + " failed (VkResult=" + std::to_string(r) + ")");
    }
}

std::vector<uint32_t> readSpv(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("Cannot open SPIR-V file: " + path);
    auto size = f.tellg();
    if (size <= 0 || size % 4 != 0) throw std::runtime_error("Invalid SPIR-V size: " + path);
    std::vector<uint32_t> words(static_cast<size_t>(size) / 4);
    f.seekg(0);
    f.read(reinterpret_cast<char*>(words.data()), size);
    return words;
}

void writeSpv(const std::string& path, const std::vector<uint32_t>& words) {
    std::ofstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Cannot write SPIR-V file: " + path);
    f.write(reinterpret_cast<const char*>(words.data()), static_cast<std::streamsize>(words.size() * 4));
}

std::vector<uint32_t> readSourceAsU32(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Cannot open COBOL-V source file: " + path);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    std::vector<uint32_t> chars;
    chars.reserve(text.size() + 1);
    for (unsigned char c : text) chars.push_back(static_cast<uint32_t>(c));
    return chars;
}

uint32_t findMemoryType(VkPhysicalDevice phys, uint32_t typeBits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) return i;
    }
    throw std::runtime_error("No matching Vulkan memory type found");
}

struct BdaBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    void* mapped = nullptr;
    VkDeviceSize size = 0;

    void create(VkDevice dev, VkPhysicalDevice phys, VkDeviceSize byteSize) {
        size = byteSize;
        VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bci.size = byteSize;
        bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        vkCheck(vkCreateBuffer(dev, &bci, nullptr, &buffer), "vkCreateBuffer");

        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(dev, buffer, &req);

        VkMemoryAllocateFlagsInfo flagsInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        flagsInfo.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;

        VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        mai.pNext = &flagsInfo;
        mai.allocationSize = req.size;
        mai.memoryTypeIndex = findMemoryType(
            phys, req.memoryTypeBits,
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        vkCheck(vkAllocateMemory(dev, &mai, nullptr, &memory), "vkAllocateMemory");
        vkCheck(vkBindBufferMemory(dev, buffer, memory, 0), "vkBindBufferMemory");
        vkCheck(vkMapMemory(dev, memory, 0, byteSize, 0, &mapped), "vkMapMemory");

        VkBufferDeviceAddressInfo bdai{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        bdai.buffer = buffer;
        address = vkGetBufferDeviceAddress(dev, &bdai);
    }

    void destroy(VkDevice dev) {
        if (mapped) vkUnmapMemory(dev, memory);
        if (buffer) vkDestroyBuffer(dev, buffer, nullptr);
        if (memory) vkFreeMemory(dev, memory, nullptr);
    }
};

struct VulkanCtx {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool cmdPool = VK_NULL_HANDLE;
    VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
    uint32_t computeFamily = UINT32_MAX;

    void init() {
        VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        appInfo.pApplicationName = "COBOL-V Self-Hosted Compiler";
        appInfo.apiVersion = VK_API_VERSION_1_2;

        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &appInfo;
        vkCheck(vkCreateInstance(&ici, nullptr, &instance), "vkCreateInstance");

        uint32_t devCount = 0;
        vkEnumeratePhysicalDevices(instance, &devCount, nullptr);
        std::vector<VkPhysicalDevice> physDevs(devCount);
        vkEnumeratePhysicalDevices(instance, &devCount, physDevs.data());

        for (VkPhysicalDevice candidate : physDevs) {
            VkPhysicalDeviceBufferDeviceAddressFeatures bdaFeat{
                VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
            VkPhysicalDeviceFeatures2 feats2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
            feats2.pNext = &bdaFeat;
            vkGetPhysicalDeviceFeatures2(candidate, &feats2);
            if (!bdaFeat.bufferDeviceAddress || !feats2.features.shaderInt64) continue;

            uint32_t qCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qCount, nullptr);
            std::vector<VkQueueFamilyProperties> qProps(qCount);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &qCount, qProps.data());
            for (uint32_t q = 0; q < qCount; ++q) {
                if (qProps[q].queueFlags & VK_QUEUE_COMPUTE_BIT) {
                    phys = candidate;
                    computeFamily = q;
                    break;
                }
            }
            if (phys != VK_NULL_HANDLE) break;
        }
        if (phys == VK_NULL_HANDLE) {
            throw std::runtime_error("No Vulkan 1.2 device supporting bufferDeviceAddress + shaderInt64 found");
        }

        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(phys, &props);
        std::cout << "GPU: " << props.deviceName << "\n";

        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qci.queueFamilyIndex = computeFamily;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;

        VkPhysicalDeviceBufferDeviceAddressFeatures bdaEnable{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
        bdaEnable.bufferDeviceAddress = VK_TRUE;
        VkPhysicalDeviceFeatures coreFeatures{};
        coreFeatures.shaderInt64 = VK_TRUE;

        VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        dci.pNext = &bdaEnable;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        dci.pEnabledFeatures = &coreFeatures;
        vkCheck(vkCreateDevice(phys, &dci, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, computeFamily, 0, &queue);

        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcRange;
        vkCheck(vkCreatePipelineLayout(device, &plci, nullptr, &pipeLayout), "vkCreatePipelineLayout");

        VkCommandPoolCreateInfo poolCI{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolCI.queueFamilyIndex = computeFamily;
        poolCI.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        vkCheck(vkCreateCommandPool(device, &poolCI, nullptr, &cmdPool), "vkCreateCommandPool");
    }

    std::vector<uint32_t> compileOnGpu(
        const std::vector<uint32_t>& compilerSpv,
        const std::vector<uint32_t>& srcChars,
        StatusRec& outStatus) {
        BdaBuffer srcBuf, outBuf, scratchBuf, tokBuf, symBuf, statusBuf;
        srcBuf.create(device, phys, std::max<size_t>(srcChars.size(), 1) * sizeof(uint32_t));
        outBuf.create(device, phys, kOutCapWords * sizeof(uint32_t));
        scratchBuf.create(device, phys, kScratchWords * sizeof(uint32_t));
        tokBuf.create(device, phys, kTokBufWords * sizeof(uint32_t));
        symBuf.create(device, phys, kSymBufWords * sizeof(uint32_t));
        statusBuf.create(device, phys, sizeof(StatusRec));

        if (!srcChars.empty()) {
            std::memcpy(srcBuf.mapped, srcChars.data(), srcChars.size() * sizeof(uint32_t));
        }
        std::memset(outBuf.mapped, 0, outBuf.size);
        std::memset(scratchBuf.mapped, 0, scratchBuf.size);
        std::memset(tokBuf.mapped, 0, tokBuf.size);
        std::memset(symBuf.mapped, 0, symBuf.size);
        std::memset(statusBuf.mapped, 0, statusBuf.size);

        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smci.codeSize = compilerSpv.size() * sizeof(uint32_t);
        smci.pCode = compilerSpv.data();
        VkShaderModule mod = VK_NULL_HANDLE;
        vkCheck(vkCreateShaderModule(device, &smci, nullptr, &mod), "vkCreateShaderModule");

        VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = mod;
        cpci.stage.pName = "MAIN";
        cpci.layout = pipeLayout;
        VkPipeline pipe = VK_NULL_HANDLE;
        vkCheck(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipe), "vkCreateComputePipelines");

        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = cmdPool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vkCheck(vkAllocateCommandBuffers(device, &cbai, &cmd), "vkAllocateCommandBuffers");

        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkCheck(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        PushConstants pc{
            srcBuf.address, outBuf.address, scratchBuf.address,
            tokBuf.address, symBuf.address, statusBuf.address,
            static_cast<uint32_t>(srcChars.size()), kOutCapWords
        };
        vkCmdPushConstants(cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, 1, 1, 1);
        vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        vkCheck(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit");
        vkCheck(vkQueueWaitIdle(queue), "vkQueueWaitIdle");

        std::memcpy(&outStatus, statusBuf.mapped, sizeof(StatusRec));
        std::vector<uint32_t> result;
        if (outStatus.status == 0 && outStatus.outWords > 0 && outStatus.outWords <= kOutCapWords) {
            result.resize(outStatus.outWords);
            std::memcpy(result.data(), outBuf.mapped, outStatus.outWords * sizeof(uint32_t));
        }

        vkFreeCommandBuffers(device, cmdPool, 1, &cmd);
        vkDestroyPipeline(device, pipe, nullptr);
        vkDestroyShaderModule(device, mod, nullptr);
        statusBuf.destroy(device);
        symBuf.destroy(device);
        tokBuf.destroy(device);
        scratchBuf.destroy(device);
        outBuf.destroy(device);
        srcBuf.destroy(device);
        return result;
    }

    void destroy() {
        if (cmdPool) vkDestroyCommandPool(device, cmdPool, nullptr);
        if (pipeLayout) vkDestroyPipelineLayout(device, pipeLayout, nullptr);
        if (device) vkDestroyDevice(device, nullptr);
        if (instance) vkDestroyInstance(instance, nullptr);
    }
};

} // namespace

int main(int argc, char** argv) {
    try {
        if (argc < 3) {
            std::cerr << "Usage:\n"
                      << "  " << argv[0] << " <compiler.spv> <input.cob> [output.spv]\n"
                      << "  " << argv[0] << " --bootstrap <stage1.spv> <cobolv_self.cob> [out_dir]\n";
            return 1;
        }

        VulkanCtx ctx;
        ctx.init();

        if (std::string(argv[1]) == "--bootstrap") {
            if (argc < 4) throw std::runtime_error("--bootstrap requires <stage1.spv> <cobolv_self.cob>");
            std::string stage1Path = argv[2];
            std::string selfSrcPath = argv[3];
            std::string outDir = (argc > 4) ? argv[4] : "build/selfhost";

            auto stage1Spv = readSpv(stage1Path);
            auto selfSrc = readSourceAsU32(selfSrcPath);

            StatusRec st2{};
            auto stage2Spv = ctx.compileOnGpu(stage1Spv, selfSrc, st2);
            std::cout << "Stage 1 (host-compiled) -> Stage 2 (GPU-compiled): "
                      << "status=" << st2.status << ", tokens=" << st2.tokCount
                      << ", symbols=" << st2.symCount << ", words=" << st2.outWords
                      << ", bound=" << st2.boundId << "\n";
            if (st2.status != 0) {
                std::cerr << "Stage 1 compilation failed: status=" << st2.status
                          << " at line " << st2.errLine << " (tok=" << st2.errTok << ")\n";
                ctx.destroy();
                return 1;
            }
            writeSpv(outDir + "/stage2.spv", stage2Spv);

            StatusRec st3{};
            auto stage3Spv = ctx.compileOnGpu(stage2Spv, selfSrc, st3);
            std::cout << "Stage 2 (GPU-compiled)  -> Stage 3 (GPU-compiled): "
                      << "status=" << st3.status << ", tokens=" << st3.tokCount
                      << ", symbols=" << st3.symCount << ", words=" << st3.outWords
                      << ", bound=" << st3.boundId << "\n";
            if (st3.status != 0) {
                std::cerr << "Stage 2 compilation failed: status=" << st3.status
                          << " at line " << st3.errLine << " (tok=" << st3.errTok << ")\n";
                ctx.destroy();
                return 1;
            }
            writeSpv(outDir + "/stage3.spv", stage3Spv);

            bool fixedPoint = (stage2Spv == stage3Spv);
            std::cout << "Fixed-point check (stage2.spv == stage3.spv): "
                      << (fixedPoint ? "PASS (bit-for-bit identical!)" : "FAIL") << "\n";
            ctx.destroy();
            return fixedPoint ? 0 : 1;
        } else {
            auto compilerSpv = readSpv(argv[1]);
            auto srcChars = readSourceAsU32(argv[2]);
            std::string outPath = (argc > 3) ? argv[3] : "gpu_out.spv";

            StatusRec st{};
            auto outSpv = ctx.compileOnGpu(compilerSpv, srcChars, st);
            std::cout << "GPU compile: status=" << st.status << ", tokens=" << st.tokCount
                      << ", symbols=" << st.symCount << ", words=" << st.outWords
                      << ", bound=" << st.boundId << "\n";
            if (st.status != 0) {
                std::cerr << "GPU compilation failed: status=" << st.status
                          << " at line " << st.errLine << " (tok=" << st.errTok << ")\n";
                ctx.destroy();
                return 1;
            }
            writeSpv(outPath, outSpv);
            ctx.destroy();
            return 0;
        }
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
