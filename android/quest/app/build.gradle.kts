import javax.inject.Inject
import org.gradle.api.DefaultTask
import org.gradle.api.file.DirectoryProperty
import org.gradle.api.file.FileSystemOperations
import org.gradle.api.tasks.InputDirectory
import org.gradle.api.tasks.OutputDirectory
import org.gradle.api.tasks.PathSensitive
import org.gradle.api.tasks.PathSensitivity
import org.gradle.api.tasks.TaskAction

plugins {
    id("com.android.application")
}

// CMake owns native staging. This task owns only the verified copy consumed by
// AGP, giving generated assets an actual producer and an implicit merge dependency.
abstract class PrepareQuestPackageAssets @Inject constructor(
    private val files: FileSystemOperations
) : DefaultTask() {
    @get:InputDirectory
    @get:PathSensitive(PathSensitivity.RELATIVE)
    abstract val nativeStage: DirectoryProperty

    @get:OutputDirectory
    abstract val outputDirectory: DirectoryProperty

    @TaskAction
    fun prepare() {
        val manifest = nativeStage.file("runtime/manifest.txt").get().asFile
        check(manifest.isFile && manifest.length() > 0L) {
            "Quest runtime manifest is missing or empty at ${manifest.path}; rebuild the native stage."
        }
        files.sync {
            from(nativeStage)
            into(outputDirectory)
        }
    }
}

// This application has build types but no product flavors. Keep the CMake
// stage and Gradle asset source paired for each build type.
val questBuildTypes = listOf("debug", "release", "automation", "profile")

android {
    namespace = "io.metadojo.xr"
    compileSdk = 37
    ndkVersion = "30.0.16248370"

    defaultConfig {
        applicationId = "io.metadojo.xr"
        minSdk = 29
        targetSdk = 32
        versionCode = 1
        versionName = "0.1.0"

        ndk {
            abiFilters += "arm64-v8a"
        }

        externalNativeBuild {
            cmake {
                // Build the app and its dependencies, not unrelated desktop executables.
                targets += "mdojoxr_quest"
                cppFlags += listOf("-std=c++23")
                // Explicit opt-in; existing packaged baselines retain their composition.
                arguments += "-DMGFX_ENABLE_PROC2A=" +
                    if (providers.gradleProperty("procedural2A").orNull == "true") "ON" else "OFF"
                // Explicit independent candidate; OFF values also clear a
                // previously configured opt-in when reusing a Gradle build tree.

                val proc2aExperimental = providers.gradleProperty("procedural2AExperimental").orNull == "true"
                for (feature in listOf("MYCELIUM", "CELLS", "REACTION_DIFFUSION", "FOREST", "STARFIELD")) {
                    arguments += "-DMGFX_PROC2A_" + feature + "=" + if (proc2aExperimental) "ON" else "OFF"
                }
            }
        }
    }

    buildTypes {
        create("automation") {
            initWith(getByName("release"))
            applicationIdSuffix = ".automation"
            isDebuggable = true // run-as exports only this isolated diagnostic package.
            isJniDebuggable = false
            signingConfig = signingConfigs.getByName("debug")
            matchingFallbacks += listOf("release")
            externalNativeBuild { cmake { arguments += "-DCMAKE_BUILD_TYPE=RelWithDebInfo" } }
        }
        debug {
            isJniDebuggable = true
        }
        release {
            isMinifyEnabled = false
        }
        create("profile") {
            initWith(getByName("release"))
            // Measure optimized native work without Android/JNI debugger mode.
            // Offline symbols remain available for native crash diagnosis.
            isDebuggable = false
            isJniDebuggable = false
            isProfileable = true
            signingConfig = signingConfigs.getByName("debug")
            matchingFallbacks += listOf("release")
            ndk.debugSymbolLevel = "FULL"
            externalNativeBuild {
                cmake {
                    arguments += "-DCMAKE_BUILD_TYPE=RelWithDebInfo"
                }
            }
        }
    }

    externalNativeBuild {
        cmake {
            path = file("../../../CMakeLists.txt")
            version = "3.31.6"
        }
    }

    // The Khronos Android loader AAR exports OpenXR::openxr_loader through
    // Prefab, so the same find_package(OpenXR) contract works in mGFX CMake.
    buildFeatures {
        prefab = true
    }

    sourceSets {
        for (buildType in questBuildTypes) {
            val stage = layout.buildDirectory.dir("generated/runtime-assets/$buildType")
            buildTypes.getByName(buildType).externalNativeBuild.cmake.arguments +=
                "-DMDOJO_ANDROID_ASSET_STAGE_DIR=" + stage.get().asFile.absolutePath
        }
        // Explicit development launch policy: allow a live app to open while
        // Touch controllers sleep. This reuses the diagnostic manifest only;
        // controller tracking and gameplay safety still belong to native code.
        if (providers.gradleProperty("controllerOptionalLaunch").orNull == "true") {
            for (variant in listOf("debug", "profile")) {
                getByName(variant) {
                    manifest.srcFile("src/automation/AndroidManifest.xml")
                }
            }
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }
}

dependencies {
    // Version matches the documented baseline and the retained profile APK's
    // dependency metadata. Prefab exposes OpenXR::openxr_loader to CMake.
    implementation("org.khronos.openxr:openxr_loader_for_android:1.1.63")
}

// CMake's per-build-type stage stays independent from AGP's generated source.
// Assets merge gets its dependency from the typed producer rather than from a
// matching merge-task name; deleting a package copy makes Gradle regenerate it.
androidComponents {
    onVariants(selector().all()) { variant ->
        val buildType = requireNotNull(variant.buildType)
        check(buildType in questBuildTypes) { "Unsupported Quest build type: $buildType" }
        val suffix = variant.name.replaceFirstChar { it.uppercase() }
        val producer = tasks.register<PrepareQuestPackageAssets>("prepare${suffix}QuestPackageAssets") {
            nativeStage.set(layout.buildDirectory.dir("generated/runtime-assets/$buildType"))
            outputDirectory.set(layout.buildDirectory.dir("generated/package-assets/${variant.name}"))
            dependsOn("externalNativeBuild$suffix")
        }
        variant.sources.assets?.addGeneratedSourceDirectory(producer, PrepareQuestPackageAssets::outputDirectory)
    }
}
