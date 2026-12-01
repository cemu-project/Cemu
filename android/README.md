# Cemu Android (development scaffold)

This isolated Android module leaves the existing Windows, Linux, and macOS build configuration unchanged.

## Current milestone

The app has a native Android screen, a Storage Access Framework file picker, and an ARM64 NDK library that checks whether the active Android surface can be presented by a Vulkan 1.1-capable GPU. The Vulkan probe creates and releases a Vulkan instance and Android surface, then checks physical-device API level, graphics/present queue support, swapchain support, and surface formats/present modes.

**This is not yet a playable emulator port.** The Cemu emulation core is not built for Android or connected to this app. No game rendering, swapchain renderer, lifecycle-aware emulation loop, touch/controller mapping, or Android audio backend is implemented. Selecting a game file does not launch or modify it.

## Build

Requirements: Android Studio with Android SDK Platform 35, Android NDK, CMake 3.22.1, Android Gradle Plugin 8.7.3, Gradle 8.9, and JDK 17.

From this directory, run:

```sh
gradle :app:assembleDebug
```

The debug APK targets ARM64-v8a and Android 8.0 (API 26) or newer. Install it on a Vulkan-capable Android device to run the surface/device probe. The first build may need internet access to download Gradle/Android plugin dependencies.

## Next steps

1. Establish an Android NDK build for reusable emulator/core targets without routing through desktop wxWidgets.
2. Implement renderer and swapchain creation/recreation around Android surface lifecycle and validate rendering on physical devices.
3. Port game-file loading, touch/controller input, and Android audio output.
4. Add CI builds and device/emulator tests before claiming a playable release.
