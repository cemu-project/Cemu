# Cemu Android (development scaffold)

This directory is an isolated Android application module. It does not change the existing Windows, Linux, or macOS build configuration.

## Current milestone

The app provides a minimal native Android screen and uses Android's Storage Access Framework to select a document without requesting broad storage access. It remembers the selected URI when the document provider grants persistent access.

**This is not yet an Android port of the emulator:** the Cemu emulation core, graphics surface/render loop, lifecycle coordination, controller/touch mapping, and audio backend are not integrated. Selecting a file will not start a game. No APK should be presented as a playable Cemu build at this stage.

## Build

Requirements: Android Studio with Android SDK Platform 35, Android Gradle Plugin 8.7.3, Gradle 8.9, and JDK 17.

From this directory, run:

```sh
gradle :app:assembleDebug
```

Install the resulting `app/build/outputs/apk/debug/app-debug.apk` on an Android 8.0 (API 26) or newer device or emulator. The first build may require internet access to download Gradle/Android plugin dependencies.

## Next engineering steps

1. Establish an Android NDK build for the reusable emulator/core targets without routing through the desktop wxWidgets entry point.
2. Add Android lifecycle and `ANativeWindow`/Vulkan Android-surface integration, with explicit surface-loss and resume handling.
3. Port the UI/file workflow, touch and game-controller input, and Android audio output.
4. Add CI builds and device/emulator tests before claiming a playable release.
