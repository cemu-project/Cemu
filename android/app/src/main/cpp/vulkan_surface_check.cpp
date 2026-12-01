#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
class VulkanProbe
{
public:
    ~VulkanProbe()
    {
        if (surface != VK_NULL_HANDLE && instance != VK_NULL_HANDLE)
            vkDestroySurfaceKHR(instance, surface, nullptr);
        if (instance != VK_NULL_HANDLE)
            vkDestroyInstance(instance, nullptr);
        if (window != nullptr)
            ANativeWindow_release(window);
    }

    std::string Run(JNIEnv* env, jobject javaSurface)
    {
        window = ANativeWindow_fromSurface(env, javaSurface);
        if (window == nullptr)
            return "Android did not provide a native window.";

        uint32_t extensionCount = 0;
        VkResult result = vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, nullptr);
        if (result != VK_SUCCESS)
            return Error("Unable to enumerate Vulkan instance extensions", result);

        std::vector<VkExtensionProperties> extensions(extensionCount);
        result = vkEnumerateInstanceExtensionProperties(nullptr, &extensionCount, extensions.data());
        if (result != VK_SUCCESS)
            return Error("Unable to read Vulkan instance extensions", result);

        if (!HasExtension(extensions, VK_KHR_SURFACE_EXTENSION_NAME) ||
            !HasExtension(extensions, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME))
            return "Vulkan is present, but Android surface extensions are unavailable.";

        const char* enabledExtensions[] = {
            VK_KHR_SURFACE_EXTENSION_NAME,
            VK_KHR_ANDROID_SURFACE_EXTENSION_NAME,
        };

        VkApplicationInfo applicationInfo{};
        applicationInfo.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        applicationInfo.pApplicationName = "Cemu Android Vulkan Probe";
        applicationInfo.applicationVersion = VK_MAKE_VERSION(0, 1, 0);
        applicationInfo.pEngineName = "Cemu";
        applicationInfo.engineVersion = VK_MAKE_VERSION(0, 1, 0);
        applicationInfo.apiVersion = VK_API_VERSION_1_1;

        VkInstanceCreateInfo instanceInfo{};
        instanceInfo.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        instanceInfo.pApplicationInfo = &applicationInfo;
        instanceInfo.enabledExtensionCount = static_cast<uint32_t>(std::size(enabledExtensions));
        instanceInfo.ppEnabledExtensionNames = enabledExtensions;

        result = vkCreateInstance(&instanceInfo, nullptr, &instance);
        if (result != VK_SUCCESS)
            return Error("Unable to create a Vulkan 1.1 instance", result);

        VkAndroidSurfaceCreateInfoKHR surfaceInfo{};
        surfaceInfo.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
        surfaceInfo.window = window;
        result = vkCreateAndroidSurfaceKHR(instance, &surfaceInfo, nullptr, &surface);
        if (result != VK_SUCCESS)
            return Error("Unable to create the Android Vulkan surface", result);

        uint32_t deviceCount = 0;
        result = vkEnumeratePhysicalDevices(instance, &deviceCount, nullptr);
        if (result != VK_SUCCESS || deviceCount == 0)
            return "No Vulkan physical device is available for this surface.";

        std::vector<VkPhysicalDevice> devices(deviceCount);
        result = vkEnumeratePhysicalDevices(instance, &deviceCount, devices.data());
        if (result != VK_SUCCESS)
            return Error("Unable to enumerate Vulkan physical devices", result);

        for (VkPhysicalDevice device : devices)
        {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(device, &properties);
            if (VK_VERSION_MAJOR(properties.apiVersion) < 1 ||
                (VK_VERSION_MAJOR(properties.apiVersion) == 1 && VK_VERSION_MINOR(properties.apiVersion) < 1))
                continue;

            uint32_t deviceExtensionCount = 0;
            result = vkEnumerateDeviceExtensionProperties(device, nullptr, &deviceExtensionCount, nullptr);
            if (result != VK_SUCCESS)
                continue;

            std::vector<VkExtensionProperties> deviceExtensions(deviceExtensionCount);
            result = vkEnumerateDeviceExtensionProperties(device, nullptr, &deviceExtensionCount, deviceExtensions.data());
            if (result != VK_SUCCESS || !HasExtension(deviceExtensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME))
                continue;

            uint32_t queueCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, nullptr);
            std::vector<VkQueueFamilyProperties> queues(queueCount);
            vkGetPhysicalDeviceQueueFamilyProperties(device, &queueCount, queues.data());

            bool canPresent = false;
            for (uint32_t queueIndex = 0; queueIndex < queueCount; ++queueIndex)
            {
                VkBool32 supported = VK_FALSE;
                if (queues[queueIndex].queueCount > 0 && (queues[queueIndex].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 &&
                    vkGetPhysicalDeviceSurfaceSupportKHR(device, queueIndex, surface, &supported) == VK_SUCCESS && supported)
                {
                    canPresent = true;
                    break;
                }
            }
            if (!canPresent)
                continue;

            uint32_t formatCount = 0;
            uint32_t presentModeCount = 0;
            if (vkGetPhysicalDeviceSurfaceFormatsKHR(device, surface, &formatCount, nullptr) != VK_SUCCESS || formatCount == 0)
                continue;
            if (vkGetPhysicalDeviceSurfacePresentModesKHR(device, surface, &presentModeCount, nullptr) != VK_SUCCESS || presentModeCount == 0)
                continue;

            char message[256]{};
            std::snprintf(message, sizeof(message), "Vulkan surface check passed: %s (Vulkan %u.%u). Renderer is not integrated yet.",
                          properties.deviceName, VK_VERSION_MAJOR(properties.apiVersion), VK_VERSION_MINOR(properties.apiVersion));
            return message;
        }

        return "Vulkan 1.1 is available, but no device supports graphics presentation and swapchains for this surface.";
    }

private:
    static bool HasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name)
    {
        return std::any_of(extensions.begin(), extensions.end(), [name](const VkExtensionProperties& extension)
        {
            return std::string(extension.extensionName) == name;
        });
    }

    static std::string Error(const char* operation, VkResult result)
    {
        char message[160]{};
        std::snprintf(message, sizeof(message), "%s (Vulkan error %d).", operation, static_cast<int>(result));
        return message;
    }

    ANativeWindow* window = nullptr;
    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
};
}

extern "C" JNIEXPORT jstring JNICALL
Java_info_cemu_android_MainActivity_nativeValidateVulkanSurface(JNIEnv* env, jclass, jobject javaSurface)
{
    if (javaSurface == nullptr)
        return env->NewStringUTF("Android surface is not available yet.");

    VulkanProbe probe;
    const std::string result = probe.Run(env, javaSurface);
    return env->NewStringUTF(result.c_str());
}
