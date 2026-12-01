#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <vector>

namespace {

#define CEMU_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "CemuAndroid", __VA_ARGS__)
#define CEMU_LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "CemuAndroid", __VA_ARGS__)

struct VulkanState {
    ANativeWindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkQueue queue = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    std::vector<VkImageView> imageViews;
    std::vector<VkFramebuffer> framebuffers;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkSemaphore rendered = VK_NULL_HANDLE;
    VkFence frameFence = VK_NULL_HANDLE;
    std::mutex mutex;
};

VulkanState g;

bool hasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    return std::any_of(extensions.begin(), extensions.end(), [name](const auto& extension) {
        return std::strcmp(extension.extensionName, name) == 0;
    });
}

void destroySwapchain() {
    if (g.device == VK_NULL_HANDLE)
        return;
    vkDeviceWaitIdle(g.device);
    for (auto framebuffer : g.framebuffers)
        if (framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(g.device, framebuffer, nullptr);
    g.framebuffers.clear();
    for (auto view : g.imageViews)
        if (view != VK_NULL_HANDLE) vkDestroyImageView(g.device, view, nullptr);
    g.imageViews.clear();
    if (g.renderPass != VK_NULL_HANDLE) vkDestroyRenderPass(g.device, g.renderPass, nullptr);
    g.renderPass = VK_NULL_HANDLE;
    if (g.swapchain != VK_NULL_HANDLE) vkDestroySwapchainKHR(g.device, g.swapchain, nullptr);
    g.swapchain = VK_NULL_HANDLE;
    g.images.clear();
    g.format = VK_FORMAT_UNDEFINED;
    g.extent = {};
}

void destroyVulkan() {
    destroySwapchain();
    if (g.device != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(g.device);
        if (g.frameFence != VK_NULL_HANDLE) vkDestroyFence(g.device, g.frameFence, nullptr);
        if (g.acquired != VK_NULL_HANDLE) vkDestroySemaphore(g.device, g.acquired, nullptr);
        if (g.rendered != VK_NULL_HANDLE) vkDestroySemaphore(g.device, g.rendered, nullptr);
        if (g.commandPool != VK_NULL_HANDLE) vkDestroyCommandPool(g.device, g.commandPool, nullptr);
        vkDestroyDevice(g.device, nullptr);
    }
    g.device = VK_NULL_HANDLE;
    g.queue = VK_NULL_HANDLE;
    g.frameFence = VK_NULL_HANDLE;
    g.acquired = VK_NULL_HANDLE;
    g.rendered = VK_NULL_HANDLE;
    g.commandPool = VK_NULL_HANDLE;
    g.commandBuffer = VK_NULL_HANDLE;
    if (g.surface != VK_NULL_HANDLE && g.instance != VK_NULL_HANDLE)
        vkDestroySurfaceKHR(g.instance, g.surface, nullptr);
    g.surface = VK_NULL_HANDLE;
    if (g.instance != VK_NULL_HANDLE) vkDestroyInstance(g.instance, nullptr);
    g.instance = VK_NULL_HANDLE;
    g.physicalDevice = VK_NULL_HANDLE;
}

void releaseWindow() {
    if (g.window != nullptr) ANativeWindow_release(g.window);
    g.window = nullptr;
}

bool createInstanceAndDevice() {
    uint32_t count = 0;
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr) != VK_SUCCESS)
        return false;
    std::vector<VkExtensionProperties> extensions(count);
    if (vkEnumerateInstanceExtensionProperties(nullptr, &count, extensions.data()) != VK_SUCCESS ||
        !hasExtension(extensions, VK_KHR_SURFACE_EXTENSION_NAME) ||
        !hasExtension(extensions, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME)) {
        CEMU_LOGE("Required Vulkan Android surface extensions are unavailable");
        return false;
    }

    const char* enabledExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME};
    VkApplicationInfo appInfo{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    appInfo.pApplicationName = "Cemu Android";
    appInfo.applicationVersion = VK_MAKE_VERSION(0, 2, 0);
    appInfo.pEngineName = "Cemu";
    appInfo.engineVersion = VK_MAKE_VERSION(0, 2, 0);
    appInfo.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &appInfo;
    instanceInfo.enabledExtensionCount = 2;
    instanceInfo.ppEnabledExtensionNames = enabledExtensions;
    VkResult result = vkCreateInstance(&instanceInfo, nullptr, &g.instance);
    if (result != VK_SUCCESS) {
        CEMU_LOGE("vkCreateInstance failed: %d", result);
        return false;
    }

    VkAndroidSurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    surfaceInfo.window = g.window;
    result = vkCreateAndroidSurfaceKHR(g.instance, &surfaceInfo, nullptr, &g.surface);
    if (result != VK_SUCCESS) {
        CEMU_LOGE("vkCreateAndroidSurfaceKHR failed: %d", result);
        return false;
    }

    if (vkEnumeratePhysicalDevices(g.instance, &count, nullptr) != VK_SUCCESS || count == 0) {
        CEMU_LOGE("No Vulkan physical device found");
        return false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    if (vkEnumeratePhysicalDevices(g.instance, &count, devices.data()) != VK_SUCCESS)
        return false;

    for (VkPhysicalDevice candidate : devices) {
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(candidate, &properties);
        if (VK_VERSION_MAJOR(properties.apiVersion) < 1 ||
            (VK_VERSION_MAJOR(properties.apiVersion) == 1 && VK_VERSION_MINOR(properties.apiVersion) < 1))
            continue;

        uint32_t extCount = 0;
        if (vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, nullptr) != VK_SUCCESS)
            continue;
        std::vector<VkExtensionProperties> deviceExtensions(extCount);
        if (vkEnumerateDeviceExtensionProperties(candidate, nullptr, &extCount, deviceExtensions.data()) != VK_SUCCESS ||
            !hasExtension(deviceExtensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
            continue;

        uint32_t familyCount = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, nullptr);
        std::vector<VkQueueFamilyProperties> families(familyCount);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &familyCount, families.data());
        for (uint32_t i = 0; i < familyCount; ++i) {
            VkBool32 canPresent = VK_FALSE;
            if ((families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0 || families[i].queueCount == 0)
                continue;
            if (vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, g.surface, &canPresent) != VK_SUCCESS || !canPresent)
                continue;
            g.physicalDevice = candidate;
            g.queueFamily = i;
            break;
        }
        if (g.physicalDevice != VK_NULL_HANDLE) break;
    }
    if (g.physicalDevice == VK_NULL_HANDLE) {
        CEMU_LOGE("No Vulkan 1.1 graphics/present queue with swapchain support found");
        return false;
    }

    float priority = 1.0f;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueFamilyIndex = g.queueFamily;
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    const char* deviceExtensionNames[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = 1;
    deviceInfo.ppEnabledExtensionNames = deviceExtensionNames;
    result = vkCreateDevice(g.physicalDevice, &deviceInfo, nullptr, &g.device);
    if (result != VK_SUCCESS) {
        CEMU_LOGE("vkCreateDevice failed: %d", result);
        return false;
    }
    vkGetDeviceQueue(g.device, g.queueFamily, 0, &g.queue);

    VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    if (vkCreateSemaphore(g.device, &semaphoreInfo, nullptr, &g.acquired) != VK_SUCCESS ||
        vkCreateSemaphore(g.device, &semaphoreInfo, nullptr, &g.rendered) != VK_SUCCESS) {
        CEMU_LOGE("Failed to create Vulkan frame semaphores");
        return false;
    }
    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    poolInfo.queueFamilyIndex = g.queueFamily;
    if (vkCreateCommandPool(g.device, &poolInfo, nullptr, &g.commandPool) != VK_SUCCESS)
        return false;
    VkCommandBufferAllocateInfo commandInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandInfo.commandPool = g.commandPool;
    commandInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandInfo.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(g.device, &commandInfo, &g.commandBuffer) != VK_SUCCESS)
        return false;
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(g.device, &fenceInfo, nullptr, &g.frameFence) != VK_SUCCESS)
        return false;
    return true;
}

bool createSwapchain() {
    if (g.device == VK_NULL_HANDLE || g.surface == VK_NULL_HANDLE || g.window == nullptr)
        return false;
    destroySwapchain();

    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(g.physicalDevice, g.surface, &caps) != VK_SUCCESS ||
        (caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) == 0)
        return false;

    uint32_t formatCount = 0;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(g.physicalDevice, g.surface, &formatCount, nullptr) != VK_SUCCESS || formatCount == 0)
        return false;
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(g.physicalDevice, g.surface, &formatCount, formats.data()) != VK_SUCCESS)
        return false;
    VkSurfaceFormatKHR chosen = formats.front();
    if (formats.size() == 1 && formats.front().format == VK_FORMAT_UNDEFINED) {
        chosen.format = VK_FORMAT_R8G8B8A8_UNORM;
    } else {
        const auto preferred = std::find_if(formats.begin(), formats.end(), [](const auto& f) {
            return f.format == VK_FORMAT_R8G8B8A8_SRGB || f.format == VK_FORMAT_B8G8R8A8_SRGB;
        });
        if (preferred != formats.end()) chosen = *preferred;
    }

    uint32_t modeCount = 0;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(g.physicalDevice, g.surface, &modeCount, nullptr) != VK_SUCCESS || modeCount == 0)
        return false;
    std::vector<VkPresentModeKHR> modes(modeCount);
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(g.physicalDevice, g.surface, &modeCount, modes.data()) != VK_SUCCESS)
        return false;
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end())
        presentMode = VK_PRESENT_MODE_MAILBOX_KHR;

    VkExtent2D extent = caps.currentExtent;
    if (extent.width == UINT32_MAX) {
        extent.width = static_cast<uint32_t>(std::max(0, ANativeWindow_getWidth(g.window)));
        extent.height = static_cast<uint32_t>(std::max(0, ANativeWindow_getHeight(g.window)));
        extent.width = std::clamp(extent.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        extent.height = std::clamp(extent.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (extent.width == 0 || extent.height == 0) return false;

    uint32_t imageCount = caps.minImageCount + 1;
    if (caps.maxImageCount != 0) imageCount = std::min(imageCount, caps.maxImageCount);
    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    constexpr VkCompositeAlphaFlagBitsKHR alphaOptions[] = {
        VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
        VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR
    };
    bool alphaFound = false;
    for (auto option : alphaOptions) {
        if (caps.supportedCompositeAlpha & option) { alpha = option; alphaFound = true; break; }
    }
    if (!alphaFound) return false;

    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = g.surface;
    info.minImageCount = imageCount;
    info.imageFormat = chosen.format;
    info.imageColorSpace = chosen.colorSpace;
    info.imageExtent = extent;
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = caps.currentTransform;
    info.compositeAlpha = alpha;
    info.presentMode = presentMode;
    info.clipped = VK_TRUE;
    VkResult result = vkCreateSwapchainKHR(g.device, &info, nullptr, &g.swapchain);
    if (result != VK_SUCCESS) { CEMU_LOGE("vkCreateSwapchainKHR failed: %d", result); return false; }
    g.format = chosen.format;
    g.extent = extent;

    uint32_t actualCount = 0;
    if (vkGetSwapchainImagesKHR(g.device, g.swapchain, &actualCount, nullptr) != VK_SUCCESS || actualCount == 0)
        goto fail;
    g.images.resize(actualCount);
    if (vkGetSwapchainImagesKHR(g.device, g.swapchain, &actualCount, g.images.data()) != VK_SUCCESS)
        goto fail;

    {
        VkAttachmentDescription attachment{};
        attachment.format = g.format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkRenderPassCreateInfo renderInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        renderInfo.attachmentCount = 1;
        renderInfo.pAttachments = &attachment;
        renderInfo.subpassCount = 1;
        renderInfo.pSubpasses = &subpass;
        if (vkCreateRenderPass(g.device, &renderInfo, nullptr, &g.renderPass) != VK_SUCCESS)
            goto fail;
    }

    g.imageViews.resize(actualCount, VK_NULL_HANDLE);
    g.framebuffers.resize(actualCount, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < actualCount; ++i) {
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = g.images[i];
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = g.format;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        if (vkCreateImageView(g.device, &viewInfo, nullptr, &g.imageViews[i]) != VK_SUCCESS)
            goto fail;
        VkFramebufferCreateInfo fbInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fbInfo.renderPass = g.renderPass;
        fbInfo.attachmentCount = 1;
        fbInfo.pAttachments = &g.imageViews[i];
        fbInfo.width = extent.width;
        fbInfo.height = extent.height;
        fbInfo.layers = 1;
        if (vkCreateFramebuffer(g.device, &fbInfo, nullptr, &g.framebuffers[i]) != VK_SUCCESS)
            goto fail;
    }
    CEMU_LOGI("Vulkan swapchain ready (%ux%u, %u images)", extent.width, extent.height, actualCount);
    return true;

fail:
    CEMU_LOGE("Failed to finish creating Vulkan swapchain resources");
    destroySwapchain();
    return false;
}

bool attachSurface(JNIEnv* env, jobject javaSurface) {
    if (javaSurface == nullptr) return false;
    destroyVulkan();
    releaseWindow();
    g.window = ANativeWindow_fromSurface(env, javaSurface);
    if (g.window == nullptr) return false;
    if (!createInstanceAndDevice() || !createSwapchain()) {
        destroyVulkan();
        releaseWindow();
        return false;
    }
    return true;
}

void renderFrame() {
    if (g.device == VK_NULL_HANDLE || g.swapchain == VK_NULL_HANDLE || g.images.empty()) return;
    if (vkWaitForFences(g.device, 1, &g.frameFence, VK_TRUE, UINT64_MAX) != VK_SUCCESS) return;

    uint32_t imageIndex = 0;
    VkResult result = vkAcquireNextImageKHR(g.device, g.swapchain, UINT64_MAX, g.acquired, VK_NULL_HANDLE, &imageIndex);
    if (result == VK_ERROR_OUT_OF_DATE_KHR) { createSwapchain(); return; }
    if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        CEMU_LOGE("vkAcquireNextImageKHR failed: %d", result);
        return;
    }
    if (imageIndex >= g.framebuffers.size()) { CEMU_LOGE("Invalid swapchain image index"); return; }
    if (vkResetFences(g.device, 1, &g.frameFence) != VK_SUCCESS ||
        vkResetCommandBuffer(g.commandBuffer, 0) != VK_SUCCESS)
        return;

    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    if (vkBeginCommandBuffer(g.commandBuffer, &begin) != VK_SUCCESS) return;
    VkClearValue clear{};
    clear.color = {{0.02f, 0.03f, 0.06f, 1.0f}};
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = g.renderPass;
    pass.framebuffer = g.framebuffers[imageIndex];
    pass.renderArea.extent = g.extent;
    pass.clearValueCount = 1;
    pass.pClearValues = &clear;
    vkCmdBeginRenderPass(g.commandBuffer, &pass, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdEndRenderPass(g.commandBuffer);
    if (vkEndCommandBuffer(g.commandBuffer) != VK_SUCCESS) return;

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = 1;
    submit.pWaitSemaphores = &g.acquired;
    submit.pWaitDstStageMask = &waitStage;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &g.commandBuffer;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &g.rendered;
    if (vkQueueSubmit(g.queue, 1, &submit, g.frameFence) != VK_SUCCESS) {
        CEMU_LOGE("vkQueueSubmit failed");
        return;
    }

    VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    present.waitSemaphoreCount = 1;
    present.pWaitSemaphores = &g.rendered;
    present.swapchainCount = 1;
    present.pSwapchains = &g.swapchain;
    present.pImageIndices = &imageIndex;
    result = vkQueuePresentKHR(g.queue, &present);
    if (result == VK_ERROR_OUT_OF_DATE_KHR || result == VK_SUBOPTIMAL_KHR) createSwapchain();
    else if (result != VK_SUCCESS) CEMU_LOGE("vkQueuePresentKHR failed: %d", result);
}

} // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_info_cemu_android_MainActivity_nativeAttachSurface(JNIEnv* env, jclass, jobject surface) {
    std::lock_guard<std::mutex> lock(g.mutex);
    return attachSurface(env, surface) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_info_cemu_android_MainActivity_nativeDetachSurface(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lock(g.mutex);
    destroyVulkan();
    releaseWindow();
}

extern "C" JNIEXPORT void JNICALL
Java_info_cemu_android_MainActivity_nativeRenderFrame(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lock(g.mutex);
    renderFrame();
}

extern "C" JNIEXPORT void JNICALL
Java_info_cemu_android_MainActivity_nativeDestroy(JNIEnv*, jclass) {
    std::lock_guard<std::mutex> lock(g.mutex);
    destroyVulkan();
    releaseWindow();
}
