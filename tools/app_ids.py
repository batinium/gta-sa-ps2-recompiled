"""The mobile app's identity, in one place for the tools: the Android application id, the iOS bundle id prefix and the
file names of the packages. Gradle gets the application id from tools/android.py (-PsaAppId); the Java package
(android/app/build.gradle namespace, the sources, src/android/*.h) is a separate thing and is not read from here."""
ANDROID_APP_ID = "io.github.batinium.sarecomp"
IOS_BUNDLE_PREFIX = "io.github.batinium.sarecomp"   # + ".<your team id>" (tools/ios.py)
APK_DEBUG = "GTASARecompiled-debug.apk"
APK_RELEASE = "GTASARecompiled-release.apk"
AAB_RELEASE = "GTASARecompiled-release.aab"
PACK_NAME = "GTASARecompiled-pack.sapack"
