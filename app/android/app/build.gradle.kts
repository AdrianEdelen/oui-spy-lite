// The release key (app/tool/release_env.sh) never enters this build's configuration: a debug build
// and an IDE sync read no secret. On the build Mac, where the release keystore is, a release APK
// is signed again once it is packaged (tool/sign_apk.sh, its password from the Keychain then): v3,
// the release key, with the rotation proof from the debug key, so any release build from here
// installs over a debug-signed app as well as a released one, and none ever needs an uninstall
// (which wipes the app's data, the wardrive database with it). Elsewhere (CI, another computer)
// release builds are signed with the debug key, as before.
val releaseKeystore = File(System.getenv("OUISPY_RELEASE_DIR") ?: "${System.getProperty("user.home")}/.config/ouispy/release", "android-release.p12")

plugins {
    id("com.android.application")
    id("kotlin-android")
    // The Flutter Gradle Plugin must be applied after the Android and Kotlin Gradle plugins.
    id("dev.flutter.flutter-gradle-plugin")
}

val ciNdkVersion = System.getenv("ANDROID_NDK_VERSION")?.trim()?.takeIf { it.isNotEmpty() }
val ciCmakeVersion = System.getenv("ANDROID_CMAKE_VERSION")?.trim()?.takeIf { it.isNotEmpty() }

android {
    namespace = "com.colonelpanic.ouispy.ouispy_mesh"
    compileSdk = 36
    if (ciNdkVersion != null) {
        ndkVersion = ciNdkVersion
    }

    compileOptions {
        // flutter_local_notifications uses java.time
        isCoreLibraryDesugaringEnabled = true
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    val appChannel = (System.getenv("APP_CHANNEL") ?: (project.findProperty("appChannel") as String?) ?: "stable").trim().lowercase()
    val isExperimental = appChannel == "experimental"
    val isRc = appChannel == "rc"
    val appVersionCode = System.getenv("APP_VERSION_CODE")?.toIntOrNull()
    val appVersionName = System.getenv("APP_VERSION_NAME")?.trim()?.takeIf { it.isNotEmpty() }
    val expVersionCode = System.getenv("EXPERIMENTAL_VERSION_CODE")?.toIntOrNull()
    val expVersionName = System.getenv("EXPERIMENTAL_VERSION_NAME")?.trim()?.takeIf { it.isNotEmpty() }

    defaultConfig {
        applicationId = when {
            isExperimental -> "com.ouispy.lite.experimental"
            isRc -> "com.ouispy.lite.rc"
            else -> "com.ouispy.lite"
        }
        // Android 9 and newer
        minSdk = 28
        targetSdk = 35
        versionCode = when {
            isExperimental && expVersionCode != null -> expVersionCode
            !isExperimental && appVersionCode != null -> appVersionCode
            else -> flutter.versionCode
        }
        versionName = when {
            isExperimental && expVersionName != null -> expVersionName
            !isExperimental && appVersionName != null -> appVersionName
            else -> flutter.versionName
        }
    }

    // Android Auto: the whole app on the car's own screen (AutoWhole.kt), or with OUISPY_CAR_LISTS=1 the map behind Google's
    // own lists, the form a store's review could let through
    val carLists = System.getenv("OUISPY_CAR_LISTS") == "1"
    defaultConfig.manifestPlaceholders["appLabel"] = when {
        isExperimental -> "OUI-SPY Lite Experimental"
        isRc -> "OUI-SPY Lite RC"
        else -> "OUI-SPY Lite"
    }
    defaultConfig.manifestPlaceholders["carCategory"] = if (carLists) "POI" else "NAVIGATION"
    defaultConfig.manifestPlaceholders["carWhole"] = "${!carLists}"

    if (isExperimental) {
        if (file("src/experimental/AndroidManifest.xml").exists()) {
            sourceSets.getByName("release").manifest.srcFile("src/experimental/AndroidManifest.xml")
            sourceSets.getByName("debug").manifest.srcFile("src/experimental/AndroidManifest.xml")
        }
        if (file("src/experimental/res").exists()) {
            sourceSets.getByName("release").res.srcDir("src/experimental/res")
            sourceSets.getByName("debug").res.srcDir("src/experimental/res")
        }
    }
    if (isRc && file("src/rc/res").exists()) {
        sourceSets.getByName("release").res.srcDir("src/rc/res")
        sourceSets.getByName("debug").res.srcDir("src/rc/res")
    }

    val ksPath = System.getenv("KEYSTORE_PATH")
    val ksPass = System.getenv("KEYSTORE_PASSWORD")
    val kAlias = System.getenv("KEY_ALIAS")
    val kPass = System.getenv("KEY_PASSWORD")
    val hasReleaseKey = !ksPath.isNullOrBlank() && !ksPass.isNullOrBlank() && !kAlias.isNullOrBlank() && !kPass.isNullOrBlank() && file(ksPath).exists()

    signingConfigs {
        if (hasReleaseKey) {
            create("release") {
                storeFile = file(ksPath!!)
                storePassword = ksPass
                keyAlias = kAlias
                keyPassword = kPass
            }
        }
    }

    buildTypes {
        release {
            // Use the dedicated release keystore when configured (e.g. CI secrets); fall back to debug for local dev builds.
            signingConfig = if (hasReleaseKey) signingConfigs.getByName("release") else signingConfigs.getByName("debug")
        }
    }
}

if (ciNdkVersion != null || ciCmakeVersion != null) {
    val appProject = project
    rootProject.subprojects {
        if (this != appProject) {
            plugins.withId("com.android.library") {
                extensions.findByType(com.android.build.api.variant.LibraryAndroidComponentsExtension::class.java)
                    ?.finalizeDsl { ext ->
                        if (ciNdkVersion != null) {
                            ext.ndkVersion = ciNdkVersion
                        }
                        if (ciCmakeVersion != null && ext.externalNativeBuild.cmake.path != null) {
                            ext.externalNativeBuild.cmake.version = ciCmakeVersion
                        }
                    }
            }
        }
    }
}

kotlin {
    compilerOptions {
        jvmTarget = org.jetbrains.kotlin.gradle.dsl.JvmTarget.JVM_17
    }
}

flutter {
    source = "../.."
}

// a release APK signed as a release is, on the build Mac (the file's first lines)
if (releaseKeystore.exists()) {
    tasks.matching { it.name == "packageRelease" }.configureEach {
        doLast {
            val sign = file("../../tool/sign_apk.sh").absolutePath
            layout.buildDirectory.dir("outputs/apk/release").get().asFile.listFiles { f -> f.name.endsWith(".apk") }?.forEach { apk ->
                val p = ProcessBuilder("bash", sign, apk.absolutePath, apk.absolutePath).inheritIO().start()
                if (p.waitFor() != 0) throw GradleException("tool/sign_apk.sh failed on ${apk.name}")
            }
        }
    }
}

dependencies {
    coreLibraryDesugaring("com.android.tools:desugar_jdk_libs:2.1.4")
    // RxJava's global error handler (OuiSpyApp.kt): the Bluetooth plugin's RxJava 2, the same release line
    implementation("io.reactivex.rxjava2:rxjava:2.2.21")
    // Google's library for an app on a car's screen through Android Auto (AutoService.kt)
    implementation("androidx.car.app:app:1.7.0")
}
