// VisionAi (AI vision recognition provider) unit tests: request construction / response parsing
// pure functions + config state machine. Provider network paths depend on real endpoints
// (OpenAI-compatible / local Ollama) and are outside the gate -- locate only covers the unconfigured branch.
//
// This file compiles in the WINGMAN_HAS_OPENCV tree (tests/CMakeLists.txt conditional section);
// in stub builds (no OpenCV) VisionAi::parseLocateResponse always returns an empty box,
// so the parsing assertions below do not hold.

#include <memory>
#include <string>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include "wingman/vision_ai.hpp"

namespace {

using wingman::Bitmap;
using wingman::Rect;
using wingman::VisionAi;
using wingman::VisionAiBox;
using wingman::VisionAiConfig;
using wingman::VisionAiElement;
using wingman::VisionAiLocalConfig;

// OpenAI-compatible response envelope: choices[0].message.content carries the model JSON text.
std::string openAiEnvelope(const std::string& content) {
	return R"({"choices":[{"message":{"role":"assistant","content":)" + content
	       + R"(}}],"usage":{"total_tokens":42}})";
}

class VisionAiConfigEnv : public ::testing::Test {
protected:
	void TearDown() override { VisionAi::reset(); }
};

TEST_F(VisionAiConfigEnv, SetupAndStatusRoundTrip) {
	EXPECT_FALSE(VisionAi::isConfigured());
	EXPECT_FALSE(VisionAi::hasApiKey());

	VisionAiConfig cfg;
	cfg.baseUrl = "http://127.0.0.1:11434/v1";
	cfg.model = "qwen2.5-vl:7b";
	cfg.apiKey = "sk-test-secret";
	cfg.timeoutSeconds = 45;
	VisionAi::setup(cfg);

	EXPECT_TRUE(VisionAi::isConfigured());
	EXPECT_TRUE(VisionAi::hasApiKey());
	// config() redacts: plaintext never leaves through the query interface
	EXPECT_EQ(VisionAi::config().baseUrl, cfg.baseUrl);
	EXPECT_EQ(VisionAi::config().model, cfg.model);
	EXPECT_EQ(VisionAi::config().timeoutSeconds, 45);
	EXPECT_TRUE(VisionAi::config().apiKey.empty());

	VisionAi::reset();
	EXPECT_FALSE(VisionAi::isConfigured());
	EXPECT_FALSE(VisionAi::hasApiKey());
}

TEST_F(VisionAiConfigEnv, SetupOverwriteReplacesWholeConfig) {
	VisionAiConfig first;
	first.baseUrl = "http://a/v1";
	first.model = "m1";
	first.apiKey = "k1";
	VisionAi::setup(first);
	VisionAiConfig second;
	second.baseUrl = "http://b/v1";
	second.model = "m2";
	VisionAi::setup(second); // Full overwrite without a key -> hasKey back to false
	EXPECT_TRUE(VisionAi::isConfigured());
	EXPECT_FALSE(VisionAi::hasApiKey());
	EXPECT_EQ(VisionAi::config().model, "m2");
}

TEST(VisionAiLocateProtocol, BuildLocateRequestBodyShape) {
	const std::string body = VisionAi::buildLocateRequestBody(
	    "qwen2.5-vl:7b", "登录按钮", "QUJD");  // i18n-keep
	ASSERT_FALSE(body.empty());
	// Structural assertions: model name, data URL, target description and coordinate-convention keyword are all in the request
	EXPECT_NE(body.find("\"model\":\"qwen2.5-vl:7b\""), std::string::npos);
	EXPECT_NE(body.find("data:image/jpeg;base64,QUJD"), std::string::npos);
	EXPECT_NE(body.find("登录按钮"), std::string::npos);  // i18n-keep
	EXPECT_NE(body.find("bbox_2d"), std::string::npos);
	EXPECT_NE(body.find("\"temperature\":0"), std::string::npos);
	// Valid JSON and messages contains a single user message (readable on parse side)
	auto root = nlohmann::json::parse(body);
	ASSERT_TRUE(root.contains("messages"));
	ASSERT_EQ(root["messages"].size(), 1u);
	EXPECT_EQ(root["messages"][0]["role"], "user");
}

TEST(VisionAiLocateProtocol, ParseOpenAiEnvelopeCenterBox) {
	// 0-1000 normalized [250,200,750,600] -> 1000x500 frame pixels [250,100,500,200]
	const std::string resp = openAiEnvelope(
	    R"("{\"found\":true,\"label\":\"登录\",\"bbox_2d\":[250,200,750,600],\"confidence\":0.87}")");  // i18n-keep
	const VisionAiBox box = VisionAi::parseLocateResponse(resp, 1000, 500);
	ASSERT_TRUE(box.found);
	EXPECT_EQ(box.x, 250);
	EXPECT_EQ(box.y, 100);
	EXPECT_EQ(box.w, 500);
	EXPECT_EQ(box.h, 200);
	EXPECT_DOUBLE_EQ(box.confidence, 0.87);
	EXPECT_EQ(box.label, "登录");  // i18n-keep
	EXPECT_TRUE(VisionAi::lastError().empty());
}

TEST(VisionAiLocateProtocol, ParsePlainObjectWithoutEnvelope) {
	// Provider returning a raw object (non-OpenAI envelope) also parses
	const std::string resp =
	    R"({"found":true,"label":"ok","bbox_2d":[0,0,1000,1000],"confidence":0.5})";
	const VisionAiBox box = VisionAi::parseLocateResponse(resp, 800, 600);
	ASSERT_TRUE(box.found);
	EXPECT_EQ(box.x, 0);
	EXPECT_EQ(box.y, 0);
	EXPECT_EQ(box.w, 800);
	EXPECT_EQ(box.h, 600);
}

TEST(VisionAiLocateProtocol, ParseStripsMarkdownFenceAndProse) {
	const std::string content =
	    "```json\n" + std::string(R"({"found":true,"label":"btn","bbox_2d":[100,100,300,300],"confidence":0.9})")
	    + "\n```\n以上是识别结果。";  // i18n-keep
	// content is the model JSON text (fences + trailing Chinese prose); dump() output is a complete
	// JSON string literal (with its own quotes), embedded as the envelope "content" value.
	const std::string payload = nlohmann::json(content).dump();
	const VisionAiBox box = VisionAi::parseLocateResponse(openAiEnvelope(payload), 1000, 1000);
	ASSERT_TRUE(box.found);
	EXPECT_EQ(box.x, 100);
	EXPECT_EQ(box.w, 200);
}

TEST(VisionAiLocateProtocol, ParseNotFound) {
	const std::string resp = openAiEnvelope(
	    R"({"found":false,"label":"","bbox_2d":[0,0,0,0],"confidence":0.0})");
	const VisionAiBox box = VisionAi::parseLocateResponse(resp, 1000, 500);
	EXPECT_FALSE(box.found);
	EXPECT_TRUE(VisionAi::lastError().empty());
}

TEST(VisionAiLocateProtocol, ParseRejectsBadJson) {
	const VisionAiBox box = VisionAi::parseLocateResponse("not json at all", 1000, 500);
	EXPECT_FALSE(box.found);
	EXPECT_FALSE(VisionAi::lastError().empty());
}

TEST(VisionAiLocateProtocol, ParseRejectsFoundWithoutBbox) {
	const std::string resp = openAiEnvelope(R"({"found":true,"label":"x","confidence":0.9})");
	const VisionAiBox box = VisionAi::parseLocateResponse(resp, 1000, 500);
	EXPECT_FALSE(box.found);
	EXPECT_NE(VisionAi::lastError().find("bbox_2d"), std::string::npos);
}

TEST(VisionAiLocateProtocol, ParseRejectsDegenerateBox) {
	const std::string resp = openAiEnvelope(
	    R"({"found":true,"label":"x","bbox_2d":[500,500,500,500],"confidence":0.9})");
	const VisionAiBox box = VisionAi::parseLocateResponse(resp, 1000, 500);
	EXPECT_FALSE(box.found);
	EXPECT_NE(VisionAi::lastError().find("degenerate"), std::string::npos);
}

TEST(VisionAiLocateProtocol, ParseRejectsInvalidFrameSize) {
	const std::string resp = openAiEnvelope(
	    R"({"found":true,"label":"x","bbox_2d":[0,0,100,100],"confidence":0.9})");
	const VisionAiBox box = VisionAi::parseLocateResponse(resp, 0, 0);
	EXPECT_FALSE(box.found);
	EXPECT_NE(VisionAi::lastError().find("frame size"), std::string::npos);
}

TEST(VisionAiLocateProtocol, LocateWithoutConfigFailsWithHint) {
	VisionAi::reset();
	const VisionAiBox box = VisionAi::locate("登录按钮");  // i18n-keep
	EXPECT_FALSE(box.found);
	EXPECT_NE(VisionAi::lastError().find("aiSetup"), std::string::npos);
}

// ========== frame injection (Android captureFrame adaptation surface) ==========
// Injected state that reset does not clear -- each case carries its own reset guard against cross-case pollution

class VisionAiFrameProviderEnv : public ::testing::Test {
protected:
	void SetUp() override { VisionAi::reset(); }
	void TearDown() override {
		VisionAi::setFrameProvider(nullptr);
		VisionAi::reset();
	}
};

TEST_F(VisionAiFrameProviderEnv, InjectedProviderDrivesLocateCapture) {
	VisionAiConfig cfg;
	// Port 1 instantly rejects: verify the frame chain does not make a network call
	cfg.baseUrl = "http://127.0.0.1:1";
	cfg.model = "test-model";
	cfg.apiKey = "sk-test";
	cfg.timeoutSeconds = 2;
	VisionAi::setup(cfg);

	int calls = 0;
	int seenW = -1;
	int seenH = -1;
	VisionAi::setFrameProvider([&](const Rect& region) {
		++calls;
		seenW = region.width;
		seenH = region.height;
		return std::make_unique<Bitmap>(4, 2);
	});

	const VisionAiBox box = VisionAi::locate("按钮", Rect(1, 2, 3, 4));  // i18n-keep
	EXPECT_EQ(calls, 1);
	// region passed verbatim to the injected provider (empty region = full-screen semantics on the provider side)
	EXPECT_EQ(seenW, 3);
	EXPECT_EQ(seenH, 4);
	// Injected frame size enters the parse chain; HTTP rejection -> found=false + distinguishable error
	EXPECT_FALSE(box.found);
	EXPECT_FALSE(VisionAi::lastError().empty());
}

TEST_F(VisionAiFrameProviderEnv, ProviderNotCalledWithoutConfig) {
	int calls = 0;
	VisionAi::setFrameProvider([&](const Rect&) {
		++calls;
		return std::make_unique<Bitmap>(4, 2);
	});
	const VisionAiBox box = VisionAi::locate("按钮");  // i18n-keep
	EXPECT_FALSE(box.found);
	EXPECT_EQ(calls, 0); // Short-circuited before frame capture when unconfigured
	EXPECT_NE(VisionAi::lastError().find("aiSetup"), std::string::npos);
}

// ========== batch element recognition (aiElements) protocol pure functions ==========

TEST(VisionAiElementsProtocol, BuildElementsRequestBodyShape) {
	const std::string body = VisionAi::buildElementsRequestBody(
	    "qwen2.5-vl:7b", "按钮", "QUJD");  // i18n-keep
	ASSERT_FALSE(body.empty());
	EXPECT_NE(body.find("\"model\":\"qwen2.5-vl:7b\""), std::string::npos);
	EXPECT_NE(body.find("data:image/jpeg;base64,QUJD"), std::string::npos);
	EXPECT_NE(body.find("按钮"), std::string::npos);  // i18n-keep
	EXPECT_NE(body.find("elements"), std::string::npos);
	EXPECT_NE(body.find("bbox_2d"), std::string::npos);
	auto root = nlohmann::json::parse(body);
	ASSERT_EQ(root["messages"].size(), 1u);
	EXPECT_EQ(root["messages"][0]["role"], "user");
}

TEST(VisionAiElementsProtocol, BuildElementsRequestBodyListsAllWhenDescEmpty) {
	// desc empty = list all interactive elements (prompt task segment switches)
	const std::string body = VisionAi::buildElementsRequestBody("m", "", "QUJD");
	EXPECT_NE(body.find("ALL interactive UI elements"), std::string::npos);
}

TEST(VisionAiElementsProtocol, ParseElementsBatch) {
	// Normalization: [0,0,500,500] -> 1000x500 frame [0,0,500,250];
	// [500,500,1000,1000] → [500,250,500,250]
	const std::string resp = openAiEnvelope(
	    R"({"found":true,"elements":[{"label":"登录","bbox_2d":[0,0,500,500],"confidence":0.9},)"  // i18n-keep
	    R"({"label":"取消","bbox_2d":[500,500,1000,1000],"confidence":0.6}]})");  // i18n-keep
	const std::vector<VisionAiElement> elems =
	    VisionAi::parseElementsResponse(resp, 1000, 500);
	ASSERT_EQ(elems.size(), 2u);
	EXPECT_EQ(elems[0].label, "登录");  // i18n-keep
	EXPECT_EQ(elems[0].x, 0);
	EXPECT_EQ(elems[0].y, 0);
	EXPECT_EQ(elems[0].w, 500);
	EXPECT_EQ(elems[0].h, 250);
	EXPECT_DOUBLE_EQ(elems[0].confidence, 0.9);
	EXPECT_EQ(elems[1].label, "取消");  // i18n-keep
	EXPECT_EQ(elems[1].x, 500);
	EXPECT_EQ(elems[1].y, 250);
	EXPECT_EQ(elems[1].w, 500);
	EXPECT_EQ(elems[1].h, 250);
	EXPECT_TRUE(VisionAi::lastError().empty());
}

TEST(VisionAiElementsProtocol, ParseElementsEmptyBatchNotFound) {
	const std::string resp = openAiEnvelope(R"({"found":false,"elements":[]})");
	const std::vector<VisionAiElement> elems =
	    VisionAi::parseElementsResponse(resp, 1000, 500);
	EXPECT_TRUE(elems.empty());
	// Model explicitly reports no match = normal empty batch (lastError stays empty, distinct from failure)
	EXPECT_TRUE(VisionAi::lastError().empty());
}

TEST(VisionAiElementsProtocol, ParseElementsSkipsBadItemsKeepsGood) {
	// A bad entry (missing bbox / degenerate zero size / invalid length) is skipped without discarding the batch
	const std::string resp = openAiEnvelope(
	    R"({"found":true,"elements":[)"
	    R"({"label":"ok","bbox_2d":[0,0,1000,1000],"confidence":0.8},)"
	    R"({"label":"nobbox","confidence":0.5},)"
	    R"({"label":"degenerate","bbox_2d":[500,500,500,500],"confidence":0.5},)"
	    R"({"label":"shortbbox","bbox_2d":[1,2,3]}]})");
	const std::vector<VisionAiElement> elems =
	    VisionAi::parseElementsResponse(resp, 640, 480);
	ASSERT_EQ(elems.size(), 1u);
	EXPECT_EQ(elems[0].label, "ok");
	EXPECT_TRUE(VisionAi::lastError().empty());
}

TEST(VisionAiElementsProtocol, ParseElementsRejectsFoundWithoutArray) {
	const std::string resp = openAiEnvelope(R"({"found":true})");
	const std::vector<VisionAiElement> elems =
	    VisionAi::parseElementsResponse(resp, 1000, 500);
	EXPECT_TRUE(elems.empty());
	EXPECT_NE(VisionAi::lastError().find("elements"), std::string::npos);
}

TEST(VisionAiElementsProtocol, ParseElementsRejectsBadJson) {
	const std::vector<VisionAiElement> elems =
	    VisionAi::parseElementsResponse("garbage", 1000, 500);
	EXPECT_TRUE(elems.empty());
	EXPECT_FALSE(VisionAi::lastError().empty());
}

TEST(VisionAiElementsProtocol, ParseElementsStripsFence) {
	const std::string content =
	    "```json\n"
	    + std::string(
	        R"({"found":true,"elements":[{"label":"btn","bbox_2d":[100,100,300,300],"confidence":0.9}]})")
	    + "\n```";
	const std::string payload = nlohmann::json(content).dump();
	const std::vector<VisionAiElement> elems =
	    VisionAi::parseElementsResponse(openAiEnvelope(payload), 1000, 1000);
	ASSERT_EQ(elems.size(), 1u);
	EXPECT_EQ(elems[0].x, 100);
	EXPECT_EQ(elems[0].w, 200);
}

TEST_F(VisionAiFrameProviderEnv, ElementsInjectedProviderDrivesCapture) {
	VisionAiConfig cfg;
	// Port 1 instantly rejects: verify the frame chain does not make a network call
	cfg.baseUrl = "http://127.0.0.1:1";
	cfg.model = "test-model";
	cfg.timeoutSeconds = 2;
	VisionAi::setup(cfg);
	int calls = 0;
	VisionAi::setFrameProvider([&](const Rect&) {
		++calls;
		return std::make_unique<Bitmap>(4, 2);
	});
	const std::vector<VisionAiElement> elems = VisionAi::elements("");
	EXPECT_EQ(calls, 1); // Injected provider drives frame capture (same path as Android)
	EXPECT_TRUE(elems.empty());
	EXPECT_FALSE(VisionAi::lastError().empty()); // HTTP rejection is distinguishable
}

TEST_F(VisionAiFrameProviderEnv, ElementsWithoutConfigShortCircuits) {
	int calls = 0;
	VisionAi::setFrameProvider([&](const Rect&) {
		++calls;
		return std::make_unique<Bitmap>(4, 2);
	});
	const std::vector<VisionAiElement> elems = VisionAi::elements("按钮");  // i18n-keep
	EXPECT_TRUE(elems.empty());
	EXPECT_EQ(calls, 0); // Short-circuited before frame capture when unconfigured
	EXPECT_NE(VisionAi::lastError().find("aiSetup"), std::string::npos);
}

// ========== local ONNX provider (setupLocal failure path) ==========
//
// The success path requires a real onnxruntime session + loadable model files, outside the gate (same
// discipline as the HTTP provider in vision_ai_test). The failure path has consistent semantics in
// ML and non-ML builds (false + lastError, isLocalMode not set); both can be verified.

TEST(VisionAiLocalMode, SetupLocalFailsWhenModelMissing) {
	VisionAi::reset();
	VisionAiLocalConfig cfg;
	cfg.modelPath = "/nonexistent/wingman-test-model.onnx";
	cfg.labels = {"button"};
	EXPECT_FALSE(VisionAi::setupLocal(cfg));
	EXPECT_FALSE(VisionAi::isLocalMode());
	EXPECT_FALSE(VisionAi::lastError().empty());
}

TEST(VisionAiLocalMode, SetupLocalFailsWhenPathEmpty) {
	VisionAi::reset();
	VisionAiLocalConfig cfg; // Empty modelPath: ML build reports empty path, non-ML reports missing dependency
	EXPECT_FALSE(VisionAi::setupLocal(cfg));
	EXPECT_FALSE(VisionAi::isLocalMode());
	EXPECT_FALSE(VisionAi::lastError().empty());
}

TEST(VisionAiLocalMode, ResetClearsLocalModeState) {
	VisionAi::reset();
	EXPECT_FALSE(VisionAi::isLocalMode());
	EXPECT_FALSE(VisionAi::isConfigured());
	EXPECT_TRUE(VisionAi::lastError().empty()); // Reset clears both state and error surface
}

} // namespace
