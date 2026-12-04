plugins {
    id("com.android.application")
}

android {
    namespace = "com.paitune.companion"
    compileSdk = 36

    defaultConfig {
        applicationId = "com.paitune.companion"
        minSdk = 26
        targetSdk = 36
        versionCode = 1
        versionName = "0.1.0"
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

dependencies {
    // Pure Android SDK: zero external dependencies for fast offline build
}
