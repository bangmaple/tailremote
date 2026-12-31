plugins { id("com.android.application") }

android {
    namespace = "io.github.bangmaple.tailremote"
    compileSdk = 36
    buildToolsVersion = "37.0.0"
    defaultConfig {
        applicationId = "io.github.bangmaple.tailremote"
        minSdk = 29
        targetSdk = 36
        versionCode = 6
        versionName = "2.5.1"
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}

dependencies {
    testImplementation("junit:junit:4.13.2")
    // The android.jar of unit tests has only empty JSON classes.
    testImplementation("org.json:json:20250517")
}
