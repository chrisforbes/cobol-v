// Headless Vulkan runner for Wyllie's Parallel List Ranking (Pointer Jumping)
// in COBOL-V using IS TYPEDEF / TYPE and VK_KHR_buffer_device_address.
//
// Zero descriptor sets: two ping-pong BDA buffers hold a shuffled 4,096-node
// singly-linked list. Each node points to its successor in the current buffer
// and to its twin in the other buffer. In ceil(log2(N)) = 12 dispatches, the
// shader computes every node's exact distance to the tail.

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kLocalSize = 64;
constexpr uint32_t kNodeCount = 4096;
constexpr uint32_t kPasses = 12; // ceil(log2(4096))

struct ListNode {
    int32_t rank;
    int32_t hasNext;
    uint64_t nextPtr;
    uint64_t twinPtr;
};
static_assert(sizeof(ListNode) == 24, "ListNode std430 layout");

struct PushConstants {
    uint64_t srcBase;
    uint32_t nodeCount;
    uint32_t pad;
};
static_assert(sizeof(PushConstants) == 16, "PushConstants std430 layout");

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

uint32_t findMemoryType(VkPhysicalDevice phys, uint32_t typeBits, VkMemoryPropertyFlags props) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    throw std::runtime_error("No matching Vulkan memory type found");
}

struct BdaBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    void* mapped = nullptr;

    void create(VkDevice dev, VkPhysicalDevice phys, VkDeviceSize byteSize) {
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

} // namespace

int main(int argc, char** argv) {
    try {
        std::string spvPath = (argc > 1) ? argv[1] : "bda_list_rank/list_rank.spv";
        auto spvWords = readSpv(spvPath);

        VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        appInfo.pApplicationName = "COBOL-V BDA List Ranking Demo";
        appInfo.apiVersion = VK_API_VERSION_1_2;

        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &appInfo;
        VkInstance instance = VK_NULL_HANDLE;
        vkCheck(vkCreateInstance(&ici, nullptr, &instance), "vkCreateInstance");

        uint32_t devCount = 0;
        vkEnumeratePhysicalDevices(instance, &devCount, nullptr);
        std::vector<VkPhysicalDevice> physDevs(devCount);
        vkEnumeratePhysicalDevices(instance, &devCount, physDevs.data());

        VkPhysicalDevice phys = VK_NULL_HANDLE;
        uint32_t computeFamily = UINT32_MAX;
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

        VkDevice device = VK_NULL_HANDLE;
        vkCheck(vkCreateDevice(phys, &dci, nullptr, &device), "vkCreateDevice");

        VkQueue queue = VK_NULL_HANDLE;
        vkGetDeviceQueue(device, computeFamily, 0, &queue);

        // Two ping-pong BDA buffers
        BdaBuffer bufA, bufB;
        bufA.create(device, phys, sizeof(ListNode) * kNodeCount);
        bufB.create(device, phys, sizeof(ListNode) * kNodeCount);

        // Random permutation defines the linked list order: order[0] -> order[1] -> ... -> order[N-1] (tail)
        std::vector<uint32_t> order(kNodeCount);
        std::iota(order.begin(), order.end(), 0);
        std::mt19937 rng(0x2002C0Bu);
        std::shuffle(order.begin(), order.end(), rng);

        std::vector<int32_t> expectedRank(kNodeCount, 0);
        std::vector<ListNode> initA(kNodeCount), initB(kNodeCount);
        for (uint32_t slot = 0; slot < kNodeCount; ++slot) {
            initA[slot].twinPtr = bufB.address + static_cast<uint64_t>(slot) * sizeof(ListNode);
            initB[slot].twinPtr = bufA.address + static_cast<uint64_t>(slot) * sizeof(ListNode);
        }
        for (uint32_t pos = 0; pos < kNodeCount; ++pos) {
            uint32_t slot = order[pos];
            expectedRank[slot] = static_cast<int32_t>(kNodeCount - 1 - pos);
            if (pos + 1 < kNodeCount) {
                uint32_t nextSlot = order[pos + 1];
                initA[slot].rank = 1;
                initA[slot].hasNext = 1;
                initA[slot].nextPtr = bufA.address + static_cast<uint64_t>(nextSlot) * sizeof(ListNode);
            } else {
                initA[slot].rank = 0;
                initA[slot].hasNext = 0;
                initA[slot].nextPtr = 0;
            }
        }
        std::memcpy(bufA.mapped, initA.data(), sizeof(ListNode) * kNodeCount);
        std::memcpy(bufB.mapped, initB.data(), sizeof(ListNode) * kNodeCount);

        // Pipeline with ZERO descriptor sets
        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smci.codeSize = spvWords.size() * sizeof(uint32_t);
        smci.pCode = spvWords.data();
        VkShaderModule shaderModule = VK_NULL_HANDLE;
        vkCheck(vkCreateShaderModule(device, &smci, nullptr, &shaderModule), "vkCreateShaderModule");

        VkPushConstantRange pcRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges = &pcRange;
        VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
        vkCheck(vkCreatePipelineLayout(device, &plci, nullptr, &pipeLayout), "vkCreatePipelineLayout");

        VkComputePipelineCreateInfo cpci{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        cpci.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cpci.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cpci.stage.module = shaderModule;
        cpci.stage.pName = "MAIN";
        cpci.layout = pipeLayout;
        VkPipeline pipeline = VK_NULL_HANDLE;
        vkCheck(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpci, nullptr, &pipeline), "vkCreateComputePipelines");

        VkCommandPoolCreateInfo poolCI{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolCI.queueFamilyIndex = computeFamily;
        VkCommandPool cmdPool = VK_NULL_HANDLE;
        vkCheck(vkCreateCommandPool(device, &poolCI, nullptr, &cmdPool), "vkCreateCommandPool");

        VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        cbai.commandPool = cmdPool;
        cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        vkCheck(vkAllocateCommandBuffers(device, &cbai, &cmd), "vkAllocateCommandBuffers");

        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkCheck(vkBeginCommandBuffer(cmd, &bi), "vkBeginCommandBuffer");

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        uint32_t groups = (kNodeCount + kLocalSize - 1) / kLocalSize;

        // Ping-pong pointer jumping for kPasses = ceil(log2(N)) dispatches
        for (uint32_t pass = 0; pass < kPasses; ++pass) {
            PushConstants pc{(pass % 2 == 0) ? bufA.address : bufB.address, kNodeCount, 0};
            vkCmdPushConstants(cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
            vkCmdDispatch(cmd, groups, 1, 1);

            VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
            vkCmdPipelineBarrier(
                cmd,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 1, &barrier, 0, nullptr, 0, nullptr);
        }

        vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        vkCheck(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit");
        vkCheck(vkQueueWaitIdle(queue), "vkQueueWaitIdle");

        // Even number of passes -> final result lands back in bufA
        const auto* finalNodes = reinterpret_cast<const ListNode*>((kPasses % 2 == 0) ? bufA.mapped : bufB.mapped);
        uint32_t mismatches = 0;
        for (uint32_t slot = 0; slot < kNodeCount; ++slot) {
            if (finalNodes[slot].rank != expectedRank[slot] || finalNodes[slot].hasNext != 0) {
                if (mismatches < 5) {
                    std::cerr << "Mismatch at slot " << slot << ": expected (rank=" << expectedRank[slot]
                              << ", hasNext=0), got (rank=" << finalNodes[slot].rank
                              << ", hasNext=" << finalNodes[slot].hasNext << ")\n";
                }
                mismatches++;
            }
        }

        uint32_t headSlot = order[0];
        uint32_t tailSlot = order[kNodeCount - 1];
        std::cout << "Wyllie's parallel list ranking over " << kNodeCount
                  << " shuffled nodes in " << kPasses << " ping-pong dispatches (0 descriptor sets)\n";
        std::cout << "  Head slot " << headSlot << " rank : " << finalNodes[headSlot].rank
                  << " (expected " << (kNodeCount - 1) << ")\n";
        std::cout << "  Tail slot " << tailSlot << " rank : " << finalNodes[tailSlot].rank
                  << " (expected 0)\n";
        std::cout << "  Verification      : " << (mismatches == 0 ? "PASS" : "FAIL")
                  << " (mismatches=" << mismatches << ")\n";

        vkDestroyCommandPool(device, cmdPool, nullptr);
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyPipelineLayout(device, pipeLayout, nullptr);
        vkDestroyShaderModule(device, shaderModule, nullptr);
        bufB.destroy(device);
        bufA.destroy(device);
        vkDestroyDevice(device, nullptr);
        vkDestroyInstance(instance, nullptr);

        return (mismatches == 0) ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
