#include <gtest/gtest.h>

#include <chrono>
#include <thread>
#include "test_helpers.hpp"
#include "clipboard_poll.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include <cstdio>

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// Gap-filling for the crypto / clipboard / macro glue layer (2026-09-22,
// coverage wrap-up). crypto is pure computation (round-trip assertions are
// deterministic); clipboard/macro depend on platform state (X11 clipboard,
// recording hook), so headless runs only assert return shapes and argument
// validation branches.

namespace {

ModuleDescriptor getModule(const std::string& name) {
    for (auto& mod : getAllModules()) {
        if (mod.name == name) return mod;
    }
    return {};
}

const ModuleDescriptor::FunctionEntry* findFunction(const ModuleDescriptor& mod, const std::string& name) {
    for (const auto& f : mod.functions) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

} // anonymous namespace

// ========== crypto: pure-computation round trips ==========

TEST(CryptoModuleTest, Sha256KnownVector) {
    auto mod = getModule("crypto");
    ASSERT_FALSE(mod.name.empty());
    const auto* fn = findFunction(mod, "sha256");
    ASSERT_NE(fn, nullptr);
    // Standard SHA-256 test vector for "abc"
    EXPECT_EQ((*fn)({ScriptValue::fromString("abc")}).asString(),
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(CryptoModuleTest, Sha512KnownVector) {
    auto mod = getModule("crypto");
    const auto* fn = findFunction(mod, "sha512");
    ASSERT_NE(fn, nullptr);
    auto digest = (*fn)({ScriptValue::fromString("abc")}).asString();
    EXPECT_EQ(digest.size(), 128u);
    EXPECT_EQ(digest.substr(0, 8), "ddaf35a1");
}

TEST(CryptoModuleTest, Base64RoundTrip) {
    auto mod = getModule("crypto");
    const auto* enc = findFunction(mod, "base64Encode");
    const auto* dec = findFunction(mod, "base64Decode");
    ASSERT_NE(enc, nullptr);
    ASSERT_NE(dec, nullptr);
    EXPECT_EQ((*enc)({ScriptValue::fromString("hello wingman")}).asString(), "aGVsbG8gd2luZ21hbg==");
    EXPECT_EQ((*dec)({ScriptValue::fromString("aGVsbG8gd2luZ21hbg==")}).asString(), "hello wingman");
}

TEST(CryptoModuleTest, HexRoundTrip) {
    auto mod = getModule("crypto");
    const auto* enc = findFunction(mod, "hexEncode");
    const auto* dec = findFunction(mod, "hexDecode");
    ASSERT_NE(enc, nullptr);
    ASSERT_NE(dec, nullptr);
    auto hexed = (*enc)({ScriptValue::fromString("ABC")}).asString();
    EXPECT_EQ(hexed, "414243");
    EXPECT_EQ((*dec)({ScriptValue::fromString(hexed)}).asString(), "ABC");
}

TEST(CryptoModuleTest, AesRoundTripWithSalt) {
    auto mod = getModule("crypto");
    const auto* enc = findFunction(mod, "encryptAES");
    const auto* dec = findFunction(mod, "decryptAES");
    ASSERT_NE(enc, nullptr);
    ASSERT_NE(dec, nullptr);

    auto cipher = (*enc)({ScriptValue::fromString("secret payload"), ScriptValue::fromString("pw123")});
    ASSERT_FALSE(cipher.asString().empty());
    EXPECT_EQ((*dec)({cipher, ScriptValue::fromString("pw123")}).asString(), "secret payload");

    // Round trip with salt (crypt requires a salt of exactly 16 bytes, i.e. 32 hex chars)
    auto salted = (*enc)({ScriptValue::fromString("s2"), ScriptValue::fromString("pw"),
                          ScriptValue::fromString("aabbccddeeff00112233445566778899")});
    EXPECT_EQ((*dec)({salted, ScriptValue::fromString("pw")}).asString(), "s2");

    // Invalid-length salt -> encryption fails and returns an empty string
    auto badSalt = (*enc)({ScriptValue::fromString("s3"), ScriptValue::fromString("pw"),
                           ScriptValue::fromString("aabb")});
    EXPECT_TRUE((*dec)({badSalt, ScriptValue::fromString("pw")}).asString().empty());

    // Argument-validation branches: non-string/missing args -> empty string
    EXPECT_EQ((*enc)({ScriptValue::fromInt(1), ScriptValue::fromString("pw")}).asString(), "");
    EXPECT_EQ((*enc)({ScriptValue::fromString("x")}).asString(), "");
    EXPECT_EQ((*dec)({ScriptValue::fromInt(2), ScriptValue::fromString("pw")}).asString(), "");
    EXPECT_EQ((*dec)({}).asString(), "");
}

TEST(CryptoModuleTest, DeriveKeyGenerateSaltRandomBytes) {
    auto mod = getModule("crypto");
    const auto* derive = findFunction(mod, "deriveKey");
    const auto* saltFn = findFunction(mod, "generateSalt");
    const auto* randFn = findFunction(mod, "randomBytes");
    ASSERT_NE(derive, nullptr);
    ASSERT_NE(saltFn, nullptr);
    ASSERT_NE(randFn, nullptr);

    auto salt = (*saltFn)({ScriptValue::fromInt(16)}).asString();
    EXPECT_EQ(salt.size(), 32u); // 16 bytes encoded as hex
    auto key = (*derive)({ScriptValue::fromString("pw"), ScriptValue::fromString(salt),
                          ScriptValue::fromInt(1000), ScriptValue::fromInt(32)});
    EXPECT_EQ(key.asString().size(), 64u);
    // Default-argument branch
    EXPECT_EQ((*derive)({ScriptValue::fromString("pw"), ScriptValue::fromString(salt)}).asString().size(), 64u);
    // Missing-argument branch
    EXPECT_EQ((*derive)({ScriptValue::fromString("pw")}).asString(), "");

    auto rnd = (*randFn)({ScriptValue::fromInt(8)}).asString();
    EXPECT_EQ(rnd.size(), 8u);
    EXPECT_EQ((*randFn)({}).asString().size(), 16u);
}

TEST(CryptoModuleTest, HashAndCodecParamValidation) {
    auto mod = getModule("crypto");
    for (const char* fname : {"sha256", "sha512", "base64Encode", "base64Decode", "hexEncode", "hexDecode"}) {
        const auto* fn = findFunction(mod, fname);
        ASSERT_NE(fn, nullptr) << fname;
        // Non-string and empty args both hit the validation branch and return an empty string
        EXPECT_EQ((*fn)({ScriptValue::fromInt(9)}).asString(), "") << fname;
        EXPECT_EQ((*fn)({}).asString(), "") << fname;
    }
}

// ========== clipboard: argument validation and platform failure semantics ==========

TEST(ClipboardModuleTest, TextRoundTripWhenAvailable) {
    auto mod = getModule("clipboard");
    const auto* setText = findFunction(mod, "setText");
    const auto* getText = findFunction(mod, "getText");
    ASSERT_NE(setText, nullptr);
    ASSERT_NE(getText, nullptr);

    // Under Xvfb the clipboard really works and the round trip holds; with no
    // display setText fails, so skip the round-trip assertion. The xclip daemon
    // holds the selection asynchronously, so poll and wait (clipboard_poll.hpp)
    if ((*setText)({ScriptValue::fromString("wingman-cov-text")}).asBool()) {
        EXPECT_TRUE(clipboard_test::waitFor(
            [&] { return (*getText)({}).asString() == "wingman-cov-text"; }));
    }
}

TEST(ClipboardModuleTest, SetTextArgumentSafety) {
    auto mod = getModule("clipboard");
    const auto* setText = findFunction(mod, "setText");
    ASSERT_NE(setText, nullptr);
    // Calling with args is safe (returns false with no X display; returning null is also a valid failure semantic)
    auto result = (*setText)({ScriptValue::fromString("x")});
    EXPECT_TRUE(result.isBool() || result.isNull());
}

// ========== macro: recorder glue state machine ==========

TEST(MacroModuleTest, StatusShapeAndStopLifecycle) {
    auto mod = getModule("macro");
    ASSERT_FALSE(mod.name.empty());
    const auto* statusFn = findFunction(mod, "status");
    const auto* stopFn = findFunction(mod, "stop");
    const auto* clearFn = findFunction(mod, "clear");
    const auto* countFn = findFunction(mod, "getEventCount");
    ASSERT_NE(statusFn, nullptr);
    ASSERT_NE(stopFn, nullptr);
    ASSERT_NE(clearFn, nullptr);
    ASSERT_NE(countFn, nullptr);

    auto st = (*statusFn)({});
    ASSERT_TRUE(st.isObject());
    ASSERT_NE(st.get("recording"), nullptr);
    ASSERT_NE(st.get("paused"), nullptr);
    ASSERT_NE(st.get("eventCount"), nullptr);

    // stop/clear are safe no-ops when not recording
    (*stopFn)({});
    (*clearFn)({});
    EXPECT_GE((*countFn)({}).asInt(), 0);
}

TEST(MacroModuleTest, SaveLoadValidationBranches) {
    auto mod = getModule("macro");
    const auto* saveLua = findFunction(mod, "saveToLua");
    const auto* saveJson = findFunction(mod, "saveToJSON");
    const auto* loadJson = findFunction(mod, "loadFromJSON");
    ASSERT_NE(saveLua, nullptr);
    ASSERT_NE(saveJson, nullptr);
    ASSERT_NE(loadJson, nullptr);

    // Non-string/missing args -> false
    EXPECT_FALSE((*saveLua)({ScriptValue::fromInt(1)}).asBool());
    EXPECT_FALSE((*saveLua)({}).asBool());
    EXPECT_FALSE((*saveJson)({ScriptValue::fromInt(1)}).asBool());
    EXPECT_FALSE((*loadJson)({ScriptValue::fromInt(1)}).asBool());
    // Nonexistent path -> false (file-write failure branch)
    EXPECT_FALSE((*saveLua)({ScriptValue::fromString("/nonexistent-dir-cov/x.lua")}).asBool());
    EXPECT_FALSE((*loadJson)({ScriptValue::fromString("/nonexistent-dir-cov/x.json")}).asBool());
}

TEST(MacroModuleTest, StartStopRoundTripAndPlayback) {
    auto mod = getModule("macro");
    const auto* startFn = findFunction(mod, "start");
    const auto* stopFn = findFunction(mod, "stop");
    const auto* pauseFn = findFunction(mod, "pause");
    const auto* resumeFn = findFunction(mod, "resume");
    const auto* playbackFn = findFunction(mod, "playback");
    const auto* saveJson = findFunction(mod, "saveToJSON");
    const auto* loadJson = findFunction(mod, "loadFromJSON");
    ASSERT_NE(startFn, nullptr);
    ASSERT_NE(stopFn, nullptr);
    ASSERT_NE(pauseFn, nullptr);
    ASSERT_NE(resumeFn, nullptr);
    ASSERT_NE(playbackFn, nullptr);
    ASSERT_NE(saveJson, nullptr);
    ASSERT_NE(loadJson, nullptr);

    // start/stop state machine (the hook may fail to start under Xvfb; both outcomes are valid)
    (*startFn)({});
    (*pauseFn)({});
    (*resumeFn)({});
    (*stopFn)({});

    // playback default/explicit-argument branches (replaying no events is a no-op)
    EXPECT_TRUE((*playbackFn)({}).asBool());
    EXPECT_TRUE((*playbackFn)({ScriptValue::fromInt(50), ScriptValue::fromInt(1)}).asBool());

    // saveToJSON with an empty event list to a temp file succeeds -> loadFromJSON round trip
    std::string path = "/tmp/wingman_cov_macro.json";
    bool saved = (*saveJson)({ScriptValue::fromString(path)}).asBool();
    if (saved) {
        EXPECT_TRUE((*loadJson)({ScriptValue::fromString(path)}).asBool());
        std::remove(path.c_str());
    }
}
