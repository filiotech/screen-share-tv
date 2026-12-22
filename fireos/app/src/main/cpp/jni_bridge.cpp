// SPDX-License-Identifier: GPL-3.0-or-later
//
// JNI glue between the Kotlin app (com.filiotech.screenshare.NativeBridge)
// and the native receiver.
//
// UxPlay calls back on its own pthreads. Those threads are attached to the
// JVM on first use and detached automatically when they exit. Every up-call
// runs inside a local reference frame, because attached native threads never
// return to Java and would otherwise leak local references.
//
// Text crosses the boundary as UTF-8 byte arrays rather than JNI strings:
// JNI uses "modified UTF-8", which mangles characters outside the Basic
// Multilingual Plane, such as emoji in an iPhone's name.

#include <jni.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <pthread.h>

#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "receiver.h"

namespace {

constexpr const char *kTag = "MirrorReceiver";
constexpr const char *kBridgeClass = "com/filiotech/screenshare/NativeBridge";
constexpr size_t kAudioBufferSize = 64 * 1024;

JavaVM *g_vm = nullptr;
pthread_key_t g_detachKey;
jclass g_bridgeClass = nullptr;

struct Methods {
    jmethodID registerService;
    jmethodID unregisterService;
    jmethodID onConnectionCount;
    jmethodID onClient;
    jmethodID onMirroring;
    jmethodID onVideoSize;
    jmethodID onVideoStats;
    jmethodID onAudioFormat;
    jmethodID onAudioFrame;
    jmethodID onAudioFlush;
    jmethodID onVolume;
} g_methods{};

std::mutex g_audioMutex;
unsigned char g_audioStorage[kAudioBufferSize];
jobject g_audioBuffer = nullptr;  // global ref to a direct ByteBuffer over g_audioStorage

std::mutex g_lifecycleMutex;

void detachThread(void *) {
    if (g_vm) {
        g_vm->DetachCurrentThread();
    }
}

JNIEnv *attachedEnv() {
    JNIEnv *env = nullptr;
    if (g_vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) == JNI_OK) {
        return env;
    }
    JavaVMAttachArgs args{JNI_VERSION_1_6, "mirror-native", nullptr};
    if (g_vm->AttachCurrentThreadAsDaemon(&env, &args) != JNI_OK) {
        __android_log_write(ANDROID_LOG_ERROR, kTag, "Could not attach a native thread to the JVM");
        return nullptr;
    }
    pthread_setspecific(g_detachKey, env);  // detachThread runs when the thread exits
    return env;
}

jbyteArray toBytes(JNIEnv *env, const void *data, size_t length) {
    jbyteArray array = env->NewByteArray(static_cast<jsize>(length));
    if (array && length > 0) {
        env->SetByteArrayRegion(array, 0, static_cast<jsize>(length), static_cast<const jbyte *>(data));
    }
    return array;
}

jbyteArray toBytes(JNIEnv *env, const char *text) {
    return toBytes(env, text ? text : "", text ? std::strlen(text) : 0);
}

void clearException(JNIEnv *env) {
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    }
}

// Runs an up-call inside its own local reference frame.
template <typename Fn>
void upcall(Fn &&fn) {
    JNIEnv *env = attachedEnv();
    if (!env || !g_bridgeClass) {
        return;
    }
    clearException(env);
    if (env->PushLocalFrame(16) != JNI_OK) {
        clearException(env);
        return;
    }
    fn(env);
    clearException(env);
    env->PopLocalFrame(nullptr);
}

class JniListener final : public ReceiverListener {
public:
    int registerService(int service, const char *instanceName, const char *serviceType,
                        unsigned short port, const unsigned char *txt, int txtLength) override {
        jboolean accepted = JNI_FALSE;
        upcall([&](JNIEnv *env) {
            accepted = env->CallStaticBooleanMethod(
                g_bridgeClass, g_methods.registerService, service, toBytes(env, instanceName),
                toBytes(env, serviceType), static_cast<jint>(port),
                toBytes(env, txt, static_cast<size_t>(txtLength)));
        });
        return accepted ? 0 : -1;
    }

    void unregisterService(int service) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.unregisterService, service);
        });
    }

    void onConnectionCount(int count) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onConnectionCount, count);
        });
    }

    void onClient(const char *name, const char *model, const char *deviceId) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onClient, toBytes(env, name),
                                      toBytes(env, model), toBytes(env, deviceId));
        });
    }

    void onMirroring(bool active) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onMirroring, static_cast<jboolean>(active));
        });
    }

    void onVideoSize(int width, int height) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onVideoSize, width, height);
        });
    }

    void onVideoStats(const VideoStats &s) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onVideoStats, s.renderedFps, s.receivedFps,
                                      s.droppedTotal, s.avgDecodeMs, s.maxDecodeMs, s.receivedKbps,
                                      s.width, s.height, static_cast<jboolean>(s.hevc), s.displayDelayMs);
        });
    }

    // No pairing code is used, so there is nothing to show or remember.
    void onPin(const char *) override {}
    bool isClientRegistered(const char *) override { return false; }
    void registerClient(const char *, const char *, const char *) override {}

    // The receiver already writes to the system log.
    void onLog(int, const char *) override {}

    void onAudioFormat(int compressionType, int samplesPerFrame) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onAudioFormat, compressionType, samplesPerFrame);
        });
    }

    void onAudioFrame(const unsigned char *data, int length) override {
        if (length <= 0 || static_cast<size_t>(length) > kAudioBufferSize) {
            return;
        }
        // One shared direct buffer: no allocation per frame. Kotlin copies the
        // bytes into the decoder before the call returns.
        std::lock_guard<std::mutex> lock(g_audioMutex);
        if (!g_audioBuffer) {
            return;
        }
        std::memcpy(g_audioStorage, data, static_cast<size_t>(length));
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onAudioFrame, g_audioBuffer, length);
        });
    }

    void onAudioFlush() override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onAudioFlush);
        });
    }

    void onVolume(float decibels) override {
        upcall([&](JNIEnv *env) {
            env->CallStaticVoidMethod(g_bridgeClass, g_methods.onVolume, decibels);
        });
    }
};

JniListener *listener() {
    static auto *instance = new JniListener();  // intentionally never destroyed
    return instance;
}

Receiver *receiver() {
    static auto *instance = new Receiver(listener());  // intentionally never destroyed
    return instance;
}

bool resolveMethods(JNIEnv *env) {
    jclass local = env->FindClass(kBridgeClass);
    if (!local) {
        return false;
    }
    g_bridgeClass = static_cast<jclass>(env->NewGlobalRef(local));
    env->DeleteLocalRef(local);

    struct Entry {
        jmethodID *target;
        const char *name;
        const char *signature;
    };
    const Entry entries[] = {
        {&g_methods.registerService, "registerService", "(I[B[BI[B)Z"},
        {&g_methods.unregisterService, "unregisterService", "(I)V"},
        {&g_methods.onConnectionCount, "onConnectionCount", "(I)V"},
        {&g_methods.onClient, "onClient", "([B[B[B)V"},
        {&g_methods.onMirroring, "onMirroring", "(Z)V"},
        {&g_methods.onVideoSize, "onVideoSize", "(II)V"},
        {&g_methods.onVideoStats, "onVideoStats", "(FFIFFIIIZF)V"},
        {&g_methods.onAudioFormat, "onAudioFormat", "(II)V"},
        {&g_methods.onAudioFrame, "onAudioFrame", "(Ljava/nio/ByteBuffer;I)V"},
        {&g_methods.onAudioFlush, "onAudioFlush", "()V"},
        {&g_methods.onVolume, "onVolume", "(F)V"},
    };
    for (const Entry &entry : entries) {
        *entry.target = env->GetStaticMethodID(g_bridgeClass, entry.name, entry.signature);
        if (!*entry.target) {
            __android_log_print(ANDROID_LOG_ERROR, kTag, "Missing NativeBridge.%s%s", entry.name, entry.signature);
            return false;
        }
    }

    jobject buffer = env->NewDirectByteBuffer(g_audioStorage, static_cast<jlong>(kAudioBufferSize));
    if (!buffer) {
        return false;
    }
    g_audioBuffer = env->NewGlobalRef(buffer);
    env->DeleteLocalRef(buffer);
    return true;
}

std::string bytesToString(JNIEnv *env, jbyteArray bytes) {
    if (!bytes) {
        return {};
    }
    const jsize length = env->GetArrayLength(bytes);
    std::string out(static_cast<size_t>(length), '\0');
    env->GetByteArrayRegion(bytes, 0, length, reinterpret_cast<jbyte *>(out.data()));
    return out;
}

std::string jstringToString(JNIEnv *env, jstring text) {
    if (!text) {
        return {};
    }
    const char *chars = env->GetStringUTFChars(text, nullptr);
    std::string out = chars ? chars : "";
    if (chars) {
        env->ReleaseStringUTFChars(text, chars);
    }
    return out;
}

}  // namespace

extern "C" JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *) {
    g_vm = vm;
    JNIEnv *env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void **>(&env), JNI_VERSION_1_6) != JNI_OK) {
        return JNI_ERR;
    }
    if (pthread_key_create(&g_detachKey, detachThread) != 0) {
        return JNI_ERR;
    }
    if (!resolveMethods(env)) {
        clearException(env);
        return JNI_ERR;
    }
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_filiotech_screenshare_NativeBridge_nativeStart(
        JNIEnv *env, jclass, jbyteArray name, jbyteArray hwAddr, jstring deviceId, jstring keyFile) {
    ReceiverConfig config;
    config.name = bytesToString(env, name);
    const std::string address = bytesToString(env, hwAddr);
    config.hwAddr.assign(address.begin(), address.end());
    config.deviceId = jstringToString(env, deviceId);
    config.keyFile = jstringToString(env, keyFile);

    std::lock_guard<std::mutex> lock(g_lifecycleMutex);
    return receiver()->start(config);
}

extern "C" JNIEXPORT void JNICALL
Java_com_filiotech_screenshare_NativeBridge_nativeStop(JNIEnv *, jclass) {
    std::lock_guard<std::mutex> lock(g_lifecycleMutex);
    receiver()->stop();
}

extern "C" JNIEXPORT void JNICALL
Java_com_filiotech_screenshare_NativeBridge_nativeDisconnect(JNIEnv *, jclass) {
    receiver()->disconnect();
}

extern "C" JNIEXPORT jint JNICALL
Java_com_filiotech_screenshare_NativeBridge_nativePort(JNIEnv *, jclass) {
    return static_cast<jint>(receiver()->port());
}

// Not guarded by the lifecycle lock: the decoder has its own, and
// surfaceDestroyed must not wait for a slow stop.
extern "C" JNIEXPORT void JNICALL
Java_com_filiotech_screenshare_NativeBridge_nativeSetSurface(JNIEnv *env, jclass, jobject surface) {
    ANativeWindow *window = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    receiver()->setSurface(window);
}
