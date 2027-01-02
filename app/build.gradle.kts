plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "org.emu386.app"
    compileSdk = 36
    buildToolsVersion = "35.0.0"
    ndkVersion = "28.2.13676358"

    defaultConfig {
        applicationId = "org.emu386.app"
        minSdk = 29
        targetSdk = 36
        versionCode = 13
        versionName = "0.13"
        ndk { abiFilters += "arm64-v8a" }
        externalNativeBuild {
            cmake {
                // Speed is what we measure, so native code is optimized in debug builds too.
                arguments += listOf("-DCMAKE_BUILD_TYPE=Release", "-DANDROID_STL=c++_static")
                targets += "emu386"
            }
        }
    }
    externalNativeBuild {
        cmake {
            path = file("../CMakeLists.txt")
            version = "3.31.6"
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

// Files that go into the app: the firmware, and the FreeDOS system if it has been made (tools/make_freedos_image.sh).
val packFirmware by tasks.registering(Sync::class) {
    from("../firmware") { include("*.bin", "COPYING*") }
    into(layout.buildDirectory.dir("packed/firmware"))
}
val packFreedos by tasks.registering(Zip::class) {
    from("../images/freedos") { include("machine.json", "disk.img") }
    archiveFileName = "freedos.zip"
    destinationDirectory = layout.buildDirectory.dir("packed")
    isReproducibleFileOrder = true
    isPreserveFileTimestamps = false
}
android.sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("packed"))
tasks.named("preBuild") { dependsOn(packFirmware, packFreedos) }

kotlin { compilerOptions { jvmTarget.set(org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17) } }
