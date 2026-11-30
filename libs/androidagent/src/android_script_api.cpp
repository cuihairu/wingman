#include "wingman/androidagent/android_script_api.hpp"

#include "wingman/androidagent/android_trigger.hpp"

#include "platform/android/android_capture.hpp"
#include "wingman/crypt.hpp"
#include "wingman/vision/image_analyzer.hpp"
#include "wingman/vision_ai.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <thread>

namespace wingman::android {

namespace {

using platform::android::AndroidHostBridge;

// ---------- Lua argument conversion (mirrors desktop module_helpers' toColor/toRect style) ----------

Color toColor(const sol::object& obj) {
    if (obj.is<int>() || obj.is<double>()) {
        // 0xRRGGBB integer (same as desktop screen.findColor)
        const auto rgb = obj.as<long long>();
        return Color::fromRGB(static_cast<uint32_t>(rgb & 0xFFFFFF));
    }
    if (obj.is<sol::table>()) {
        const sol::table t = obj.as<sol::table>();
        return Color(
            static_cast<uint8_t>(t.get_or("r", 0u)),
            static_cast<uint8_t>(t.get_or("g", 0u)),
            static_cast<uint8_t>(t.get_or("b", 0u)),
            static_cast<uint8_t>(t.get_or("a", 255u)));
    }
    return Color();
}

// Returns whether a region was provided (an absent region passes an empty
// Rect = full screen, matching ImageAnalyzer semantics)
bool toRect(const sol::object& obj, Rect& out) {
    if (obj.is<sol::table>()) {
        const sol::table t = obj.as<sol::table>();
        out = Rect(
            t.get_or("x", 0),
            t.get_or("y", 0),
            t.get_or("width", 0),
            t.get_or("height", 0));
        return true;
    }
    return false;
}

// findImage template path: absolute paths are used as-is, relative paths
// resolve against filesDir (templates are pushed via adb to the app's
// external files; see README)
std::string resolvePath(const std::string& filesDir, const std::string& path) {
    if (path.empty() || filesDir.empty() || path.front() == '/') {
        return path;
    }
    return (std::filesystem::path(filesDir) / path).generic_string();
}

// ---------- Result assembly helpers ----------

// Same shape as the desktop screen module: {point|nil, found} two-element
// array (indices 1/2)
sol::object pointFoundResult(sol::state& lua, const Point* p) {
    if (p) {
        return sol::make_object(lua, lua.create_table_with(
            1, lua.create_table_with("x", p->x, "y", p->y), 2, true));
    }
    return sol::make_object(lua, lua.create_table_with(2, false));
}

// Same shape as the desktop vision module: an {x,y} point table
sol::object makePointTable(sol::state& lua, const Point& p) {
    return sol::make_object(lua, lua.create_table_with("x", p.x, "y", p.y));
}

// ---------- wingman.input ----------

void registerInputModule(sol::state& lua, std::atomic<bool>& stopFlag,
                         AndroidHostBridge* bridge) {
    sol::table input = lua["wingman"]["input"] = lua.create_table();
    // click: defaults to a short tap; durationMs>=500 uses a long press
    // (touch adaptation of the desktop click(x,y,button) — the button
    // parameter does not apply and is omitted)
    input.set_function("click",
        [bridge](int x, int y, sol::optional<int> durationMs) -> bool {
            const int ms = durationMs.value_or(60);
            if (!bridge) {
                return false;
            }
            return ms >= 500 ? bridge->longPress(x, y, ms)
                             : bridge->tap(x, y, ms);
        });
    input.set_function("tap",
        [bridge](int x, int y, sol::optional<int> durationMs) -> bool {
            return bridge && bridge->tap(x, y, durationMs.value_or(60));
        });
    input.set_function("longPress",
        [bridge](int x, int y, sol::optional<int> durationMs) -> bool {
            return bridge && bridge->longPress(x, y, durationMs.value_or(600));
        });
    input.set_function("swipe",
        [bridge](int x1, int y1, int x2, int y2,
                 sol::optional<int> durationMs) -> bool {
            return bridge &&
                   bridge->swipe(x1, y1, x2, y2, durationMs.value_or(300));
        });
    // Same semantics as wingman.sleep: 50ms slices + stop interruption
    // (separate implementation to avoid crossing script_runner's anonymous
    // namespace)
    input.set_function("delay", [&stopFlag](double ms) {
        if (ms < 0) {
            ms = 0;
        }
        constexpr double kSliceMs = 50.0;
        double waited = 0;
        while (waited < ms && !stopFlag.load(std::memory_order_relaxed)) {
            const double step = std::min(kSliceMs, ms - waited);
            std::this_thread::sleep_for(
                std::chrono::milliseconds(static_cast<long long>(step)));
            waited += step;
        }
        if (stopFlag.load(std::memory_order_relaxed)) {
            throw sol::error("script stopped");
        }
    });
}

// ---------- wingman.screen ----------

void registerScreenModule(sol::state& lua, AndroidHostBridge* bridge,
                          const std::string& filesDir) {
    sol::table screen = lua["wingman"]["screen"] = lua.create_table();

    screen.set_function("getScreenWidth", [bridge]() -> int {
        int width = 0;
        int height = 0;
        return bridge && bridge->screenSize(width, height) ? width : 0;
    });
    screen.set_function("getScreenHeight", [bridge]() -> int {
        int width = 0;
        int height = 0;
        return bridge && bridge->screenSize(width, height) ? height : 0;
    });

    // Same shape as desktop: reports success only
    screen.set_function("capture", [bridge]() -> bool {
        if (!bridge) {
            return false;
        }
        return bridge->captureFrame() != nullptr;
    });

    screen.set_function("getPixel",
        [&lua, bridge](int x, int y) -> sol::object {
            if (!bridge) {
                return sol::lua_nil;
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return sol::lua_nil;
            }
            const Color c = frame->getPixel(x, y);
            return sol::make_object(lua, lua.create_table_with(
                "r", c.r, "g", c.g, "b", c.b, "a", c.a));
        });

    screen.set_function("findColor",
        [&lua, bridge](sol::object colorObj, sol::object regionObj,
                       sol::optional<int> tolerance) -> sol::object {
            if (!bridge) {
                return pointFoundResult(lua, nullptr);
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return pointFoundResult(lua, nullptr);
            }
            const Color target = toColor(colorObj);
            Rect region;
            toRect(regionObj, region);
            vision::ImageAnalyzer analyzer;
            const auto match = analyzer.findColor(
                *frame, target, region, tolerance.value_or(10));
            return pointFoundResult(
                lua, match ? &match->position : nullptr);
        });

    screen.set_function("findColors",
        [&lua, bridge](sol::object colorObj, sol::object regionObj,
                       sol::optional<int> tolerance,
                       sol::optional<int> maxCount) -> sol::object {
            sol::table result = lua.create_table();
            if (!bridge) {
                return sol::make_object(lua, result);
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return sol::make_object(lua, result);
            }
            const Color target = toColor(colorObj);
            Rect region;
            toRect(regionObj, region);
            vision::ImageAnalyzer analyzer;
            const auto matches = analyzer.findColors(
                *frame, target, region, tolerance.value_or(10),
                maxCount.value_or(0));
            int index = 1;
            for (const auto& m : matches) {
                result[index++] = makePointTable(lua, m.position);
            }
            return sol::make_object(lua, result);
        });

    // Same shape as desktop: screen.findImage(imagePath, region?,
    // threshold=0.9) → {point|nil, found} (different from vision.findImage's
    // object return; kept consistent on both sides)
    screen.set_function("findImage",
        [&lua, bridge, filesDir](const std::string& path,
                                 sol::object regionObj,
                                 sol::optional<double> threshold) -> sol::object {
            if (!bridge) {
                return pointFoundResult(lua, nullptr);
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return pointFoundResult(lua, nullptr);
            }
            Rect region;
            toRect(regionObj, region);
            vision::ImageAnalyzer analyzer;
            const auto match = analyzer.findImage(
                *frame, resolvePath(filesDir, path), region,
                threshold.value_or(0.9));
            return pointFoundResult(
                lua, match ? &match->position : nullptr);
        });
}

// ---------- wingman.vision ----------

void registerVisionModule(sol::state& lua, AndroidHostBridge* bridge,
                          const std::string& filesDir) {
    sol::table vision = lua["wingman"]["vision"] = lua.create_table();

    // Same shape as desktop: {x,y} or nil
    vision.set_function("findColor",
        [&lua, bridge](sol::object colorObj, sol::optional<int> tolerance,
                       sol::object regionObj) -> sol::object {
            if (!bridge) {
                return sol::lua_nil;
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return sol::lua_nil;
            }
            const Color target = toColor(colorObj);
            Rect region;
            toRect(regionObj, region);
            vision::ImageAnalyzer analyzer;
            const auto match = analyzer.findColor(
                *frame, target, region, tolerance.value_or(10));
            return match ? makePointTable(lua, match->position)
                         : sol::lua_nil;
        });

    vision.set_function("findAllColors",
        [&lua, bridge](sol::object colorObj, sol::optional<int> tolerance,
                       sol::object regionObj) -> sol::object {
            sol::table result = lua.create_table();
            if (!bridge) {
                return sol::make_object(lua, result);
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return sol::make_object(lua, result);
            }
            const Color target = toColor(colorObj);
            Rect region;
            toRect(regionObj, region);
            vision::ImageAnalyzer analyzer;
            const auto matches = analyzer.findColors(
                *frame, target, region, tolerance.value_or(10), 0);
            int index = 1;
            for (const auto& m : matches) {
                result[index++] = makePointTable(lua, m.position);
            }
            return sol::make_object(lua, result);
        });

    vision.set_function("hasColor",
        [bridge](sol::object colorObj, sol::optional<int> tolerance,
                 sol::object regionObj) -> bool {
            if (!bridge) {
                return false;
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return false;
            }
            const Color target = toColor(colorObj);
            Rect region;
            toRect(regionObj, region);
            vision::ImageAnalyzer analyzer;
            return analyzer.findColor(
                *frame, target, region, tolerance.value_or(10)).has_value();
        });

    // Desktop getDominantColor uses kmeans k=1; here a pure C++ mean-color
    // approximation (same semantics, no heavy dependency for NDK); the
    // difference is noted in the design doc
    vision.set_function("getDominantColor",
        [&lua, bridge](sol::object regionObj) -> sol::object {
            if (!bridge) {
                return sol::lua_nil;
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return sol::lua_nil;
            }
            Rect region;
            if (!toRect(regionObj, region)) {
                region = Rect(0, 0, frame->getWidth(), frame->getHeight());
            }
            region = vision::ImageAnalyzer::clampRegion(region, *frame);
            if (region.isEmpty()) {
                return sol::lua_nil;
            }
            long long sumR = 0;
            long long sumG = 0;
            long long sumB = 0;
            const long long count = region.width * region.height;
            for (int y = region.y; y < region.y + region.height; ++y) {
                for (int x = region.x; x < region.x + region.width; ++x) {
                    const Color c = frame->getPixel(x, y);
                    sumR += c.r;
                    sumG += c.g;
                    sumB += c.b;
                }
            }
            return sol::make_object(lua, lua.create_table_with(
                "r", static_cast<unsigned>(sumR / count),
                "g", static_cast<unsigned>(sumG / count),
                "b", static_cast<unsigned>(sumB / count),
                "a", 255u));
        });

    // Same shape as the desktop object: vision.findImage(templatePath,
    // threshold=0.9, region?) → {found, position?, confidence?, region?}
    vision.set_function("findImage",
        [&lua, bridge, filesDir](const std::string& path,
                                 sol::optional<double> threshold,
                                 sol::object regionObj) -> sol::object {
            sol::table result = lua.create_table();
            result["found"] = false;
            if (!bridge) {
                return sol::make_object(lua, result);
            }
            const auto frame = bridge->captureFrame();
            if (!frame) {
                return sol::make_object(lua, result);
            }
            Rect region;
            const bool hasRegion = toRect(regionObj, region);
            vision::ImageAnalyzer analyzer;
            const auto match = analyzer.findImage(
                *frame, resolvePath(filesDir, path), region,
                threshold.value_or(0.9));
            if (match) {
                result["found"] = true;
                result["position"] = makePointTable(lua, match->position);
                result["confidence"] = match->confidence;
                if (!hasRegion) {
                    result["region"] = lua.create_table_with(
                        "x", match->matchedRegion.x,
                        "y", match->matchedRegion.y,
                        "width", match->matchedRegion.width,
                        "height", match->matchedRegion.height);
                }
            }
            return sol::make_object(lua, result);
        });

    // ===== AI vision recognition (desktop vision module shape; OpenAI-compatible provider) =====
    // Semantics match docs/api/vision.md's "AI vision recognition" section:
    // config stays in memory; apiKeyEnc goes through the AES-256-GCM
    // ciphertext + passphrase decryption path (plaintext is never written to
    // disk or logs); locate returns a structured bbox for scripts to map to
    // input.click actions. Frame capture adapts through the captureFrame
    // injected by registerAndroidApis (NDK has no Screen::capture).
    vision.set_function("aiSetup", [](const sol::table& cfg) -> bool {
        VisionAiConfig c;
        c.baseUrl = cfg.get_or("baseUrl", std::string{});
        c.model = cfg.get_or("model", std::string{});
        c.timeoutSeconds = cfg.get_or("timeoutSeconds", 60);
        c.apiKey = cfg.get_or("apiKey", std::string{});
        // Credential encryption path (same semantics as desktop vision_module
        // aiSetup): apiKeyEnc is crypto.encryptAES ciphertext, passed as a
        // pair with passphrase
        const sol::object enc = cfg["apiKeyEnc"];
        if (enc.valid() && !enc.is<sol::nil_t>()) {
            const sol::object pass = cfg["passphrase"];
            if (!pass.valid() || pass.is<sol::nil_t>()) {
                return false;
            }
            c.apiKey = crypt::decryptAES(enc.as<std::string>(),
                                         pass.as<std::string>());
            if (c.apiKey.empty()) {
                return false;
            }
        }
        if (c.baseUrl.empty() || c.model.empty()) {
            return false;
        }
        VisionAi::setup(c);
        return true;
    });

    vision.set_function("aiSetupStatus", [&lua]() -> sol::object {
        return sol::make_object(lua, lua.create_table_with(
            "configured", VisionAi::isConfigured(),
            "localMode", VisionAi::isLocalMode(),
            "baseUrl", VisionAi::config().baseUrl,
            "model", VisionAi::config().model,
            "hasKey", VisionAi::hasApiKey(),
            "lastError", VisionAi::lastError()));
    });

    // Local ONNX detection provider: available on desktop builds with
    // WINGMAN_ENABLE_ML; the Android-side onnxruntime NDK dependency is not
    // yet settled, so the binding registers with the same shape but always
    // returns false (honest semantics, no silent fallback to HTTP — the same
    // degradation as a desktop build without ML)
    vision.set_function("aiSetupLocal", [](const sol::table& cfg) -> bool {
        VisionAiLocalConfig c;
        c.modelPath = cfg.get_or("modelPath", std::string{});
        c.minConfidence = static_cast<float>(cfg.get_or("minConfidence", 0.5));
        if (sol::object labels = cfg["labels"]; labels.valid() && labels.is<sol::table>()) {
            sol::table t = labels.as<sol::table>();
            for (size_t i = 1; i <= t.size(); ++i) {
                sol::object item = t[i];
                if (item.valid() && item.is<std::string>()) {
                    c.labels.push_back(item.as<std::string>());
                }
            }
        }
        return VisionAi::setupLocal(c);
    });

    vision.set_function("aiLocate",
        [&lua](const std::string& desc, sol::optional<sol::object> regionObj)
            -> sol::object {
            sol::table result = lua.create_table();
            Rect region;
            const bool hasRegion = regionObj && toRect(*regionObj, region);
            const VisionAiBox box = VisionAi::locate(
                desc, hasRegion ? region : Rect());
            if (box.found) {
                result["found"] = true;
                result["x"] = box.x;
                result["y"] = box.y;
                result["w"] = box.w;
                result["h"] = box.h;
                result["confidence"] = box.confidence;
                result["label"] = box.label;
            } else {
                result["found"] = false;
                result["error"] = VisionAi::lastError();
            }
            return sol::make_object(lua, result);
        });

    // Batch element recognition (desktop vision module shape): an empty desc
    // lists all interactive elements; failure and an empty batch are told
    // apart by the error field (an empty batch has no error). Frame capture
    // goes through the injected captureFrame provider, same as aiLocate.
    vision.set_function("aiElements",
        [&lua](const std::string& desc, sol::optional<sol::object> regionObj)
            -> sol::object {
            sol::table result = lua.create_table();
            Rect region;
            const bool hasRegion = regionObj && toRect(*regionObj, region);
            const std::vector<VisionAiElement> elems = VisionAi::elements(
                desc, hasRegion ? region : Rect());
            if (elems.empty() && !VisionAi::lastError().empty()) {
                result["found"] = false;
                result["error"] = VisionAi::lastError();
                return sol::make_object(lua, result);
            }
            sol::table arr = lua.create_table();
            int idx = 0;
            for (const auto& e : elems) {
                arr[++idx] = lua.create_table_with(
                    "label", e.label,
                    "x", e.x,
                    "y", e.y,
                    "w", e.w,
                    "h", e.h,
                    "confidence", e.confidence);
            }
            result["found"] = !elems.empty();
            result["elements"] = arr;
            return sol::make_object(lua, result);
        });
}

// ---------- wingman.trigger (declarative triggers; engine in android_trigger.hpp) ----------
//
// Same vocabulary as the desktop smarttrigger (all conditions AND'ed,
// checkInterval polling, maxTriggers self-stop, declarative conditions/actions
// holding no Lua callbacks); type names take the natural Android-side form:
// conditions color_found / color_not_found / pixel_changed / timer, actions
// tap / long_press / swipe / stop. The engine is a process singleton: after a
// script exits, triggers keep watching inside the service process (matching
// the desktop SmartTriggerManager); the bridge is updated along with the host.

void registerTriggerModule(sol::state& lua, AndroidHostBridge* bridge) {
    sol::table trigger = lua["wingman"]["trigger"] = lua.create_table();

    trigger.set_function("add", [bridge](sol::object nameObj, sol::object cfgObj) -> bool {
        if (!nameObj.is<std::string>() || !cfgObj.is<sol::table>()) {
            return false;
        }
        TriggerDef def;
        def.name = nameObj.as<std::string>();
        const sol::table cfg = cfgObj.as<sol::table>();
        def.checkIntervalMs = cfg.get_or("checkIntervalMs", 500);
        def.maxTriggers = cfg.get_or("maxTriggers", 0);

        // Conditions: at least one; types must be recognizable (an unknown
        // type rejects the whole trigger, no silent degradation)
        sol::object condsObj = cfg["conditions"];
        if (!condsObj.is<sol::table>()) {
            return false;
        }
        for (auto& pair : condsObj.as<sol::table>()) {
            sol::object cObj = pair.second;
            if (!cObj.is<sol::table>()) {
                return false;
            }
            const sol::table t = cObj.as<sol::table>();
            TriggerCondition cond;
            const std::string type = t.get_or("type", std::string());
            if (type == "color_found") {
                cond.type = TriggerConditionType::ColorFound;
            } else if (type == "color_not_found") {
                cond.type = TriggerConditionType::ColorNotFound;
            } else if (type == "pixel_changed") {
                cond.type = TriggerConditionType::PixelChanged;
            } else if (type == "timer") {
                cond.type = TriggerConditionType::Timer;
                cond.timerMs = t.get_or("ms", 0);
                if (cond.timerMs <= 0) {
                    return false;
                }
            } else {
                return false;
            }
            if (type == "color_found" || type == "color_not_found") {
                sol::object colorObj = t["color"];
                if (!colorObj.valid()) {
                    return false;
                }
                cond.color = toColor(colorObj);
                cond.tolerance = t.get_or("tolerance", 10);
                toRect(t["region"], cond.region);
            } else if (type == "pixel_changed") {
                cond.x = t.get_or("x", 0);
                cond.y = t.get_or("y", 0);
                cond.tolerance = t.get_or("tolerance", 10);
            }
            def.conditions.push_back(cond);
        }
        if (def.conditions.empty()) {
            return false;
        }

        // Actions: at least one
        sol::object actsObj = cfg["actions"];
        if (!actsObj.is<sol::table>()) {
            return false;
        }
        for (auto& pair : actsObj.as<sol::table>()) {
            sol::object aObj = pair.second;
            if (!aObj.is<sol::table>()) {
                return false;
            }
            const sol::table t = aObj.as<sol::table>();
            TriggerAction action;
            const std::string type = t.get_or("type", std::string());
            if (type == "tap") {
                action.type = TriggerActionType::Tap;
                action.x = t.get_or("x", 0);
                action.y = t.get_or("y", 0);
                action.durationMs = t.get_or("durationMs", 60);
            } else if (type == "long_press") {
                action.type = TriggerActionType::LongPress;
                action.x = t.get_or("x", 0);
                action.y = t.get_or("y", 0);
                action.durationMs = t.get_or("durationMs", 600);
            } else if (type == "swipe") {
                action.type = TriggerActionType::Swipe;
                action.x = t.get_or("x1", 0);
                action.y = t.get_or("y1", 0);
                action.x2 = t.get_or("x2", 0);
                action.y2 = t.get_or("y2", 0);
                action.durationMs = t.get_or("durationMs", 300);
            } else if (type == "stop") {
                action.type = TriggerActionType::Stop;
            } else {
                return false;
            }
            def.actions.push_back(action);
        }
        if (def.actions.empty()) {
            return false;
        }
        AndroidTriggerManager::instance().setBridge(bridge);
        return AndroidTriggerManager::instance().add(def);
    });

    trigger.set_function("start", [](sol::object nameObj) -> bool {
        if (!nameObj.is<std::string>()) return false;
        return AndroidTriggerManager::instance().start(nameObj.as<std::string>());
    });
    trigger.set_function("stop", [](sol::object nameObj) -> bool {
        if (!nameObj.is<std::string>()) return false;
        return AndroidTriggerManager::instance().stop(nameObj.as<std::string>());
    });
    trigger.set_function("remove", [](sol::object nameObj) -> bool {
        if (!nameObj.is<std::string>()) return false;
        return AndroidTriggerManager::instance().remove(nameObj.as<std::string>());
    });
    trigger.set_function("startAll", []() -> int {
        return AndroidTriggerManager::instance().startAll();
    });
    trigger.set_function("stopAll", []() -> int {
        return AndroidTriggerManager::instance().stopAll();
    });
    trigger.set_function("isRunning", [](sol::object nameObj) -> bool {
        if (!nameObj.is<std::string>()) return false;
        return AndroidTriggerManager::instance().isRunning(nameObj.as<std::string>());
    });
    trigger.set_function("getTriggerCount", [](sol::object nameObj) -> int {
        if (!nameObj.is<std::string>()) return -1;
        return AndroidTriggerManager::instance().getTriggerCount(nameObj.as<std::string>());
    });
    trigger.set_function("count", []() -> int {
        return AndroidTriggerManager::instance().count();
    });
}

} // namespace

void registerAndroidApis(sol::state& lua, std::atomic<bool>& stopFlag,
                         platform::android::AndroidHostBridge* bridge,
                         const std::string& filesDir) {
    registerInputModule(lua, stopFlag, bridge);
    registerScreenModule(lua, bridge, filesDir);
    registerVisionModule(lua, bridge, filesDir);
    // Declarative triggers (timer/pixel): sync the host bridge to the engine
    // singleton on add
    registerTriggerModule(lua, bridge);
    // AI provider frame injection: captureFrame bitmaps reuse the same
    // provider path (empty region = full screen; Screen::capture is not
    // wired up under NDK, common-layer platform macros are frozen).
    // Stub builds (without OpenCV) are no-op fakes, so injection has no side
    // effects. Repeated registration fully overwrites (same as
    // setGlobalHostBridge).
    VisionAi::setFrameProvider([bridge](const Rect& region) {
        platform::android::AndroidCaptureSource source(bridge);
        return source.capture(region);
    });
}

} // namespace wingman::android
