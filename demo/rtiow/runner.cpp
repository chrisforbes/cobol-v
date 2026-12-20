// Headless Vulkan runner for the "Ray Tracing in One Weekend" COBOL-V port.
//
// Every chapter's compute shader sees the same interface:
//   set 0, binding 0: top-level acceleration structure of sphere AABBs ("GPU-SCENE-0-0")
//   set 0, binding 1: RGBA32F storage image, the frame              ("GPU-IMAGE-0-1")
//   set 0, binding 2: storage buffer with sphere/material data      ("GPU-BUFFER-0-2")
//   push constants:   PushConstants below
// A shader only declares the parts it uses. Primitive index N of the BLAS is sphere N.
//
// The book's write_color() lives here: the shader writes the linear average color of its
// samples; the runner averages passes, optionally gamma corrects, and writes a PPM.

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr uint32_t kMaxSpheres = 512;
constexpr uint32_t kLocalSize = 8;

// Must match the push constant block declared by the shaders (std430 offsets).
struct PushConstants {
    int32_t width, height, samples, maxDepth;   // 0
    int32_t sphereCount, seed, pad0, pad1;      // 16
    float lookFrom[4];                          // 32
    float lookAt[4];                            // 48
    float vup[4];                               // 64
    float vfov, defocusAngle, focusDist, pad2;  // 80
};
static_assert(sizeof(PushConstants) == 96, "push constant layout");

enum MaterialKind : int32_t { LAMBERTIAN = 0, METAL = 1, DIELECTRIC = 2 };

// Must match the scene storage buffer declared by the shaders (std430).
struct SceneBuffer {
    float geometry[kMaxSpheres][4];  // center.xyz, radius
    float material[kMaxSpheres][4];  // albedo.rgb, fuzz (metal) or refraction index (dielectric)
    int32_t kind[kMaxSpheres];       // MaterialKind
};

struct Sphere {
    float center[3];
    float radius;
    MaterialKind kind;
    float albedo[3];
    float param;
};

struct Scene {
    std::vector<Sphere> spheres;
    float lookFrom[3] = {0, 0, 0};
    float lookAt[3] = {0, 0, -1};
    float vfov = 90.0f;
    float defocusAngle = 0.0f;
    float focusDist = 10.0f;
    int width = 400;
};

Sphere lambertian(float x, float y, float z, float r, float cr, float cg, float cb) {
    return {{x, y, z}, r, LAMBERTIAN, {cr, cg, cb}, 0.0f};
}
Sphere metal(float x, float y, float z, float r, float cr, float cg, float cb, float fuzz) {
    return {{x, y, z}, r, METAL, {cr, cg, cb}, fuzz};
}
Sphere dielectric(float x, float y, float z, float r, float ior) {
    return {{x, y, z}, r, DIELECTRIC, {1, 1, 1}, ior};
}

Scene makeScene(const std::string& name) {
    Scene s;
    if (name == "one-sphere") {  // chapters 5-6
        s.spheres = {lambertian(0, 0, -1, 0.5f, 0.5f, 0.5f, 0.5f)};
    } else if (name == "two-spheres") {  // chapters 6-9
        s.spheres = {lambertian(0, 0, -1, 0.5f, 0.5f, 0.5f, 0.5f),
                     lambertian(0, -100.5f, -1, 100.0f, 0.5f, 0.5f, 0.5f)};
    } else if (name == "materials" || name == "materials-view" || name == "materials-dof") {  // chapters 10-13
        s.spheres = {lambertian(0, -100.5f, -1, 100.0f, 0.8f, 0.8f, 0.0f),
                     lambertian(0, 0, -1.2f, 0.5f, 0.1f, 0.2f, 0.5f),
                     dielectric(-1, 0, -1, 0.5f, 1.5f),
                     dielectric(-1, 0, -1, 0.4f, 1.0f / 1.5f),
                     metal(1, 0, -1, 0.5f, 0.8f, 0.6f, 0.2f, 1.0f)};
        if (name != "materials") {
            s.lookFrom[0] = -2; s.lookFrom[1] = 2; s.lookFrom[2] = 1;
            s.vfov = 20.0f;
        }
        if (name == "materials-dof") {
            s.defocusAngle = 10.0f;
            s.focusDist = 3.4f;
        }
    } else if (name == "final") {  // chapter 14
        std::mt19937 rng(1234);
        std::uniform_real_distribution<float> u(0.0f, 1.0f);
        auto rnd = [&](float lo, float hi) { return lo + (hi - lo) * u(rng); };
        s.spheres.push_back(lambertian(0, -1000, 0, 1000, 0.5f, 0.5f, 0.5f));
        for (int a = -11; a < 11; a++) {
            for (int b = -11; b < 11; b++) {
                float choose = u(rng);
                float cx = a + 0.9f * u(rng), cy = 0.2f, cz = b + 0.9f * u(rng);
                float dx = cx - 4, dy = cy - 0.2f, dz = cz;
                if (std::sqrt(dx * dx + dy * dy + dz * dz) <= 0.9f) continue;
                if (choose < 0.8f) {
                    s.spheres.push_back(lambertian(cx, cy, cz, 0.2f, u(rng) * u(rng), u(rng) * u(rng), u(rng) * u(rng)));
                } else if (choose < 0.95f) {
                    s.spheres.push_back(metal(cx, cy, cz, 0.2f, rnd(0.5f, 1), rnd(0.5f, 1), rnd(0.5f, 1), rnd(0, 0.5f)));
                } else {
                    s.spheres.push_back(dielectric(cx, cy, cz, 0.2f, 1.5f));
                }
            }
        }
        s.spheres.push_back(dielectric(0, 1, 0, 1.0f, 1.5f));
        s.spheres.push_back(lambertian(-4, 1, 0, 1.0f, 0.4f, 0.2f, 0.1f));
        s.spheres.push_back(metal(4, 1, 0, 1.0f, 0.7f, 0.6f, 0.5f, 0.0f));
        s.lookFrom[0] = 13; s.lookFrom[1] = 2; s.lookFrom[2] = 3;
        s.lookAt[0] = 0; s.lookAt[1] = 0; s.lookAt[2] = 0;
        s.vfov = 20.0f;
        s.defocusAngle = 0.6f;
        s.focusDist = 10.0f;
        s.width = 1200;
    } else {
        throw std::runtime_error("unknown scene '" + name + "' (one-sphere, two-spheres, materials, materials-view, materials-dof, final)");
    }
    if (s.spheres.size() > kMaxSpheres) throw std::runtime_error("too many spheres");
    return s;
}

void check(VkResult r, const char* what) {
    if (r != VK_SUCCESS) throw std::runtime_error(std::string(what) + " failed: VkResult " + std::to_string(r));
}

std::vector<char> readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::vector<char> data((size_t)f.tellg());
    f.seekg(0);
    f.read(data.data(), data.size());
    return data;
}

VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                             VkDebugUtilsMessageTypeFlagsEXT,
                                             const VkDebugUtilsMessengerCallbackDataEXT* data, void*) {
    if (severity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) {
        std::cerr << "[validation] " << data->pMessage << "\n";
    }
    return VK_FALSE;
}

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceAddress address = 0;
    void* mapped = nullptr;
};

class Runner {
public:
    Runner(bool validate, int deviceIndex) {
        createInstance(validate);
        pickDevice(deviceIndex);
        createDevice();
    }

    ~Runner() {
        if (device) {
            vkDeviceWaitIdle(device);
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
            if (shaderModule) vkDestroyShaderModule(device, shaderModule, nullptr);
            if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
            if (pipelineLayout) vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
            if (setLayout) vkDestroyDescriptorSetLayout(device, setLayout, nullptr);
            if (imageView) vkDestroyImageView(device, imageView, nullptr);
            if (image) vkDestroyImage(device, image, nullptr);
            if (imageMemory) vkFreeMemory(device, imageMemory, nullptr);
            if (tlas) pfnDestroyAS(device, tlas, nullptr);
            if (blas) pfnDestroyAS(device, blas, nullptr);
            for (auto& b : buffers) {
                vkDestroyBuffer(device, b.buffer, nullptr);
                vkFreeMemory(device, b.memory, nullptr);
            }
            if (commandPool) vkDestroyCommandPool(device, commandPool, nullptr);
            vkDestroyDevice(device, nullptr);
        }
        if (messenger) {
            auto destroy = (PFN_vkDestroyDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkDestroyDebugUtilsMessengerEXT");
            if (destroy) destroy(instance, messenger, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    void render(const std::string& shaderPath, const Scene& scene, int width, int height,
                int samples, int passes, int maxDepth, bool gamma, const std::string& outPath);

private:
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memoryProperties{};
    VkPhysicalDeviceAccelerationStructurePropertiesKHR asProperties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    std::vector<Buffer> buffers;
    VkAccelerationStructureKHR blas = VK_NULL_HANDLE;
    VkAccelerationStructureKHR tlas = VK_NULL_HANDLE;
    // Render resources; the destructor releases them even if render() throws.
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory imageMemory = VK_NULL_HANDLE;
    VkImageView imageView = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkShaderModule shaderModule = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    PFN_vkCreateAccelerationStructureKHR pfnCreateAS = nullptr;
    PFN_vkDestroyAccelerationStructureKHR pfnDestroyAS = nullptr;
    PFN_vkGetAccelerationStructureBuildSizesKHR pfnGetBuildSizes = nullptr;
    PFN_vkCmdBuildAccelerationStructuresKHR pfnCmdBuildAS = nullptr;
    PFN_vkGetAccelerationStructureDeviceAddressKHR pfnGetASAddress = nullptr;

    static const std::vector<const char*>& deviceExtensions() {
        static const std::vector<const char*> exts = {
            VK_KHR_ACCELERATION_STRUCTURE_EXTENSION_NAME,
            VK_KHR_RAY_QUERY_EXTENSION_NAME,
            VK_KHR_DEFERRED_HOST_OPERATIONS_EXTENSION_NAME,
        };
        return exts;
    }

    void createInstance(bool validate) {
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "rtiow-cobol";
        app.apiVersion = VK_API_VERSION_1_2;

        std::vector<const char*> layers;
        std::vector<const char*> extensions;
        if (validate) {
            layers.push_back("VK_LAYER_KHRONOS_validation");
            extensions.push_back(VK_EXT_DEBUG_UTILS_EXTENSION_NAME);
        }
        VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        info.pApplicationInfo = &app;
        info.enabledLayerCount = (uint32_t)layers.size();
        info.ppEnabledLayerNames = layers.data();
        info.enabledExtensionCount = (uint32_t)extensions.size();
        info.ppEnabledExtensionNames = extensions.data();
        check(vkCreateInstance(&info, nullptr, &instance), "vkCreateInstance");

        if (validate) {
            VkDebugUtilsMessengerCreateInfoEXT dbg{VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT};
            dbg.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
            dbg.messageType = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
            dbg.pfnUserCallback = debugCallback;
            auto create = (PFN_vkCreateDebugUtilsMessengerEXT)vkGetInstanceProcAddr(instance, "vkCreateDebugUtilsMessengerEXT");
            if (create) check(create(instance, &dbg, nullptr, &messenger), "vkCreateDebugUtilsMessengerEXT");
        }
    }

    bool supportsRayQuery(VkPhysicalDevice pd) {
        uint32_t count = 0;
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> props(count);
        vkEnumerateDeviceExtensionProperties(pd, nullptr, &count, props.data());
        for (const char* want : deviceExtensions()) {
            bool found = std::any_of(props.begin(), props.end(), [&](const VkExtensionProperties& p) { return std::strcmp(p.extensionName, want) == 0; });
            if (!found) return false;
        }
        VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &rq;
        vkGetPhysicalDeviceFeatures2(pd, &f2);
        return rq.rayQuery == VK_TRUE;
    }

    void pickDevice(int deviceIndex) {
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(instance, &count, devices.data());

        int best = -1;
        for (int i = 0; i < (int)devices.size(); i++) {
            if (!supportsRayQuery(devices[i])) continue;
            if (deviceIndex >= 0) {
                if (i == deviceIndex) best = i;
                continue;
            }
            VkPhysicalDeviceProperties p;
            vkGetPhysicalDeviceProperties(devices[i], &p);
            if (best < 0 || p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) best = i;
        }
        if (best < 0) throw std::runtime_error("no Vulkan device with ray query support");
        physicalDevice = devices[best];

        VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        p2.pNext = &asProperties;
        vkGetPhysicalDeviceProperties2(physicalDevice, &p2);
        vkGetPhysicalDeviceMemoryProperties(physicalDevice, &memoryProperties);
        std::cerr << "device: " << p2.properties.deviceName << "\n";
    }

    void createDevice() {
        uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(physicalDevice, &count, families.data());
        queueFamily = UINT32_MAX;
        for (uint32_t i = 0; i < count; i++) {
            if (families[i].queueFlags & VK_QUEUE_COMPUTE_BIT) { queueFamily = i; break; }
        }
        if (queueFamily == UINT32_MAX) throw std::runtime_error("no compute queue");

        float priority = 1.0f;
        VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        qi.queueFamilyIndex = queueFamily;
        qi.queueCount = 1;
        qi.pQueuePriorities = &priority;

        VkPhysicalDeviceRayQueryFeaturesKHR rq{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_QUERY_FEATURES_KHR};
        rq.rayQuery = VK_TRUE;
        VkPhysicalDeviceAccelerationStructureFeaturesKHR as{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_FEATURES_KHR};
        as.accelerationStructure = VK_TRUE;
        as.pNext = &rq;
        VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
        v12.bufferDeviceAddress = VK_TRUE;
        v12.pNext = &as;
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &v12;

        VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        di.pNext = &f2;
        di.queueCreateInfoCount = 1;
        di.pQueueCreateInfos = &qi;
        di.enabledExtensionCount = (uint32_t)deviceExtensions().size();
        di.ppEnabledExtensionNames = deviceExtensions().data();
        check(vkCreateDevice(physicalDevice, &di, nullptr, &device), "vkCreateDevice");
        vkGetDeviceQueue(device, queueFamily, 0, &queue);

        pfnCreateAS = (PFN_vkCreateAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkCreateAccelerationStructureKHR");
        pfnDestroyAS = (PFN_vkDestroyAccelerationStructureKHR)vkGetDeviceProcAddr(device, "vkDestroyAccelerationStructureKHR");
        pfnGetBuildSizes = (PFN_vkGetAccelerationStructureBuildSizesKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureBuildSizesKHR");
        pfnCmdBuildAS = (PFN_vkCmdBuildAccelerationStructuresKHR)vkGetDeviceProcAddr(device, "vkCmdBuildAccelerationStructuresKHR");
        pfnGetASAddress = (PFN_vkGetAccelerationStructureDeviceAddressKHR)vkGetDeviceProcAddr(device, "vkGetAccelerationStructureDeviceAddressKHR");

        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.queueFamilyIndex = queueFamily;
        pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        check(vkCreateCommandPool(device, &pi, nullptr, &commandPool), "vkCreateCommandPool");
    }

    uint32_t findMemoryType(uint32_t bits, VkMemoryPropertyFlags flags) {
        for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; i++) {
            if ((bits & (1u << i)) && (memoryProperties.memoryTypes[i].propertyFlags & flags) == flags) return i;
        }
        throw std::runtime_error("no suitable memory type");
    }

    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible) {
        Buffer b;
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size = size;
        bi.usage = usage | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        check(vkCreateBuffer(device, &bi, nullptr, &b.buffer), "vkCreateBuffer");

        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(device, b.buffer, &req);
        VkMemoryAllocateFlagsInfo flags{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO};
        flags.flags = VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT;
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.pNext = &flags;
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, hostVisible
            ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
            : VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        check(vkAllocateMemory(device, &ai, nullptr, &b.memory), "vkAllocateMemory");
        check(vkBindBufferMemory(device, b.buffer, b.memory, 0), "vkBindBufferMemory");
        if (hostVisible) check(vkMapMemory(device, b.memory, 0, VK_WHOLE_SIZE, 0, &b.mapped), "vkMapMemory");

        VkBufferDeviceAddressInfo addr{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
        addr.buffer = b.buffer;
        b.address = vkGetBufferDeviceAddress(device, &addr);
        buffers.push_back(b);
        return b;
    }

    template <typename F>
    void submitAndWait(F record) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = commandPool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VkCommandBuffer cmd;
        check(vkAllocateCommandBuffers(device, &ai, &cmd), "vkAllocateCommandBuffers");
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(cmd, &bi);
        record(cmd);
        vkEndCommandBuffer(cmd);
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        si.commandBufferCount = 1;
        si.pCommandBuffers = &cmd;
        check(vkQueueSubmit(queue, 1, &si, VK_NULL_HANDLE), "vkQueueSubmit");
        check(vkQueueWaitIdle(queue), "vkQueueWaitIdle");
        vkFreeCommandBuffers(device, commandPool, 1, &cmd);
    }

    VkAccelerationStructureKHR buildAS(VkAccelerationStructureTypeKHR type,
                                       const VkAccelerationStructureGeometryKHR& geometry,
                                       uint32_t primitiveCount) {
        VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
        build.type = type;
        build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        build.geometryCount = 1;
        build.pGeometries = &geometry;

        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        pfnGetBuildSizes(device, VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build, &primitiveCount, &sizes);

        Buffer storage = createBuffer(sizes.accelerationStructureSize, VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR, false);
        VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        ci.buffer = storage.buffer;
        ci.size = sizes.accelerationStructureSize;
        ci.type = type;
        VkAccelerationStructureKHR as;
        check(pfnCreateAS(device, &ci, nullptr, &as), "vkCreateAccelerationStructureKHR");

        VkDeviceSize align = asProperties.minAccelerationStructureScratchOffsetAlignment;
        Buffer scratch = createBuffer(sizes.buildScratchSize + align, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, false);
        build.dstAccelerationStructure = as;
        build.scratchData.deviceAddress = (scratch.address + align - 1) & ~(align - 1);

        VkAccelerationStructureBuildRangeInfoKHR range{};
        range.primitiveCount = primitiveCount;
        const VkAccelerationStructureBuildRangeInfoKHR* ranges = &range;
        submitAndWait([&](VkCommandBuffer cmd) { pfnCmdBuildAS(cmd, 1, &build, &ranges); });
        return as;
    }

    void buildScene(const Scene& scene) {
        // Bottom level: one AABB per sphere, so primitive index == sphere index.
        uint32_t n = (uint32_t)scene.spheres.size();
        Buffer aabbs = createBuffer(sizeof(VkAabbPositionsKHR) * n,
                                     VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true);
        auto* boxes = (VkAabbPositionsKHR*)aabbs.mapped;
        for (uint32_t i = 0; i < n; i++) {
            const Sphere& s = scene.spheres[i];
            boxes[i] = {s.center[0] - s.radius, s.center[1] - s.radius, s.center[2] - s.radius,
                        s.center[0] + s.radius, s.center[1] + s.radius, s.center[2] + s.radius};
        }
        VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        geom.geometryType = VK_GEOMETRY_TYPE_AABBS_KHR;
        geom.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
        geom.geometry.aabbs.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_AABBS_DATA_KHR;
        geom.geometry.aabbs.data.deviceAddress = aabbs.address;
        geom.geometry.aabbs.stride = sizeof(VkAabbPositionsKHR);
        blas = buildAS(VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR, geom, n);

        // Top level: a single identity instance of the BLAS.
        VkAccelerationStructureDeviceAddressInfoKHR ai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        ai.accelerationStructure = blas;
        Buffer instances = createBuffer(sizeof(VkAccelerationStructureInstanceKHR),
                                         VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR, true);
        VkAccelerationStructureInstanceKHR inst{};
        inst.transform.matrix[0][0] = inst.transform.matrix[1][1] = inst.transform.matrix[2][2] = 1.0f;
        inst.mask = 0xFF;
        inst.accelerationStructureReference = pfnGetASAddress(device, &ai);
        std::memcpy(instances.mapped, &inst, sizeof(inst));

        VkAccelerationStructureGeometryKHR tgeom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
        tgeom.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
        tgeom.geometry.instances.sType = VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
        tgeom.geometry.instances.data.deviceAddress = instances.address;
        tlas = buildAS(VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR, tgeom, 1);
    }
};

void Runner::render(const std::string& shaderPath, const Scene& scene, int width, int height,
                    int samples, int passes, int maxDepth, bool gamma, const std::string& outPath) {
    buildScene(scene);

    // Scene buffer
    Buffer sceneBuf = createBuffer(sizeof(SceneBuffer), VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, true);
    auto* sb = (SceneBuffer*)sceneBuf.mapped;
    std::memset(sb, 0, sizeof(SceneBuffer));
    for (size_t i = 0; i < scene.spheres.size(); i++) {
        const Sphere& s = scene.spheres[i];
        sb->geometry[i][0] = s.center[0]; sb->geometry[i][1] = s.center[1];
        sb->geometry[i][2] = s.center[2]; sb->geometry[i][3] = s.radius;
        sb->material[i][0] = s.albedo[0]; sb->material[i][1] = s.albedo[1];
        sb->material[i][2] = s.albedo[2]; sb->material[i][3] = s.param;
        sb->kind[i] = s.kind;
    }

    // Frame image
    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = VK_FORMAT_R32G32B32A32_SFLOAT;
    ii.extent = {(uint32_t)width, (uint32_t)height, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    check(vkCreateImage(device, &ii, nullptr, &image), "vkCreateImage");
    VkMemoryRequirements req;
    vkGetImageMemoryRequirements(device, image, &req);
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    check(vkAllocateMemory(device, &mai, nullptr, &imageMemory), "vkAllocateMemory(image)");
    check(vkBindImageMemory(device, image, imageMemory, 0), "vkBindImageMemory");
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = ii.format;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    check(vkCreateImageView(device, &vi, nullptr, &imageView), "vkCreateImageView");

    size_t pixelBytes = (size_t)width * height * 4 * sizeof(float);
    Buffer readback = createBuffer(pixelBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true);

    // Descriptors
    VkDescriptorSetLayoutBinding bindings[3] = {
        {0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
        {2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr},
    };
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 3;
    li.pBindings = bindings;
    check(vkCreateDescriptorSetLayout(device, &li, nullptr, &setLayout), "vkCreateDescriptorSetLayout");

    VkPushConstantRange pushRange{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(PushConstants)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &setLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pushRange;
    check(vkCreatePipelineLayout(device, &pli, nullptr, &pipelineLayout), "vkCreatePipelineLayout");

    VkDescriptorPoolSize poolSizes[3] = {
        {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1},
        {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1},
    };
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dpi.maxSets = 1;
    dpi.poolSizeCount = 3;
    dpi.pPoolSizes = poolSizes;
    check(vkCreateDescriptorPool(device, &dpi, nullptr, &descriptorPool), "vkCreateDescriptorPool");
    VkDescriptorSetAllocateInfo dsai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dsai.descriptorPool = descriptorPool;
    dsai.descriptorSetCount = 1;
    dsai.pSetLayouts = &setLayout;
    VkDescriptorSet set;
    check(vkAllocateDescriptorSets(device, &dsai, &set), "vkAllocateDescriptorSets");

    VkWriteDescriptorSetAccelerationStructureKHR asWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    asWrite.accelerationStructureCount = 1;
    asWrite.pAccelerationStructures = &tlas;
    VkDescriptorImageInfo imageInfo{VK_NULL_HANDLE, imageView, VK_IMAGE_LAYOUT_GENERAL};
    VkDescriptorBufferInfo bufferInfo{sceneBuf.buffer, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet writes[3] = {};
    for (int i = 0; i < 3; i++) {
        writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet = set;
        writes[i].dstBinding = (uint32_t)i;
        writes[i].descriptorCount = 1;
        writes[i].descriptorType = bindings[i].descriptorType;
    }
    writes[0].pNext = &asWrite;
    writes[1].pImageInfo = &imageInfo;
    writes[2].pBufferInfo = &bufferInfo;
    vkUpdateDescriptorSets(device, 3, writes, 0, nullptr);

    // Pipeline
    std::vector<char> code = readFile(shaderPath);
    VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    smi.codeSize = code.size();
    smi.pCode = (const uint32_t*)code.data();
    check(vkCreateShaderModule(device, &smi, nullptr, &shaderModule), "vkCreateShaderModule");
    VkComputePipelineCreateInfo cpi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = shaderModule;
    cpi.stage.pName = "MAIN";
    cpi.layout = pipelineLayout;
    check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cpi, nullptr, &pipeline), "vkCreateComputePipelines");

    PushConstants pc{};
    pc.width = width;
    pc.height = height;
    pc.samples = samples;
    pc.maxDepth = maxDepth;
    pc.sphereCount = (int32_t)scene.spheres.size();
    for (int i = 0; i < 3; i++) {
        pc.lookFrom[i] = scene.lookFrom[i];
        pc.lookAt[i] = scene.lookAt[i];
    }
    pc.vup[1] = 1.0f;
    pc.vfov = scene.vfov;
    pc.defocusAngle = scene.defocusAngle;
    pc.focusDist = scene.focusDist;

    std::vector<double> accum((size_t)width * height * 3, 0.0);
    for (int pass = 0; pass < passes; pass++) {
        pc.seed = pass;
        submitAndWait([&](VkCommandBuffer cmd) {
            VkImageMemoryBarrier toGeneral{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            toGeneral.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            toGeneral.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            toGeneral.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            toGeneral.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            toGeneral.srcQueueFamilyIndex = toGeneral.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toGeneral.image = image;
            toGeneral.subresourceRange = vi.subresourceRange;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &toGeneral);

            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
            vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pipelineLayout, 0, 1, &set, 0, nullptr);
            vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pc), &pc);
            vkCmdDispatch(cmd, (width + kLocalSize - 1) / kLocalSize, (height + kLocalSize - 1) / kLocalSize, 1);

            VkImageMemoryBarrier toTransfer = toGeneral;
            toTransfer.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            toTransfer.oldLayout = VK_IMAGE_LAYOUT_GENERAL;
            toTransfer.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                                 0, nullptr, 0, nullptr, 1, &toTransfer);

            VkBufferImageCopy copy{};
            copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            copy.imageExtent = ii.extent;
            vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_GENERAL, readback.buffer, 1, &copy);
        });
        const float* px = (const float*)readback.mapped;
        for (size_t i = 0, n = (size_t)width * height; i < n; i++) {
            for (int c = 0; c < 3; c++) accum[i * 3 + c] += px[i * 4 + c];
        }
        if (passes > 1) std::cerr << "\rpass " << (pass + 1) << "/" << passes << std::flush;
    }
    if (passes > 1) std::cerr << "\n";

    // write_color(): average, linear_to_gamma, clamp to [0, 0.999], scale to bytes.
    std::ofstream out(outPath, std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    std::vector<unsigned char> bytes((size_t)width * height * 3);
    for (size_t i = 0; i < accum.size(); i++) {
        double c = accum[i] / passes;
        if (gamma) c = c > 0 ? std::sqrt(c) : 0.0;
        bytes[i] = (unsigned char)(256 * std::clamp(c, 0.0, 0.999));
    }
    out.write((const char*)bytes.data(), bytes.size());
    std::cerr << "wrote " << outPath << " (" << width << "x" << height << ", "
              << samples * passes << " spp)\n";

}

void usage() {
    std::cerr <<
        "usage: rtiow_runner <shader.spv> <scene> <out.ppm> [options]\n"
        "  scenes: one-sphere two-spheres materials materials-view materials-dof final\n"
        "  --width N      image width (height follows 16:9; default from scene)\n"
        "  --samples N    samples per pixel per pass (default 1)\n"
        "  --passes N     dispatches averaged together (default 1)\n"
        "  --depth N      max bounce depth (default 10)\n"
        "  --gamma        apply the book's gamma-2 correction on output (chapter 9.5 onwards)\n"
        "  --device N     Vulkan physical device index\n"
        "  --validate     enable VK_LAYER_KHRONOS_validation\n";
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) { usage(); return 1; }
    try {
        std::string shader = argv[1], sceneName = argv[2], out = argv[3];
        int width = -1, samples = 1, passes = 1, depth = 10, deviceIndex = -1;
        bool gamma = false, validate = false;
        for (int i = 4; i < argc; i++) {
            std::string a = argv[i];
            auto next = [&]() {
                if (i + 1 >= argc) throw std::runtime_error("missing value for " + a);
                return std::stoi(argv[++i]);
            };
            if (a == "--width") width = next();
            else if (a == "--samples") samples = next();
            else if (a == "--passes") passes = next();
            else if (a == "--depth") depth = next();
            else if (a == "--device") deviceIndex = next();
            else if (a == "--gamma") gamma = true;
            else if (a == "--validate") validate = true;
            else { usage(); return 1; }
        }
        Scene scene = makeScene(sceneName);
        if (width < 0) width = scene.width;
        int height = std::max(1, (int)(width / (16.0 / 9.0)));

        Runner runner(validate, deviceIndex);
        runner.render(shader, scene, width, height, samples, passes, depth, gamma, out);
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
    return 0;
}
