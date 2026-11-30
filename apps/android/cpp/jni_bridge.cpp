// JNI boundary layer (A1, reverse extension added in A2; docs/android-agent-design.md §5.3/§5.6).
//
// The only translation file in the whole Android project that touches JNIEnv:
//   - The Kotlin foreground service drives the C++ core (AndroidAgent) via
//     WingmanJni.nativeStart/nativeStop/nativeStatus;
//   - A2 reverse bridge: the platform/android AndroidHostBridge abstraction is implemented
//     by JniHostBridge in this file (gestures via the accessibility service's
//     performGesture, screen frames read from the cache pushed by ImageReader), registered
//     into the global setter for script APIs and the screenshot.capture command to consume.
//
// Threading rules: native methods are invoked by threads already attached to the JVM; C++
// script threads attach/detach on demand through JniEnvGuard (thread_local RAII). FindClass
// is not used (on non-main threads, FindClass fails for app classes via the system
// classloader): Kotlin passes a jobject in onServiceConnected; here GetObjectClass +
// GlobalRef + cached jmethodID.
//
// Config is passed in as a JSON string (assembled on the Kotlin side, parsed by nlohmann):
//   {"serverIp":"10.0.0.2","serverPort":8888,
//    "agentId":"android-pixel-8","hostname":"Pixel 8",
//    "capabilitiesJson":"{\"apiLevel\":34}","authToken":"...",
//    "challengeAuth":false,
//    "filesDir":"/sdcard/Android/data/com.wingman.agent/files"}

#include <jni.h>

#include <android/log.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "agent/android_agent.hpp"
#include "platform/android/android_host_bridge.hpp"

namespace {

using wingman::android::AndroidAgent;
using wingman::platform::android::AndroidHostBridge;

constexpr const char* kLogTag = "WingmanAgent";

// The process-wide JavaVM (stored by JNI_OnLoad)
JavaVM* g_javaVm = nullptr;

// RAII guard that attaches script threads on demand: attach only when GetEnv returns
// EDETACHED, and detach in the destructor only if this guard did the attaching (JVM
// threads/handler threads are unaffected)
class JniEnvGuard {
public:
    explicit JniEnvGuard(JavaVM* vm) : vm_(vm) {
        if (!vm_) {
            return;
        }
        void* envPtr = nullptr;
        const jint state = vm_->GetEnv(&envPtr, JNI_VERSION_1_6);
        if (state == JNI_OK) {
            env_ = static_cast<JNIEnv*>(envPtr);
        } else if (state == JNI_EDETACHED) {
            if (vm_->AttachCurrentThread(&env_, nullptr) == JNI_OK) {
                owns_ = true;
            }
        }
    }
    ~JniEnvGuard() {
        if (owns_ && vm_) {
            vm_->DetachCurrentThread();
        }
    }
    JniEnvGuard(const JniEnvGuard&) = delete;
    JniEnvGuard& operator=(const JniEnvGuard&) = delete;

    JNIEnv* env() const { return env_; }

private:
    JavaVM* vm_ = nullptr;
    JNIEnv* env_ = nullptr;
    bool owns_ = false;
};

// ---------- Frame cache (producer: Java handler thread; consumer: script thread) ----------

struct FrameCache {
    std::mutex mutex;
    std::vector<uint8_t> rgba;  // raw RGBA (with rowStride line stride)
    int width = 0;
    int height = 0;
    int rowStride = 0;
    std::atomic<int> screenW{0};
    std::atomic<int> screenH{0};
};

FrameCache& frameCache() {
    static FrameCache cache;
    return cache;
}

std::string toStdString(JNIEnv* env, jstring value) {
    if (value == nullptr) {
        return {};
    }
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr) {
        return {};
    }
    std::string result(chars);
    env->ReleaseStringUTFChars(value, chars);
    return result;
}

jstring toJString(JNIEnv* env, const std::string& value) {
    return env->NewStringUTF(value.c_str());
}

// ---------- JniHostBridge: the JNI implementation of AndroidHostBridge ----------

class JniHostBridge : public AndroidHostBridge {
public:
    // ---- Input bridge lifecycle (nativeSetInputBridge, called on the main thread) ----

    void attachService(JNIEnv* env, jobject service) {
        std::lock_guard<std::mutex> lock(serviceMutex_);
        releaseServiceLocked(env);
        if (service == nullptr) {
            return;
        }
        serviceRef_ = env->NewGlobalRef(service);
        jclass clazz = env->GetObjectClass(service);
        // Kotlin: fun performGesture(x1,y1,x2,y2,durationMs: Int): Int
        performGestureMethod_ = env->GetMethodID(
            clazz, "performGesture", "(IIIII)I");
        env->DeleteLocalRef(clazz);
        if (!performGestureMethod_) {
            __android_log_print(ANDROID_LOG_ERROR, kLogTag,
                                "performGesture method not found");
        }
    }

    // ---- Gestures (synchronously block until completion/failure/timeout; any thread) ----

    bool dispatchGesture(int x1, int y1, int x2, int y2, int durationMs) {
        JNIEnv* rawEnv = nullptr;
        {
            JniEnvGuard guard(g_javaVm);
            rawEnv = guard.env();
            if (!rawEnv) {
                return false;
            }
            // Register seq → promise, then wait outside the lock (avoid blocking the callback thread from taking it)
            const int seq = nextSeq_.fetch_add(1);
            auto promise = std::make_shared<std::promise<bool>>();
            auto future = promise->get_future();
            {
                std::lock_guard<std::mutex> lock(pendingMutex_);
                pending_.emplace(seq, std::move(promise));
            }

            bool dispatched = false;
            {
                std::lock_guard<std::mutex> lock(serviceMutex_);
                if (serviceRef_ && performGestureMethod_) {
                    const jint rc = rawEnv->CallIntMethod(
                        serviceRef_, performGestureMethod_,
                        static_cast<jint>(x1), static_cast<jint>(y1),
                        static_cast<jint>(x2), static_cast<jint>(y2),
                        static_cast<jint>(durationMs));
                    if (rawEnv->ExceptionCheck()) {
                        rawEnv->ExceptionDescribe();
                        rawEnv->ExceptionClear();
                    } else {
                        dispatched = rc >= 0;
                    }
                }
            }
            if (!dispatched) {
                std::lock_guard<std::mutex> lock(pendingMutex_);
                pending_.erase(seq);
                return false;
            }
            // 2s timeout headroom: covers main-thread scheduling and gesture wrap-up
            const auto timeout = std::chrono::milliseconds(durationMs) +
                                 std::chrono::milliseconds(2000);
            const bool ok = future.wait_for(timeout) == std::future_status::ready &&
                            future.get();
            std::lock_guard<std::mutex> lock(pendingMutex_);
            pending_.erase(seq);  // clean up timeout leftovers (a late callback is a no-op)
            return ok;
        }
    }

    bool tap(int x, int y, int durationMs) override {
        return dispatchGesture(x, y, x, y, durationMs);
    }

    bool swipe(int x1, int y1, int x2, int y2, int durationMs) override {
        return dispatchGesture(x1, y1, x2, y2, durationMs);
    }

    bool longPress(int x, int y, int durationMs) override {
        return dispatchGesture(x, y, x, y, durationMs);
    }

    void onGestureResult(int seq, bool completed) {
        std::shared_ptr<std::promise<bool>> promise;
        {
            std::lock_guard<std::mutex> lock(pendingMutex_);
            const auto it = pending_.find(seq);
            if (it != pending_.end()) {
                promise = it->second;
            }
        }
        if (promise) {
            promise->set_value(completed);
        }
    }

    // ---- Capture (reads the C++-side cache, no JNI calls, safe on any thread) ----

    std::unique_ptr<wingman::Bitmap> captureFrame() override {
        std::vector<uint8_t> rgba;
        int width = 0;
        int height = 0;
        int rowStride = 0;
        {
            auto& cache = frameCache();
            std::lock_guard<std::mutex> lock(cache.mutex);
            if (cache.rgba.empty() || cache.width <= 0 || cache.height <= 0) {
                return nullptr;
            }
            rgba = cache.rgba;
            width = cache.width;
            height = cache.height;
            rowStride = cache.rowStride;
        }
        // RGBA → BGRA (Bitmap pixel order) + row-by-row copy honoring rowStride
        auto frame = std::make_unique<wingman::Bitmap>(width, height);
        auto* data = frame->getData();
        for (int row = 0; row < height; ++row) {
            const uint8_t* src = rgba.data() + static_cast<size_t>(row) * rowStride;
            uint8_t* dst = data + static_cast<size_t>(row) * width * 4;
            for (int col = 0; col < width; ++col) {
                dst[col * 4 + 0] = src[col * 4 + 2];  // B
                dst[col * 4 + 1] = src[col * 4 + 1];  // G
                dst[col * 4 + 2] = src[col * 4 + 0];  // R
                dst[col * 4 + 3] = src[col * 4 + 3];  // A
            }
        }
        return frame;
    }

    bool screenSize(int& width, int& height) override {
        width = frameCache().screenW.load(std::memory_order_acquire);
        height = frameCache().screenH.load(std::memory_order_acquire);
        return width > 0 && height > 0;
    }

private:
    void releaseServiceLocked(JNIEnv* env) {
        if (serviceRef_) {
            env->DeleteGlobalRef(serviceRef_);
            serviceRef_ = nullptr;
        }
        performGestureMethod_ = nullptr;
    }

    std::mutex serviceMutex_;
    jobject serviceRef_ = nullptr;
    jmethodID performGestureMethod_ = nullptr;

    std::atomic<int> nextSeq_{1};
    std::mutex pendingMutex_;
    std::unordered_map<int, std::shared_ptr<std::promise<bool>>> pending_;
};

JniHostBridge& hostBridge() {
    static JniHostBridge bridge;
    return bridge;
}

// AndroidAgent process-wide singleton (shared by nativeStart/nativeStop/nativeStatus)
std::unique_ptr<AndroidAgent>& agentInstance() {
    static std::unique_ptr<AndroidAgent> instance;
    return instance;
}

} // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void* /*reserved*/) {
    g_javaVm = vm;
    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL JNI_OnUnload(JavaVM* /*vm*/, void* /*reserved*/) {
    g_javaVm = nullptr;
}

JNIEXPORT jboolean JNICALL
Java_com_wingman_agent_WingmanJni_nativeStart(JNIEnv* env, jclass /*clazz*/,
                                              jstring configJson) {
    const std::string configText = toStdString(env, configJson);
    nlohmann::json parsed = nlohmann::json::object();
    try {
        if (!configText.empty()) {
            parsed = nlohmann::json::parse(configText);
        }
    } catch (...) {
        __android_log_print(ANDROID_LOG_ERROR, kLogTag, "invalid config json");
        return JNI_FALSE;
    }

    AndroidAgent::Config config;
    config.serverIp = parsed.value("serverIp", config.serverIp);
    config.serverPort = parsed.value("serverPort", config.serverPort);
    config.agentId = parsed.value("agentId", "");
    config.hostname = parsed.value("hostname", "");
    config.platform = parsed.value("platform", "android");
    config.capabilitiesJson = parsed.value("capabilitiesJson", "");
    // Registration auth token (may be empty; required when the server-side token
    // allowlist is enabled, docs/agent-token-auth-design.md §4.2)
    config.authToken = parsed.value("authToken", "");
    // challenge-response registration auth (A3-P2 §6.1; off by default = P1 plaintext compatibility)
    config.useChallengeAuth = parsed.value("challengeAuth", false);
    // Template image root directory (A2: resolution root for findImage relative paths)
    config.filesDir = parsed.value("filesDir", "");

    // Inject the host bridge (A2): its lifetime is this process-wide singleton; when the
    // service is not connected, capabilities return false/empty frames (degraded script
    // API paths)
    wingman::platform::android::setGlobalHostBridge(&hostBridge());

    auto& agent = agentInstance();
    if (!agent) {
        agent = std::make_unique<AndroidAgent>();
    }
    const bool started = agent->start(config);
    __android_log_print(started ? ANDROID_LOG_INFO : ANDROID_LOG_ERROR,
                        kLogTag, "nativeStart: %d", started ? 1 : 0);
    return started ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_wingman_agent_WingmanJni_nativeStop(JNIEnv* /*env*/, jclass /*clazz*/) {
    wingman::platform::android::setGlobalHostBridge(nullptr);
    if (auto& agent = agentInstance(); agent) {
        agent->stop();
        __android_log_print(ANDROID_LOG_INFO, kLogTag, "nativeStop");
    }
}

JNIEXPORT jstring JNICALL
Java_com_wingman_agent_WingmanJni_nativeStatus(JNIEnv* env, jclass /*clazz*/) {
    const auto& agent = agentInstance();
    if (!agent) {
        return toJString(env,
                         R"({"running":false,"connected":false,"script":{"running":false}})");
    }
    return toJString(env, agent->statusJson());
}

// ---------- A2 reverse bridge entry points (Kotlin → C++) ----------

// Accessibility service connect/disconnect (main thread); object methods in JniHostBridge::attachService
JNIEXPORT void JNICALL
Java_com_wingman_agent_WingmanJni_nativeSetInputBridge(JNIEnv* env, jclass /*clazz*/,
                                                       jobject service) {
    hostBridge().attachService(env, service);
    __android_log_print(ANDROID_LOG_INFO, kLogTag, "input bridge %s",
                        service ? "attached" : "released");
}

// Gesture completion callback (main-thread Handler); seq matches the registration in dispatchGesture
JNIEXPORT void JNICALL
Java_com_wingman_agent_WingmanJni_nativeOnGestureResult(JNIEnv* /*env*/, jclass /*clazz*/,
                                                        jint seq, jboolean completed) {
    hostBridge().onGestureResult(static_cast<int>(seq), completed == JNI_TRUE);
}

// Screen frame push (ImageReader handler thread): copies into the cache and returns
// immediately; the Image lifetime belongs to Kotlin (already closed before the call)
JNIEXPORT void JNICALL
Java_com_wingman_agent_WingmanJni_nativeOnFrame(JNIEnv* env, jclass /*clazz*/,
                                                jbyteArray rgba, jint width, jint height,
                                                jint rowStride) {
    if (!rgba || width <= 0 || height <= 0 || rowStride <= 0) {
        return;
    }
    const jsize length = env->GetArrayLength(rgba);
    if (static_cast<jsize>(rowStride * height) > length) {
        return;  // Kotlin-side contract violation, defensively ignored
    }
    auto& cache = frameCache();
    std::vector<uint8_t> buffer(static_cast<size_t>(rowStride * height));
    env->GetByteArrayRegion(rgba, 0, length,
                            reinterpret_cast<jbyte*>(buffer.data()));
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.rgba = std::move(buffer);
    cache.width = width;
    cache.height = height;
    cache.rowStride = rowStride;
    cache.screenW.store(width, std::memory_order_release);
    cache.screenH.store(height, std::memory_order_release);
}

} // extern "C"
