import org.jetbrains.kotlin.gradle.dsl.JvmTarget
import java.util.Properties

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

// Made by scripts/build-android.sh and not in git. Android only installs an
// update that is signed with the same key.
val signing = Properties().apply {
    val file = rootProject.file("signing.properties")
    if (file.exists()) file.inputStream().use { load(it) }
}

android {
    namespace = "kr.thuthi.browser"
    compileSdk = 36
    buildToolsVersion = "36.0.0"

    defaultConfig {
        applicationId = "kr.thuthi.browser"
        minSdk = 29
        targetSdk = 36
        versionCode = (System.currentTimeMillis() / 1000L).toInt()
        versionName = "0.2.0"
    }

    if (signing.isNotEmpty()) {
        signingConfigs.create("own") {
            storeFile = rootProject.file("signing.keystore")
            storePassword = signing.getProperty("password")
            keyAlias = "thuthi-browser"
            keyPassword = signing.getProperty("password")
        }
    }
    buildTypes {
        release {
            signingConfig = signingConfigs.findByName("own")
            isMinifyEnabled = false
        }
        debug { applicationIdSuffix = ".debug" }
    }
    splits.abi {
        isEnable = true
        reset()
        include("arm64-v8a", "x86_64")
        isUniversalApk = false
    }

    // The pages and the page script are the ones of the desktop browser.
    sourceSets["main"].assets.srcDirs("../../ui/chrome", "../../ui/page", "../../ui/mobile")
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures.buildConfig = true
    packaging.resources.excludes += "/META-INF/{AL2.0,LGPL2.1}"
}

kotlin.compilerOptions.jvmTarget.set(JvmTarget.JVM_17)

dependencies {
    implementation("androidx.core:core-ktx:1.17.0")
    implementation("androidx.activity:activity-ktx:1.12.2")
    implementation("androidx.webkit:webkit:1.14.0")
    // Argon2id and XChaCha20-Poly1305 for the vault, as on the desktop.
    implementation("com.goterl:lazysodium-android:5.2.0@aar")
    implementation("net.java.dev.jna:jna:5.18.1@aar")
    // Translates on the phone; the Translator of Chromium is not in WebView.
    implementation("com.google.mlkit:translate:17.0.3")
    // Reads the QR code that links the phone to the desktop browser. The camera is
    // Google Play services' then; the app does not ask for it.
    implementation("com.google.android.gms:play-services-code-scanner:16.1.0")
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.json:json:20250107")
}
