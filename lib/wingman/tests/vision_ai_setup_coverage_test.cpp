#include <gtest/gtest.h>
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include "wingman/vision_ai.hpp"

#include <string>
#include <vector>

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// vision.aiSetup / aiSetupStatus / aiSetupLocal / aiLocate / aiElements supplemental coverage
// (2026-11-08 coverage closure): aiSetup validation matrix (non-object / missing passphrase /
// decryption failure / empty baseUrl / empty model), aiSetupLocal no-arg and load failure,
// aiLocate/aiElements not-found error surface against an unreachable provider (127.0.0.1:1 instant reject).
// The success path aiSetup only stores config without networking (VisionAi::setup is pure storage);
// HTTP round trips are covered by vision_ai tests/integration.

namespace {

ModuleDescriptor getModule(const std::string& name) {
    for (auto& mod : getAllModules()) {
        if (mod.name == name) return mod;
    }
    return {};
}

const ModuleDescriptor::FunctionEntry* findFunction(const ModuleDescriptor& mod,
                                                    const std::string& name) {
    for (const auto& f : mod.functions) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

ScriptValue call(const ModuleDescriptor& mod, const std::string& name,
                 std::vector<ScriptValue> args = {}) {
    const auto* fn = findFunction(mod, name);
    EXPECT_NE(fn, nullptr) << "missing function: " << name;
    if (!fn) return ScriptValue::null();
    return (*fn)(std::move(args));
}

const ScriptValue* getField(const ScriptValue& obj, const char* key) {
    return obj.isObject() ? obj.get(key) : nullptr;
}

bool fieldBool(const ScriptValue& obj, const char* key) {
    const ScriptValue* v = getField(obj, key);
    return v && v->asBool();
}

} // namespace

TEST(VisionAiSetupCoverageTest, AiSetupValidationMatrix) {
    ModuleDescriptor mod = getModule("vision");
    ASSERT_FALSE(mod.name.empty());

    // No args / non-object -> false
    EXPECT_FALSE(call(mod, "aiSetup").asBool());
    EXPECT_FALSE(call(mod, "aiSetup", {ScriptValue::fromInt(42)}).asBool());
    EXPECT_FALSE(call(mod, "aiSetup", {ScriptValue::fromString("x")}).asBool());

    // apiKeyEnc without passphrase -> false (outside 204-205, in branch 216)
    EXPECT_FALSE(call(mod, "aiSetup", {ScriptValue::fromObject({
        {"apiKeyEnc", ScriptValue::fromString("enc")},
    })}).asBool());

    // apiKeyEnc + passphrase but decryption fails -> false (217-218)
    EXPECT_FALSE(call(mod, "aiSetup", {ScriptValue::fromObject({
        {"apiKeyEnc", ScriptValue::fromString("garbage-not-a-cipher")},
        {"passphrase", ScriptValue::fromString("pw")},
    })}).asBool());

    // Empty baseUrl / empty model -> false (220-221)
    EXPECT_FALSE(call(mod, "aiSetup", {ScriptValue::fromObject({
        {"baseUrl", ScriptValue::fromString("")},
        {"model", ScriptValue::fromString("m")},
    })}).asBool());
    EXPECT_FALSE(call(mod, "aiSetup", {ScriptValue::fromObject({
        {"baseUrl", ScriptValue::fromString("http://127.0.0.1:1")},
        {"model", ScriptValue::fromString("")},
    })}).asBool());
    // Both empty -> false
    EXPECT_FALSE(call(mod, "aiSetup", {ScriptValue::fromObject({})}).asBool());
}

TEST(VisionAiSetupCoverageTest, AiSetupLocalRejectsAndFails) {
    ModuleDescriptor mod = getModule("vision");
    ASSERT_FALSE(mod.name.empty());

    // No args / non-object -> false (240-241)
    EXPECT_FALSE(call(mod, "aiSetupLocal").asBool());
    EXPECT_FALSE(call(mod, "aiSetupLocal", {ScriptValue::fromString("x")}).asBool());

    // modelPath + labels array + minConfidence: always false in non-ML builds; in ML builds,
    // nonexistent path -> loadModel fails -> false. Both modes reach the 243-256 body.
    EXPECT_FALSE(call(mod, "aiSetupLocal", {ScriptValue::fromObject({
        {"modelPath", ScriptValue::fromString("/nonexistent/model.onnx")},
        {"labels", ScriptValue::fromArray({
            ScriptValue::fromString("a"), ScriptValue::fromString("b")})},
        {"minConfidence", ScriptValue::fromFloat(0.3f)},
    })}).asBool());
    // labels is not an array (string) -> skip the array parsing branch
    EXPECT_FALSE(call(mod, "aiSetupLocal", {ScriptValue::fromObject({
        {"modelPath", ScriptValue::fromString("/nonexistent/model.onnx")},
        {"labels", ScriptValue::fromString("not-array")},
    })}).asBool());
}

TEST(VisionAiSetupCoverageTest, AiSetupStatusShape) {
    ModuleDescriptor mod = getModule("vision");
    ASSERT_FALSE(mod.name.empty());

    const ScriptValue status = call(mod, "aiSetupStatus");
    ASSERT_TRUE(status.isObject());
    EXPECT_NE(getField(status, "configured"), nullptr);
    EXPECT_NE(getField(status, "localMode"), nullptr);
    EXPECT_NE(getField(status, "baseUrl"), nullptr);
    EXPECT_NE(getField(status, "model"), nullptr);
    EXPECT_NE(getField(status, "hasKey"), nullptr);
    EXPECT_NE(getField(status, "lastError"), nullptr);
}

// Successful config (pure storage, no network) -> status readable -> aiLocate/aiElements take the
// not-found error surface against an instantly rejecting provider (127.0.0.1:1, no hang). As the final case in the file, config state is left in place for later cases.
TEST(VisionAiSetupCoverageTest, AiSetupSuccessThenLocateAndElementsRefused) {
    ModuleDescriptor mod = getModule("vision");
    ASSERT_FALSE(mod.name.empty());

    EXPECT_TRUE(call(mod, "aiSetup", {ScriptValue::fromObject({
        {"baseUrl", ScriptValue::fromString("http://127.0.0.1:1")},
        {"model", ScriptValue::fromString("test-model")},
        {"apiKey", ScriptValue::fromString("k")},
        {"timeoutSeconds", ScriptValue::fromInt(2)},
    })}).asBool());

    const ScriptValue status = call(mod, "aiSetupStatus");
    // The success-config assertion only holds in real builds (stub builds without OpenCV make setup a no-op, leaving configured false).
#ifdef WINGMAN_ENABLE_VISION
    EXPECT_TRUE(fieldBool(status, "configured"));
    EXPECT_FALSE(fieldBool(status, "localMode"));
    EXPECT_TRUE(fieldBool(status, "hasKey"));
#else
    EXPECT_FALSE(fieldBool(status, "configured"));
#endif

    // aiLocate: provider rejects -> {found:false, error} (274-277); stub build has the same form
    const ScriptValue loc = call(mod, "aiLocate", {ScriptValue::fromString("target")});
    ASSERT_TRUE(loc.isObject());
    EXPECT_FALSE(fieldBool(loc, "found"));
    EXPECT_NE(getField(loc, "error"), nullptr);

    // aiElements two valid forms: real build provider rejects -> {found:false,error} (284-290);
    // stub build lastError empty -> {found:false,elements:[]} (303-306). Distinguish by presence of the error key.
    const ScriptValue elems = call(mod, "aiElements", {ScriptValue::fromString("")});
    ASSERT_TRUE(elems.isObject());
    EXPECT_FALSE(fieldBool(elems, "found"));
    const ScriptValue* elemsErr = getField(elems, "error");
    if (elemsErr) {
        EXPECT_FALSE(elemsErr->asString().empty());
    } else {
        EXPECT_NE(getField(elems, "elements"), nullptr);
    }

    // aiElements with region argument (toRect branch)
    const ScriptValue region = ScriptValue::fromObject({
        {"x", ScriptValue::fromInt(0)}, {"y", ScriptValue::fromInt(0)},
        {"w", ScriptValue::fromInt(100)}, {"h", ScriptValue::fromInt(100)},
    });
    const ScriptValue elems2 = call(mod, "aiElements",
                                    {ScriptValue::fromString("btn"), region});
    ASSERT_TRUE(elems2.isObject());
    EXPECT_FALSE(fieldBool(elems2, "found"));

    // Restore the global config initial state (the final case of this file configured the singleton, avoiding pollution of later cases in the same process)
    VisionAi::reset();
}
