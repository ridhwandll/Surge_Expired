// Copyright (c) - SurgeTechnologies - All rights reserved
#ifdef SURGE_PLATFORM_ANDROID
#include "Surge/Network/HttpBackend.hpp"
#include "Surge/Platform/Android/AndroidApp.hpp"
#include "Surge/Core/Logger/Logger.hpp"
#include <jni.h>

// Java's HttpsURLConnection (SurgeHttp.java) called from the NetWorker thread: system TLS and certificates, nothing bundled.
// The worker attaches itself to the JVM on its first request and detaches when it exits
namespace Surge::HttpBackend
{
    static JNIEnv* sEnv = nullptr; // Worker thread only
    static jclass sHttpClass = nullptr;
    static jmethodID sRequestMethod = nullptr;
    static jfieldID sStatusField = nullptr;
    static jfieldID sBodyField = nullptr;
    static jfieldID sErrorField = nullptr;

    static bool ClearException(JNIEnv* env)
    {
        if(!env->ExceptionCheck())
            return false;
        env->ExceptionClear();
        return true;
    }

    // FindClass on a native thread only sees system classes: the app's classes come from the activity's ClassLoader
    static jclass LoadAppClass(JNIEnv* env, jobject activity, const char* name)
    {
        jclass activityClass = env->GetObjectClass(activity);
        jmethodID getClassLoader = env->GetMethodID(activityClass, "getClassLoader", "()Ljava/lang/ClassLoader;");
        jobject loader = env->CallObjectMethod(activity, getClassLoader);
        jclass loaderClass = env->FindClass("java/lang/ClassLoader");
        jmethodID loadClass = env->GetMethodID(loaderClass, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
        jstring className = env->NewStringUTF(name);
        jclass result = static_cast<jclass>(env->CallObjectMethod(loader, loadClass, className));
        if(ClearException(env))
            return nullptr;
        return result;
    }

    static bool Attach()
    {
        if(sEnv)
            return true;

        android_app* app = Android::GAndroidApp;
        if(!app || !app->activity)
            return false;

        JNIEnv* env = nullptr;
        if(app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK)
            return false;
        sEnv = env;

        if(sHttpClass)
            return true;

        env->PushLocalFrame(16);
        jclass http = LoadAppClass(env, app->activity->javaGameActivity, "com.surgetechnologies.surgeplayer.SurgeHttp");
        jclass result = LoadAppClass(env, app->activity->javaGameActivity, "com.surgetechnologies.surgeplayer.SurgeHttp$Result");
        if(http && result)
        {
            sRequestMethod = env->GetStaticMethodID(http, "request", "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[BII)Lcom/surgetechnologies/surgeplayer/SurgeHttp$Result;");
            sStatusField = env->GetFieldID(result, "status", "I");
            sBodyField = env->GetFieldID(result, "body", "[B");
            sErrorField = env->GetFieldID(result, "error", "Ljava/lang/String;");
            if(!ClearException(env) && sRequestMethod && sStatusField && sBodyField && sErrorField)
                sHttpClass = static_cast<jclass>(env->NewGlobalRef(http));
        }
        env->PopLocalFrame(nullptr);

        if(!sHttpClass)
            Log<Severity::Error>("[Network] SurgeHttp.java not found in the APK (R8 stripped it, or an older Android project)");
        return sHttpClass != nullptr;
    }

    void Perform(const HttpRequest& request, HttpResponse& response)
    {
        if(!Attach() || !sHttpClass)
        {
            response.Error = "network";
            return;
        }

        JNIEnv* env = sEnv;
        env->PushLocalFrame(32); // The worker stays attached, so every local reference must be popped here
        jstring method = env->NewStringUTF(HttpMethodToString(request.Method));
        jstring url = env->NewStringUTF(request.Url.c_str());

        jclass stringClass = env->FindClass("java/lang/String");
        jobjectArray headers = env->NewObjectArray(static_cast<jsize>(request.Headers.size() * 2), stringClass, nullptr);
        for(size_t i = 0; i < request.Headers.size(); i++)
        {
            env->SetObjectArrayElement(headers, static_cast<jsize>(i * 2), env->NewStringUTF(request.Headers[i].first.c_str()));
            env->SetObjectArrayElement(headers, static_cast<jsize>(i * 2 + 1), env->NewStringUTF(request.Headers[i].second.c_str()));
        }

        jbyteArray body = env->NewByteArray(static_cast<jsize>(request.Body.size()));
        if(!request.Body.empty())
            env->SetByteArrayRegion(body, 0, static_cast<jsize>(request.Body.size()), reinterpret_cast<const jbyte*>(request.Body.data()));

        jobject result = env->CallStaticObjectMethod(sHttpClass, sRequestMethod, method, url, headers, body,
                                                     static_cast<jint>(request.TimeoutMs), static_cast<jint>(request.MaxResponseBytes));
        if(ClearException(env) || !result)
        {
            response.Error = "network";
            env->PopLocalFrame(nullptr);
            return;
        }

        response.Status = env->GetIntField(result, sStatusField);

        jbyteArray responseBody = static_cast<jbyteArray>(env->GetObjectField(result, sBodyField));
        if(responseBody)
        {
            const jsize size = env->GetArrayLength(responseBody);
            response.Body.resize(static_cast<size_t>(size));
            env->GetByteArrayRegion(responseBody, 0, size, reinterpret_cast<jbyte*>(response.Body.data()));
        }

        jstring error = static_cast<jstring>(env->GetObjectField(result, sErrorField));
        if(error)
        {
            const char* chars = env->GetStringUTFChars(error, nullptr);
            response.Error = chars ? chars : "network";
            env->ReleaseStringUTFChars(error, chars);
        }

        env->PopLocalFrame(nullptr);
    }

    void OnWorkerThreadExit()
    {
        if(!sEnv)
            return;

        android_app* app = Android::GAndroidApp;
        if(app && app->activity)
            app->activity->vm->DetachCurrentThread();
        sEnv = nullptr;
    }

} // namespace Surge::HttpBackend
#endif