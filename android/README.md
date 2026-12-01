# Cemu Android

This branch contains an isolated Android ARM64 frontend. The existing desktop CMake targets remain separate.

## Current milestone

- Storage Access Framework game-file selection with persisted URI permissions where supported.
- ARM64-v8a NDK build target.
- Android native-window lifecycle with full Vulkan teardown/recreation for new Android surfaces.
- Vulkan 1.1 device/graphics-present queue selection, capability-aware swapchain creation, framebuffer setup, frame synchronization, and checked initialization errors.
- Continuous frame loop that presents a clear background as a native Vulkan lifecycle smoke test.

**Not playable yet.** The Cemu emulation core, Cemu's GX2 renderer, game-file mounting/loading, Android input, and Android audio are not integrated. The native Vulkan code here is only a surface/swapchain smoke test; it does not render Cemu frames or launch games.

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
