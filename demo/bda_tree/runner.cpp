// Headless Vulkan runner for the COBOL-V Buffer Device Address (BDA) tree demo.
//
// Zero descriptor sets are bound: the compute shader receives 64-bit GPU device
// addresses for the tree root, query array, and result array purely via push
// constants. Each node in the shuffled binary search tree holds real 64-bit
// VkDeviceAddress pointers to its left and right children, and every GPU thread
// atomically increments visitCount on each node it traverses.

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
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
constexpr uint32_t kTreeNodes = 1023;   // Complete binary tree of depth 10
constexpr uint32_t kQueryCount = 16384;

struct TreeNode {
    int32_t key;
    int32_t value;
    uint64_t leftChild;
    uint64_t rightChild;
    int32_t hasLeft;
    int32_t hasRight;
    int32_t visitCount;
    int32_t pad;
};
static_assert(sizeof(TreeNode) == 40, "TreeNode std430 layout");

struct ResultRec {
    int32_t foundValue;
    int32_t foundFlag;
    int32_t walkDepth;
    int32_t pad;
};
static_assert(sizeof(ResultRec) == 16, "ResultRec std430 layout");

struct PushConstants {
    uint64_t rootPtr;
    uint64_t queriesPtr;
    uint64_t resultsPtr;
    uint32_t queryCount;
    uint32_t pad;
};
static_assert(sizeof(PushConstants) == 32, "PushConstants std430 layout");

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
        mapped = nullptr;
        buffer = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
        address = 0;
    }
};

// Build a balanced BST over sorted keys [lo, hi], placing each node at a
// shuffled physical slot so pointer chasing jumps around GPU memory.
int buildSubtree(
    std::vector<TreeNode>& nodes,
    const std::vector<int>& slotOrder,
    int& nextSlot,
    VkDeviceAddress baseAddr,
    int lo, int hi) {
    if (lo > hi) return -1;
    int mid = lo + (hi - lo) / 2;
    int slot = slotOrder[nextSlot++];
    int leftSlot = buildSubtree(nodes, slotOrder, nextSlot, baseAddr, lo, mid - 1);
    int rightSlot = buildSubtree(nodes, slotOrder, nextSlot, baseAddr, mid + 1, hi);

    TreeNode& n = nodes[slot];
    n.key = mid * 2;               // Even keys so odd queries are guaranteed misses
    n.value = mid * 1000 + 7;
    n.hasLeft = (leftSlot >= 0) ? 1 : 0;
    n.hasRight = (rightSlot >= 0) ? 1 : 0;
    n.leftChild = (leftSlot >= 0) ? (baseAddr + static_cast<uint64_t>(leftSlot) * sizeof(TreeNode)) : 0;
    n.rightChild = (rightSlot >= 0) ? (baseAddr + static_cast<uint64_t>(rightSlot) * sizeof(TreeNode)) : 0;
    n.visitCount = 0;
    n.pad = 0;
    return slot;
}

} // namespace

int main(int argc, char** argv) {
    try {
        std::string spvPath = (argc > 1) ? argv[1] : "bda_tree/tree_search.spv";
        auto spvWords = readSpv(spvPath);

        // 1. Vulkan 1.2 instance & physical device with Buffer Device Address + shaderInt64
        VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        appInfo.pApplicationName = "COBOL-V BDA Tree Demo";
        appInfo.apiVersion = VK_API_VERSION_1_2;

        VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        ici.pApplicationInfo = &appInfo;
        VkInstance instance = VK_NULL_HANDLE;
        vkCheck(vkCreateInstance(&ici, nullptr, &instance), "vkCreateInstance");

        uint32_t devCount = 0;
        vkEnumeratePhysicalDevices(instance, &devCount, nullptr);
        if (devCount == 0) throw std::runtime_error("No Vulkan physical devices found");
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

        // 2. Allocate BDA buffers (tree nodes, queries, results)
        BdaBuffer treeBuf, queryBuf, resultBuf;
        treeBuf.create(device, phys, sizeof(TreeNode) * kTreeNodes);
        queryBuf.create(device, phys, sizeof(int32_t) * kQueryCount);
        resultBuf.create(device, phys, sizeof(ResultRec) * kQueryCount);

        // Build shuffled BST with real 64-bit GPU addresses
        std::vector<int> slotOrder(kTreeNodes);
        std::iota(slotOrder.begin(), slotOrder.end(), 0);
        std::mt19937 rng(0xC0B01u);
        std::shuffle(slotOrder.begin(), slotOrder.end(), rng);

        std::vector<TreeNode> cpuNodes(kTreeNodes);
        int nextSlot = 0;
        int rootSlot = buildSubtree(cpuNodes, slotOrder, nextSlot, treeBuf.address, 0, kTreeNodes - 1);
        VkDeviceAddress rootAddr = treeBuf.address + static_cast<uint64_t>(rootSlot) * sizeof(TreeNode);
        std::memcpy(treeBuf.mapped, cpuNodes.data(), sizeof(TreeNode) * kTreeNodes);

        // Generate queries (mix of hits and misses, skewed slightly so visit counts vary)
        std::vector<int32_t> queries(kQueryCount);
        std::uniform_int_distribution<int32_t> keyDist(0, static_cast<int32_t>(kTreeNodes * 2 + 10));
        for (uint32_t i = 0; i < kQueryCount; ++i) {
            queries[i] = keyDist(rng);
        }
        std::memcpy(queryBuf.mapped, queries.data(), sizeof(int32_t) * kQueryCount);
        std::memset(resultBuf.mapped, 0, sizeof(ResultRec) * kQueryCount);

        // 3. Create compute pipeline with ZERO descriptor sets (push constants only!)
        VkShaderModuleCreateInfo smci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smci.codeSize = spvWords.size() * sizeof(uint32_t);
        smci.pCode = spvWords.data();
        VkShaderModule shaderModule = VK_NULL_HANDLE;
        vkCheck(vkCreateShaderModule(device, &smci, nullptr, &shaderModule), "vkCreateShaderModule");

        VkPushConstantRange pcRange{};
        pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
        pcRange.offset = 0;
        pcRange.size = sizeof(PushConstants);

        VkPipelineLayoutCreateInfo plci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        plci.setLayoutCount = 0;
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

        // 4. Record & dispatch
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
        PushConstants pc{rootAddr, queryBuf.address, resultBuf.address, kQueryCount, 0};
        vkCmdPushConstants(cmd, pipeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
        vkCmdDispatch(cmd, (kQueryCount + kLocalSize - 1) / kLocalSize, 1, 1);

        vkCheck(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");

        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        vkCheck(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit");
        vkCheck(vkQueueWaitIdle(queue), "vkQueueWaitIdle");

        // 5. Verify GPU results and atomic visit counts against CPU reference
        const auto* gpuResults = reinterpret_cast<const ResultRec*>(resultBuf.mapped);
        const auto* gpuNodes = reinterpret_cast<const TreeNode*>(treeBuf.mapped);

        std::vector<int32_t> expectedVisits(kTreeNodes, 0);
        uint32_t hits = 0, misses = 0, resultMismatches = 0;
        uint64_t totalSteps = 0;

        for (uint32_t i = 0; i < kQueryCount; ++i) {
            int32_t target = queries[i];
            int slot = rootSlot;
            int32_t depth = 0, found = 0, val = -1;
            while (true) {
                expectedVisits[slot]++;
                depth++;
                const TreeNode& n = cpuNodes[slot];
                if (target == n.key) {
                    val = n.value;
                    found = 1;
                    break;
                } else if (target < n.key) {
                    if (!n.hasLeft) break;
                    slot = static_cast<int>((n.leftChild - treeBuf.address) / sizeof(TreeNode));
                } else {
                    if (!n.hasRight) break;
                    slot = static_cast<int>((n.rightChild - treeBuf.address) / sizeof(TreeNode));
                }
            }
            if (found) hits++; else misses++;
            totalSteps += depth;

            if (gpuResults[i].foundValue != val ||
                gpuResults[i].foundFlag != found ||
                gpuResults[i].walkDepth != depth) {
                if (resultMismatches < 5) {
                    std::cerr << "Mismatch on query " << i << " (key=" << target << "): "
                              << "expected (val=" << val << ", found=" << found << ", depth=" << depth << "), "
                              << "got (val=" << gpuResults[i].foundValue
                              << ", found=" << gpuResults[i].foundFlag
                              << ", depth=" << gpuResults[i].walkDepth << ")\n";
                }
                resultMismatches++;
            }
        }

        uint32_t visitMismatches = 0;
        for (uint32_t i = 0; i < kTreeNodes; ++i) {
            if (gpuNodes[i].visitCount != expectedVisits[i]) {
                if (visitMismatches < 5) {
                    std::cerr << "Visit count mismatch on node slot " << i << " (key=" << cpuNodes[i].key
                              << "): expected " << expectedVisits[i] << ", got " << gpuNodes[i].visitCount << "\n";
                }
                visitMismatches++;
            }
        }

        std::cout << "Dispatched " << kQueryCount << " BDA pointer-chasing queries over "
                  << kTreeNodes << " shuffled BST nodes (0 descriptor sets)\n";
        std::cout << "  Root device address : 0x" << std::hex << rootAddr << std::dec << "\n";
        std::cout << "  Hits / Misses       : " << hits << " / " << misses << "\n";
        std::cout << "  Total pointer hops  : " << totalSteps
                  << " (avg " << (static_cast<double>(totalSteps) / kQueryCount) << " hops/query)\n";
        std::cout << "  Root atomic visits  : " << gpuNodes[rootSlot].visitCount << " (expected " << kQueryCount << ")\n";
        std::cout << "  Verification        : "
                  << (resultMismatches == 0 && visitMismatches == 0 ? "PASS" : "FAIL")
                  << " (result mismatches=" << resultMismatches
                  << ", atomic visit mismatches=" << visitMismatches << ")\n";

        // Cleanup
        vkDestroyCommandPool(device, cmdPool, nullptr);
        vkDestroyPipeline(device, pipeline, nullptr);
        vkDestroyPipelineLayout(device, pipeLayout, nullptr);
        vkDestroyShaderModule(device, shaderModule, nullptr);
        resultBuf.destroy(device);
        queryBuf.destroy(device);
        treeBuf.destroy(device);
        vkDestroyDevice(device, nullptr);
        vkDestroyInstance(instance, nullptr);

        return (resultMismatches == 0 && visitMismatches == 0) ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return 1;
    }
}
