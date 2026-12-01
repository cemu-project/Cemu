#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <aaudio/AAudio.h>
#include <jni.h>
#include <vulkan/vulkan.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#define CEMU_LOG(...) __android_log_print(ANDROID_LOG_INFO, "CemuAndroid", __VA_ARGS__)

namespace {

struct AndroidBridge {
    ANativeWindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat swapchainFormat = VK_FORMAT_UNDEFINED;
    VkExtent2D swapchainExtent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> imageViews;
    std::vector<VkFramebuffer> framebuffers;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquireSemaphore = VK_NULL_HANDLE;
    VkSemaphore renderSemaphore = VK_NULL_HANDLE;
    std::atomic<bool> surfaceValid{false};
    std::mutex mutex;
};

AndroidBridge g_bridge;

bool hasExtension(const std::vector<VkExtensionProperties>& available, const char* wanted) {
    for (const auto& item : available) {
        if (std::strcmp(item.extensionName, wanted) == 0)
            return true;
    }
    return false;
}

void destroySwapchainLocked() {
    if (g_bridge.device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(g_bridge.device);

    for (VkFramebuffer framebuffer : g_bridge.framebuffers)
        if (framebuffer != VK_NULL_HANDLE)
            vkDestroyFramebuffer(g_bridge.device, framebuffer, nullptr);
    g_bridge.framebuffers.clear();

    for (VkImageView view : g_bridge.imageViews)
        if (view != VK_NULL_HANDLE)
            vkDestroyImageView(g_bridge.device, view, nullptr);
    g_bridge.imageViews.clear();

    if (g_bridge.renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(g_bridge.device, g_bridge.renderPass, nullptr);
        g_bridge.renderPass = VK_NULL_HANDLE;
    }
    if (g_bridge.swapchain != VK_NULL_HANDLE) {
        vkDestroySwapchainKHR(g_bridge.device, g_bridge.swapchain, nullptr);
        g_bridge.swapchain = VK_NULL_HANDLE;
    }
    g_bridge.images.clear();
}

bool createSwapchainLocked() {
    if (!g_bridge.surfaceValid.load() || g_bridge.window == nullptr)
        return false;

    destroySwapchainLocked();

    VkSurfaceCapabilitiesKHR capabilities{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g_bridge.physicalDevice, g_bridge.surface, &capabilities) != VK_SUCCESS)
        return false;

    VkSurfaceFormatKHR format{};
    bool formatFound = false;
    uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_bridge.physicalDevice, g_bridge.surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(g_bridge.physicalDevice, g_bridge.surface, &formatCount, formats.data());
    for (const auto& candidate : formats) {
        if (candidate.format == VK_FORMAT_R8G8B8A8_SRGB || candidate.format == VK_FORMAT_B8G8R8A8_SRGB) {
            format = candidate;
            formatFound = true;
            break;
        }
    }
    if (!formatFound && !formats.empty())
        format = formats.front();
    if (!formatFound)
        return false;

    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    uint32_t presentModeCount = 0;
    vkGetPhysicalDeviceSurfacePresentModesKHR(g_bridge.physicalDevice, g_bridge.surface, &presentModeCount, nullptr);
    std::vector<VkPresentModeKHR> presentModes(presentModeCount);
    vkGetPhysicalDeviceSurfacePresentModesKHR(g_bridge.physicalDevice, g_bridge.surface, &presentModeCount, presentModes.data());
    for (VkPresentModeKHR mode : presentModes) {
        if (mode == VK_PRESENT_MODE_MAILBOX_KHR) {
            presentMode = mode;
            break;
        }
    }

    VkExtent2D extent = capabilities.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = static_cast<uint32_t>(ANativeWindow_getWidth(g_bridge.window));
        extent.height = static_cast<uint32_t>(ANativeWindow_getHeight(g_bridge.window));
    }
    if (extent.width == 0 || extent.height == 0)
        return false;

    uint32_t imageCount = capabilities.minImageCount + 1;
    if (capabilities.maxImageCount > 0 && imageCount > capabilities.maxImageCount)
        imageCount = capabilities.maxImageCount;

    VkSwapchainCreateInfoKHR createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    createInfo.surface = g_bridge.surface;
    createInfo.minImageCount = imageCount;
    createInfo.imageFormat = format.format;
    createInfo.imageColorSpace = format.colorSpace;
    createInfo.imageExtent = extent;
    createInfo.imageArrayLayers = 1;
    createInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    createInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    createInfo.preTransform = capabilities.currentTransform;
    createInfo.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    createInfo.presentMode = presentMode;
    createInfo.clipped = VK_TRUE;

    VkResult result = vkCreateSwapchainKHR(g_bridge.device, &createInfo, nullptr, &g_bridge.swapchain);
    if (result != VK_SUCCESS)
        return false;

    g_bridge.swapchainFormat = format.format;
    g_bridge.swapchainExtent = extent;

    uint32_t count = 0;
    if (vkGetSwapchainImagesKHR(g_bridge.device, g_bridge.swapchain, &count, nullptr) != VK_SUCCESS)
        return false;
    g_bridge.images.resize(count);
    if (vkGetSwapchainImagesKHR(g_bridge.device, g_bridge.swapchain, &count, g_bridge.images.data()) != VK_SUCCESS)
        return false;

    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = g_bridge.swapchainFormat;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentReference colorReference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorReference;

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &colorAttachment;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    if (vkCreateRenderPass(g_bridge.device, &renderPassInfo, nullptr, &g_bridge.renderPass) != VK_SUCCESS)
        return false;

    g_bridge.imageViews.resize(count);
    g_bridge.framebuffers.resize(count);
    for (uint32_t i = 0; i < count; ++i) {
        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image = g_bridge.images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = g_bridge.swapchainFormat;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        if (vkCreateImageView(g_bridge.device, &viewInfo, nullptr, &g_bridge.imageViews[i]) != VK_SUCCESS)
            return false;

        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = g_bridge.renderPass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = &g_bridge.imageViews[i];
        framebufferInfo.width = extent.width;
        framebufferInfo.height = extent.height;
        framebufferInfo.layers = 1;
        if (vkCreateFramebuffer(g_bridge.device, &framebufferInfo, nullptr, &g_bridge.framebuffers[i]) != VK_SUCCESS)
            return false;
    }

    CEMU_LOG("Android swapchain created: %ux%u", extent.width, extent.height);
    return true;
}

bool initializeVulkanLocked() {
    uint32_t instanceExtensionCount = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &instanceExtensionCount, nullptr) != VK_SUCCESS)
        return false;
    std::vector<VkExtensionProperties> instanceExtensions(instanceExtensionCount);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &instanceExtensionCount, instanceExtensions.data()) != VK_SUCCESS)
        return false;
    if (!hasExtension(instanceExtensions, VK_KHR_SURFACE_EXTENSION_NAME) ||
        !hasExtension(instanceExtensions, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME))
        return false;

    const char* instanceExtensionsEnabled[] = {
        VK_KHR_SURFACE_EXTENSION_NAME,
        VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
    };
    VkApplicationInfo appInfo{};
    appInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    appInfo.pApplicationName = "Cemu Android";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 2, 0);
    appInfo.pEngineName = "Cemu";
    appInfo.engineVersion = appInfo.applicationVersion;
    appInfo.apiVersion = VK_API_VERSION_1_1;

    VkInstanceCreateInfo instanceInfo{};
    instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    instanceInfo.pApplicationInfo = &appInfo;
    instanceInfo.enabledExtensionCount = 2;
    instanceInfo.ppEnabledExtensionNames = instanceExtensionsEnabled;
    if (vkCreateInstance(&instanceInfo, nullptr, &g_bridge.instance) != VK_SUCCESS)
        return false;

    VkAndroidSurfaceCreateInfoKHR surfaceInfo{};
    surfaceInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    surfaceInfo.window = g_bridge.window;
    if (vkCreateAndroidSurfaceKHR(g_bridge.instance, &surfaceInfo, nullptr, &g_bridge.surface) != VK_SUCCESS)
        return false;

    uint32_t deviceCount = 0;
    if (vkEnumeratePhysicalDevices(g_bridge.instance, &deviceCount, nullptr) != VK_SUCCESS || deviceCount == 0)
        return false;
    std::vector<VkPhysicalDevice> devices(deviceCount);
    if (vkEnumeratePhysicalDevices(g_bridge.instance, &deviceCount, devices.data()) != VK_SUCCESS)
        return false;

    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(candidate, &properties);
        if (VK_VERSION_MAJOR(properties.apiVersion) < 1 || VK_VERSION_MINOR(properties.apiVersion) < 1)
            continue;

        uint32_t extensionCount = 0;
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, nullptr);
        std::vector<VkExtensionProperties> deviceExtensions(extensionCount);
        vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extensionCount, deviceExtensions.data());
        if (!hasExtension(deviceExtensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            continue;

        uint32_t queueCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queueCount, nullptr);
        std::vector<VkQueueFamilyProperties> queues(queueCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queueCount, queues.data());

        int graphicsQueue = -1;
        int presentQueue = -1;
        for (uint32_t i = 0; i < queueCount; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, g_bridge.surface, &present);
            if ((queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && graphicsQueue < 0)
                graphicsQueue = static_cast<int>(i);
            if (present && presentQueue < 0)
                presentQueue = static_cast<int>(i);
        }
        if (graphicsQueue < 0 || presentQueue < 0)
            continue;

        g_bridge.physicalDevice = candidate;
        break;
    }

    if (g_bridge.physicalDevice == VK_NULL_HANDLE)
        return false;

    uint32_t queueFamilyCount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(g_bridge.physicalDevice, &queueFamilyCount, nullptr);
    std::vector<VkQueueFamilyProperties> queueFamilies(queueFamilyCount);
    vkGetPhysicalDeviceQueueFamilyProperties(g_bridge.physicalDevice, &queueFamilyCount, queueFamilies.data());

    int queueIndex = -1;
    for (uint32_t i = 0; i < queueFamilyCount; ++i) {
        VkBool32 present = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(g_bridge.physicalDevice, i, g_bridge.surface, &present);
        if (present && (queueFamilies[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
            queueIndex = static_cast<int>(i);
            break;
        }
    }
    if (queueIndex < 0)
        return false;

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queueCreateInfo{};
    queueCreateInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    queueCreateInfo.queueFamilyIndex = static_cast<uint32_t>(queueIndex);
    queueCreateInfo.queueCount = 1;
    queueCreateInfo.pQueuePriorities = &priority;

    const char* deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo deviceInfo{};
    deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueCreateInfo;
    deviceInfo.enabledExtensionCount = 1;
    deviceInfo.ppEnabledExtensionNames = deviceExtensions;
    if (vkCreateDevice(g_bridge.physicalDevice, &deviceInfo, nullptr, &g_bridge.device) != VK_SUCCESS)
        return false;

    vkGetDeviceQueue(g_bridge.device, static_cast<uint32_t>(queueIndex), 0, &g_bridge.queue);

    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    vkCreateSemaphore(g_bridge.device, &semaphoreInfo, nullptr, &g_bridge.acquireSemaphore);
    vkCreateSemaphore(g_bridge.device, &semaphoreInfo, nullptr, &g_bridge.renderSemaphore);

    VkCommandPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    poolInfo.queueFamilyIndex = static_cast<uint32_t>(queueIndex);
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    if (vkCreateCommandPool(g_bridge.device, &poolInfo, nullptr, &g_bridge.commandPool) != VK_SUCCESS)
        return false;

    VkCommandBufferAllocateInfo allocateInfo{};
    allocateInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocateInfo.commandPool = g_bridge.commandPool;
    allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocateInfo.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(g_bridge.device, &allocateInfo, &g_bridge.commandBuffer) != VK_SUCCESS)
        return false;

    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(g_bridge.device, &fenceInfo, nullptr, &g_bridge.fence) != VK_SUCCESS)
        return false;

    g_bridge.surfaceValid.store(true);
    CEMU_LOG("Android Vulkan initialized");
    return true;
}

void destroyVulkanLocked() {
    g_bridge.surfaceValid.store(false);
    if (g_bridge.device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(g_bridge.device);

    destroySwapchainLocked();
    if (g_bridge.fence != VK_NULL_HANDLE)
        vkDestroyFence(g_bridge.device, g_bridge.fence, nullptr);
    g_bridge.fence = VK_NULL_HANDLE;
    if (g_bridge.acquireSemaphore != VK_NULL_HANDLE)
        vkDestroySemaphore(g_bridge.device, g_bridge.acquireSemaphore, nullptr);
    g_bridge.acquireSemaphore = VK_NULL_HANDLE;
    if (g_bridge.renderSemaphore != VK_NULL_HANDLE)
        vkDestroySemaphore(g_bridge.device, g_bridge.renderSemaphore, nullptr);
    g_bridge.renderSemaphore = VK_NULL_HANDLE;
    if (g_bridge.commandPool != VK_NULL_HANDLE)
        vkDestroyCommandPool(g_bridge.device, g_bridge.commandPool, nullptr);
    g_bridge.commandPool = VK_NULL_HANDLE;
    g_bridge.commandBuffer = VK_NULL_HANDLE;
    if (g_bridge.device != VK_NULL_HANDLE)
        vkDestroyDevice(g_bridge.device, nullptr);
    g_bridge.device = VK_NULL_HANDLE;
    if (g_bridge.surface != VK_NULL_HANDLE)
        vkDestroySurfaceKHR(g_bridge.instance, g_bridge.surface, nullptr);
    g_bridge.surface = VK_NULL_HANDLE;
    if (g_bridge.instance != VK_NULL_HANDLE)
        vkDestroyInstance(g_bridge.instance, nullptr);
    g_bridge.instance = VK_NULL_HANDLE;
    g_bridge.physicalDevice = VK_NULL_HANDLE;
    g_bridge.queue = VK_NULL_HANDLE;
}

void renderFrameLocked() {
    if (!g_bridge.surfaceValid.load() || g_bridge.swapchain == VK_NULL_HANDLE)
        return;

    uint32_t imageIndex = 0;
    VkResult acquire = vkAcquireNextImageKHR(g_bridge.device, g_bridge.swapchain, UINT64_MAX,
                                             g_bridge.acquireSemaphore, VK_NULL_HANDLE, &imageIndex);
    if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
        createSwapchainLocked();
        return;
    }
    if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR)
        return;

    vkWaitForFences(g_bridge.device, 1, &g_bridge.fence, VK_TRUE, UINT64_MAX);
    vkResetFences(g_bridge.device, 1, &g_bridge.fence);
    vkResetCommandBuffer(g_bridge.commandBuffer, 0);

    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    vkBeginCommandBuffer(g_bridge.commandBuffer, &beginInfo);

    VkClearValue clearValue{};
    clearValue.color = {{0.02f, 0.03f, 0.06f, 1.0f}};
    VkRenderPassBeginInfo passInfo{};
    passInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    passInfo.renderPass = g_bridge.renderPass;
    passInfo.framebuffer = g_bridge.framebuffers[imageIndex];
    passInfo.renderArea.extent = g_bridge.swapchainExtent;
    passInfo.clearValueCount = 1;
    passInfo.pClearValues = &clearValue;
    vkCmdBeginRenderPass(g_bridge.commandBuffer, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(g_bridge.commandBuffer);
    vkEndCommandBuffer(g_bridge.commandBuffer);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submitInfo{};
    submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submitInfo.waitSemaphoreCount = 1;
    submitInfo.pWaitSemaphores = &g_bridge.acquireSemaphore;
    submitInfo.pWaitDstStageMask = &waitStage;
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &g_bridge.commandBuffer;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &g_bridge.renderSemaphore;
    if (vkQueueSubmit(g_bridge.queue, 1, &submitInfo, g_bridge.fence) != VK_SUCCESS)
        return;

    VkPresentInfoKHR presentInfo{};
    presentInfo.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &g_bridge.renderSemaphore;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &g_bridge.swapchain;
    presentInfo.pImageIndices = &imageIndex;
    VkResult present = vkQueuePresentKHR(g_bridge.queue, &presentInfo);
    if (present == VK_ERROR_OUT_OF_DATE_KHR || present == VK_SUBOPTIMAL_KHR)
        createSwapchainLocked();
}

} // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_info_cemu_android_MainActivity_nativeAttachSurface(JNIEnv* env, jclass, jobject javaSurface) {
    (void)env;
    std::lock_guard<std::mutex> lock(g_bridge.mutex);

    if (javaSurface == nullptr)
        return JNI_FALSE;

    if (g_bridge.instance == VK_NULL_HANDLE) {
        g_bridge.window = ANativeWindow_fromSurface(env, javaSurface);
        if (g_bridge.window == nullptr)
            return JNI_FALSE;
        if (!initializeVulkanLocked()) {
            destroyVulkanLocked();
            return JNI_FALSE;
        }
    }

    return createSwapchainLocked() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_info_cemu_android_MainActivity_nativeDetachSurface(JNIEnv* env, jclass) {
    (void)env;
    std::lock_guard<std::mutex> lock(g_bridge.mutex);
    g_bridge.surfaceValid.store(false);
    destroySwapchainLocked();
}

extern "C" JNIEXPORT void JNICALL
Java_info_cemu_android_MainActivity_nativeRenderFrame(JNIEnv* env, jclass) {
    (void)env;
    std::lock_guard<std::mutex> lock(g_bridge.mutex);
    renderFrameLocked();
}

extern "C" JNIEXPORT void JNICALL
Java_info_cemu_android_MainActivity_nativeDestroy(JNIEnv* env, jclass) {
    (void)env;
    std::lock_guard<std::mutex> lock(g_bridge.mutex);
    destroyVulkanLocked();
    if (g_bridge.window != nullptr) {
        ANativeWindow_release(g_bridge.window);
        g_bridge.window = nullptr;
    }
}
