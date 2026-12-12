#include "MediaScan.hpp"
#include <Geode/Geode.hpp>

#ifdef GEODE_IS_ANDROID
#include <Geode/cocos/platform/android/jni/JniHelper.h>
#endif

namespace rec {

#ifdef GEODE_IS_ANDROID

namespace {
    bool clearException(JNIEnv* env) {
        if (!env->ExceptionCheck()) return false;
        env->ExceptionClear();
        return true;
    }

    JNIEnv* currentEnv(bool& attached) {
        attached = false;
        auto vm = cocos2d::JniHelper::getJavaVM();
        JNIEnv* env = nullptr;
        if (!vm) return nullptr;
        jint status = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (status == JNI_EDETACHED && vm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
            attached = true;
            return env;
        }
        return status == JNI_OK ? env : nullptr;
    }

    jclass findClass(JNIEnv* env, char const* name) {
        jclass cls = env->FindClass(name);
        if (clearException(env)) return nullptr;
        return cls;
    }

    jmethodID staticMethod(JNIEnv* env, jclass cls, char const* name, char const* signature) {
        jmethodID id = env->GetStaticMethodID(cls, name, signature);
        if (clearException(env)) return nullptr;
        return id;
    }

    jobject applicationContext(JNIEnv* env) {
        jclass thread = findClass(env, "android/app/ActivityThread");
        if (!thread) return nullptr;
        jmethodID current = staticMethod(env, thread, "currentApplication", "()Landroid/app/Application;");
        jobject app = current ? env->CallStaticObjectMethod(thread, current) : nullptr;
        if (clearException(env)) app = nullptr;
        env->DeleteLocalRef(thread);
        return app;
    }

    jobjectArray stringArray(JNIEnv* env, jclass stringClass, char const* value) {
        jstring s = env->NewStringUTF(value);
        jobjectArray arr = env->NewObjectArray(1, stringClass, s);
        env->DeleteLocalRef(s);
        return arr;
    }
}

void scanMedia(std::filesystem::path const& file) {
    bool attached = false;
    JNIEnv* env = currentEnv(attached);
    if (!env) {
        geode::log::warn("Media scan skipped, no JNI environment");
        return;
    }

    jobject context = applicationContext(env);
    jclass scanner = findClass(env, "android/media/MediaScannerConnection");
    jclass stringClass = findClass(env, "java/lang/String");
    jmethodID scan = scanner ? staticMethod(
        env, scanner, "scanFile",
        "(Landroid/content/Context;[Ljava/lang/String;[Ljava/lang/String;Landroid/media/MediaScannerConnection$OnScanCompletedListener;)V"
    ) : nullptr;

    if (context && stringClass && scan) {
        jobjectArray paths = stringArray(env, stringClass, file.string().c_str());
        jobjectArray mimes = stringArray(env, stringClass, "video/mp4");
        env->CallStaticVoidMethod(scanner, scan, context, paths, mimes, static_cast<jobject>(nullptr));
        if (clearException(env)) geode::log::warn("Media scan failed for {}", file.string());
        env->DeleteLocalRef(paths);
        env->DeleteLocalRef(mimes);
    } else {
        geode::log::warn("Media scan skipped, context {} scanner {}", context != nullptr, scan != nullptr);
    }

    env->DeleteLocalRef(context);
    env->DeleteLocalRef(scanner);
    env->DeleteLocalRef(stringClass);
    if (attached) cocos2d::JniHelper::getJavaVM()->DetachCurrentThread();
}

#else

void scanMedia(std::filesystem::path const&) {}

#endif

}
