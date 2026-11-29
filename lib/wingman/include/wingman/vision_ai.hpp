#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "screen.hpp"

namespace wingman {

/// Config for the AI vision provider (the C++ face of the vision module's aiSetup).
///
/// The endpoint is expected to be an OpenAI-compatible chat.completions (same shape for cloud
/// APIs and local inference services such as Ollama/vLLM's /v1); baseUrl goes up to /v1. apiKey
/// is the decrypted plaintext and lives only in memory -- this class never persists it or logs it
/// (see vision.md for the credential encryption surface: the config side stores
/// crypto.encryptAES ciphertext, and aiSetup passes in the ciphertext plus passphrase, decrypted
/// here).
struct VisionAiConfig {
	std::string baseUrl;
	std::string model;
	std::string apiKey;
	int timeoutSeconds = 60;
};

/// Config for the local ONNX detection provider (the C++ face of the vision module's
/// aiSetupLocal).
///
/// Effective only in WINGMAN_ENABLE_ML builds: the model is an ONNX detection model loadable by
/// this repo's ml module ModelEngine (YOLOv5/v8 export convention, ml.hpp detectObjects); labels
/// is a classId-to-name table, and desc matching is a case-insensitive bidirectional substring.
/// When ML is not built, setupLocal always fails (the binding layer returns false; no fallback and
/// no silent switch to HTTP).
struct VisionAiLocalConfig {
	std::string modelPath;
	std::vector<std::string> labels;
	float minConfidence = 0.5f;
};

/// One locate result: bbox is in frame pixel coordinates (x/y = top-left, w/h = size).
struct VisionAiBox {
	bool found = false;
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
	double confidence = 0.0;
	std::string label;
};

/// One item in a batch element-recognition result (coordinate and confidence semantics match
/// VisionAiBox; no found flag -- an empty batch is expressed by the sequence returned from
/// elements() itself).
struct VisionAiElement {
	std::string label;
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
	double confidence = 0.0;
};

/// AI vision recognition (available in WINGMAN_ENABLE_VISION builds; stub builds return a
/// not-built error).
///
/// Pipeline: Screen::capture frame -> JPEG (quality 82, same parameters as remote screenshots) ->
/// base64 data URL -> OpenAI-compatible chat.completions -> model returns
/// {"found":bool,"label":str,"bbox_2d":[x1,y1,x2,y2],"confidence":0-1}
/// (bbox_2d is in 0-1000 normalized coordinates, converted to pixels using the frame size at
/// parse time).
/// Shared surface: the desktop runtime and the Android tenant (track A) connect via the same
/// protocol.
class VisionAi {
public:
	/// Frame capture injection (wiring layer, separate from the config data surface): an empty
	/// region means the full screen.
	/// No injection by default (empty) -> capture goes through Screen::capture; the Android tenant
	/// injects a captureFrame adapter in registerAndroidApis -- under the NDK, Screen::capture has
	/// no wiring (common-layer platform macros are frozen), so the same provider path reuses the
	/// captureFrame bitmap (see the "AI vision recognition" section of android-agent-design).
	/// Pass nullptr to reset.
	using FrameProvider = std::function<std::unique_ptr<Bitmap>(const Rect& region)>;

	/// Sets the frame provider (process-wide; independent of the setup config, reset does not
	/// clear the injection).
	static void setFrameProvider(FrameProvider provider);

	/// Writes configuration (process-wide in memory; repeated setup replaces it entirely).
	static void setup(const VisionAiConfig& cfg);

	/// Switches to the local ONNX detection provider (mutually exclusive with setup's HTTP
	/// provider; the later call wins; reset clears both). A model load failure returns false
	/// without affecting existing config. Always false when WINGMAN_ENABLE_ML is not built.
	static bool setupLocal(const VisionAiLocalConfig& cfg);

	/// Whether local detection mode is currently active (after a successful setupLocal, before
	/// setup/reset).
	static bool isLocalMode();

	/// Clears configuration (for tests and "disconnect provider"; clears both local mode and HTTP
	/// config).
	static void reset();

	static bool isConfigured();

	/// Snapshot of the current config (apiKey is masked into a hasKey flag; plaintext never leaves
	/// this interface).
	static VisionAiConfig config();
	static bool hasApiKey();

	/// Builds an OpenAI-compatible locate request body (pure function, unit-test surface).
	/// The prompt requires the model to reply with only a JSON object; coordinates are normalized
	/// to 0-1000 (Qwen-VL bbox_2d style), independent of frame size -- the conversion happens
	/// only on the parse side.
	static std::string buildLocateRequestBody(const std::string& model,
	                                          const std::string& desc,
	                                          const std::string& jpegBase64);

	/// Parses a provider response (pure function, unit-test surface).
	/// Tolerates ```json fences and surrounding noise; invalid JSON / missing fields / out-of-range
	/// coordinates all yield found=false (recognition failure and "not found" look the same at the
	/// call site; error details go through lastError()).
	static VisionAiBox parseLocateResponse(const std::string& responseBody,
	                                       int frameWidth,
	                                       int frameHeight);

	/// Full loop: capture frame (empty region = full screen) -> provider -> pixel bbox.
	/// Provider not configured / vision build disabled / HTTP failure / parse failure:
	/// found=false and lastError() gives a distinguishable reason.
	static VisionAiBox locate(const std::string& desc, const Rect& region = Rect());

	/// Builds a batch element-recognition request body (pure function, unit-test surface). An
	/// empty desc lists all interactive elements; a non-empty desc filters elements matching the
	/// description. The protocol requires the model to reply with only a JSON object:
	/// {"found":bool,"elements":[{"label":str,"bbox_2d":[x1,y1,x2,y2],
	/// "confidence":0-1}]} (bbox_2d is normalized to 0-1000, same as locate).
	static std::string buildElementsRequestBody(const std::string& model,
	                                            const std::string& desc,
	                                            const std::string& jpegBase64);

	/// Parses a batch element response (pure function, unit-test surface). Error tolerance matches
	/// parseLocateResponse (fences / noise / choices wrapping / content object shapes); bad JSON or
	/// found=false returns an empty batch; a missing/degenerate bbox on an individual element only
	/// skips that item, not the whole batch.
	static std::vector<VisionAiElement> parseElementsResponse(const std::string& responseBody,
	                                                          int frameWidth,
	                                                          int frameHeight);

	/// Full loop: capture frame (empty region = full screen) -> provider -> a list of pixel bboxes.
	/// Failure semantics match locate: returns an empty batch and lastError() gives a
	/// distinguishable reason (a successful parse with no matching on-screen elements is a
	/// legitimate empty batch, with an empty lastError).
	static std::vector<VisionAiElement> elements(const std::string& desc,
	                                             const Rect& region = Rect());

	/// Reason for the most recent locate failure (cleared on success).
	static std::string lastError();
};

} // namespace wingman
