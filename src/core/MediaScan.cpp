#include "MediaScan.hpp"
#include <Geode/Geode.hpp>

#ifdef GEODE_IS_ANDROID
#include <Geode/cocos/platform/android/jni/JniHelper.h>
#endif

namespace rec {

#ifdef GEODE_IS_ANDROID

namespace {
    bool clearException(JNIEnv* env) {
        if (!env || !env->ExceptionCheck()) return false;
        env->ExceptionClear();
        return true;
    }

    jobjectArray stringArray(JNIEnv* env, jclass stringClass, char const* value) {
        jstring s = env->NewStringUTF(value);
        jobjectArray arr = env->NewObjectArray(1, stringClass, s);
        env->DeleteLocalRef(s);
        return arr;
    }
}

void scanMedia(std::filesystem::path const& file) {
    using namespace cocos2d;

    JniMethodInfo ctxMethod{};
    if (!JniHelper::getStaticMethodInfo(ctxMethod, "org/cocos2dx/lib/Cocos2dxActivity", "getContext", "()Landroid/content/Context;")) {
        clearException(ctxMethod.env);
        geode::log::warn("Media scan skipped, no Android context");
        return;
    }
    JNIEnv* env = ctxMethod.env;
    jobject context = env->CallStaticObjectMethod(ctxMethod.classID, ctxMethod.methodID);
    env->DeleteLocalRef(ctxMethod.classID);
    if (clearException(env) || !context) {
        geode::log::warn("Media scan skipped, no Android context");
        return;
    }

    JniMethodInfo scanMethod{};
    bool found = JniHelper::getStaticMethodInfo(
        scanMethod,
        "android/media/MediaScannerConnection",
        "scanFile",
        "(Landroid/content/Context;[Ljava/lang/String;[Ljava/lang/String;Landroid/media/MediaScannerConnection$OnScanCompletedListener;)V"
    );
    if (!found) {
        clearException(env);
        env->DeleteLocalRef(context);
        geode::log::warn("Media scan skipped, MediaScannerConnection unavailable");
        return;
    }

    jclass stringClass = env->FindClass("java/lang/String");
    jobjectArray paths = stringArray(env, stringClass, file.string().c_str());
    jobjectArray mimes = stringArray(env, stringClass, "video/mp4");
    env->CallStaticVoidMethod(scanMethod.classID, scanMethod.methodID, context, paths, mimes, nullptr);
    if (clearException(env)) geode::log::warn("Media scan failed for {}", file.string());

    env->DeleteLocalRef(paths);
    env->DeleteLocalRef(mimes);
    env->DeleteLocalRef(stringClass);
    env->DeleteLocalRef(scanMethod.classID);
    env->DeleteLocalRef(context);
}

#else

void scanMedia(std::filesystem::path const&) {}

#endif

}
