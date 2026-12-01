plugins {
    id("com.android.application")
}

android {
    namespace = "info.cemu.android"
    compileSdk = 35

    defaultConfig {
        applicationId = "info.cemu.android"
        minSdk = 26
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0-dev"
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    // The initial Android shell is Java-only. Restricting packaged ABIs is deferred
    // until the emulator's native dependencies are ported and built for Android.
}
