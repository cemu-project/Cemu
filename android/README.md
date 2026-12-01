# Cemu Android

This branch contains an isolated Android ARM64 frontend. The existing desktop CMake targets remain separate.

## Current milestone

- Storage Access Framework game-file selection.
- ARM64-v8a NDK build target.
- Android native-window lifecycle.
- Vulkan 1.1 instance, Android surface, physical-device, queue, swapchain, render pass, framebuffer, semaphore, fence, and command-buffer setup.
- Continuous frame loop that presents a clear background until the emulator core is integrated.
- Surface loss/recreation and native teardown.

**Not playable yet.** The Cemu emulation core is not connected, and no game launch, touch/controller input, or Android audio backend exists in this commit.

## Requirements

- Android SDK 35
- Android NDK
- CMake 3.22.1
- Gradle 8.9
- JDK 17
- ARM64 Android device with Vulkan 1.1

## Build

From `android/`:

```sh
gradle :app:assembleDebug
```

Output: `android/app/build/outputs/apk/debug/app-debug.apk`.
