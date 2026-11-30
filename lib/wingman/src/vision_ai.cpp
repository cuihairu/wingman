#include "wingman/vision_ai.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <optional>

#include <nlohmann/json.hpp>
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>

#include "wingman/crypt.hpp"
#include "wingman/http.hpp"
#if defined(WINGMAN_ENABLE_ML)
#include "wingman/ml.hpp"
#endif

namespace wingman {
namespace {

std::mutex s_mutex;
VisionAiConfig s_config;
bool s_configured = false;
VisionAi::FrameProvider s_frameProvider;
std::string s_lastError;

constexpr int kJpegQuality = 82; // same parameters as the remote screenshot (android_screenshot.cpp)

#if defined(WINGMAN_ENABLE_ML)
// Local ONNX detection provider state (mutually exclusive with the HTTP config; routed by the s_localMode flag)
std::unique_ptr<ModelEngine> s_localEngine;
std::vector<std::string> s_localLabels;
float s_localMinConfidence = 0.5f;
bool s_localMode = false;
#endif

void setError(const std::string& msg) {
	s_lastError = msg;
}

/// Bitmap(BGRA) → JPEG bytes (same channel reorder as bitmapToMat, vision.cpp:20).
std::vector<uint8_t> encodeJpeg(const Bitmap& bitmap) {
	cv::Mat rgba(bitmap.getHeight(), bitmap.getWidth(), CV_8UC4,
	             const_cast<uint8_t*>(bitmap.getData()), bitmap.getWidth() * 4);
	cv::Mat bgr;
	cv::cvtColor(rgba, bgr, cv::COLOR_BGRA2BGR);
	std::vector<uint8_t> out;
	cv::imencode(".jpg", bgr, out, {cv::IMWRITE_JPEG_QUALITY, kJpegQuality});
	return out;
}

/// provider response → model reply JSON object (fault-tolerant extraction shared by
/// locate/elements): OpenAI envelope choices[0].message.content or a bare object; when
/// content is a string, strip fences/noise and take from the first '{' to the last
/// '}'. On failure set lastError and return nullopt.
std::optional<nlohmann::json> extractReplyObject(const nlohmann::json& root) {
	nlohmann::json content = root;
	if (root.contains("choices") && root["choices"].is_array() && !root["choices"].empty()) {
		content = root["choices"][0]["message"]["content"];
	}
	if (content.is_string()) {
		const std::string text = content.get<std::string>();
		const auto first = text.find('{');
		const auto last = text.rfind('}');
		if (first == std::string::npos || last == std::string::npos || last < first) {
			setError("vision-ai: no JSON object in model reply");
			return std::nullopt;
		}
		return nlohmann::json::parse(text.substr(first, last - first + 1));
	}
	if (content.is_object()) {
		return content;
	}
	setError("vision-ai: unexpected content type in response");
	return std::nullopt;
}

/// Capture a frame (injected provider takes priority; executed outside the lock to avoid
/// holding the config lock across the capture JNI round trip)
std::unique_ptr<Bitmap> captureFrameUnlocked(const Rect& region) {
	VisionAi::FrameProvider provider;
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		provider = s_frameProvider;
	}
	return provider ? provider(region)
	                : (region.width > 0 && region.height > 0
	                       ? Screen::capture(region)
	                       : Screen::capture());
}

/// Closed-loop shared stage 1: config check + frame capture (injected provider first, outside
/// the lock) + JPEG encoding. Any step failing sets lastError and returns false.
bool prepareProviderFrame(const Rect& region,
                          VisionAiConfig& outCfg,
                          std::unique_ptr<Bitmap>& outFrame,
                          std::vector<uint8_t>& outJpeg) {
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		if (!s_configured) {
			setError("vision-ai: provider not configured (call vision.aiSetup first)");
			return false;
		}
		outCfg = s_config;
	}
	outFrame = captureFrameUnlocked(region);
	if (!outFrame || outFrame->getWidth() <= 0 || outFrame->getHeight() <= 0) {
		setError("vision-ai: screen capture failed");
		return false;
	}
	outJpeg = encodeJpeg(*outFrame);
	if (outJpeg.empty()) {
		setError("vision-ai: jpeg encode failed");
		return false;
	}
	return true;
}

/// Closed-loop shared stage 2: POST {baseUrl}/chat/completions (Authorization/timeout taken from
/// the config)
HttpResponse postChatCompletions(const VisionAiConfig& cfg, const std::string& requestBody) {
	HttpClient client;
	client.setDefaultHeader("Authorization", "Bearer " + cfg.apiKey);
	client.setDefaultTimeout(cfg.timeoutSeconds > 0 ? cfg.timeoutSeconds : 60);
	HttpOptions options;
	options.timeout = cfg.timeoutSeconds > 0 ? cfg.timeoutSeconds : 60;
	options.headers["Content-Type"] = "application/json";
	const std::string url = cfg.baseUrl + "/chat/completions";
	return client.post(url, requestBody, options);
}

/// 0-1000 normalized bbox → pixels (x/y is the top-left corner, w/h non-negative).
/// Returns false for an invalid frame size or a degenerate bbox (zero width/height).
bool normalizedBboxToPixels(const nlohmann::json& b, int frameWidth, int frameHeight,
                            int& outX, int& outY, int& outW, int& outH) {
	if (frameWidth <= 0 || frameHeight <= 0) {
		return false;
	}
	const double x1 = b[0].get<double>();
	const double y1 = b[1].get<double>();
	const double x2 = b[2].get<double>();
	const double y2 = b[3].get<double>();
	const int px1 = static_cast<int>(x1 * frameWidth / 1000.0);
	const int py1 = static_cast<int>(y1 * frameHeight / 1000.0);
	const int px2 = static_cast<int>(x2 * frameWidth / 1000.0);
	const int py2 = static_cast<int>(y2 * frameHeight / 1000.0);
	outX = std::max(0, std::min(px1, px2));
	outY = std::max(0, std::min(py1, py2));
	outW = std::abs(px2 - px1);
	outH = std::abs(py2 - py1);
	return outW > 0 && outH > 0;
}

#if defined(WINGMAN_ENABLE_ML)
/// Bitmap(BGRA) → BGR packed (input layout expected by Tensor::fromImage)
std::vector<uint8_t> toBgrPacked(const Bitmap& bitmap) {
	std::vector<uint8_t> out(static_cast<size_t>(bitmap.getWidth())
	                         * bitmap.getHeight() * 3);
	const uint8_t* src = bitmap.getData();
	const size_t pixels = out.size() / 3;
	for (size_t i = 0; i < pixels; ++i) {
		out[i * 3 + 0] = src[i * 4 + 0]; // B
		out[i * 3 + 1] = src[i * 4 + 1]; // G
		out[i * 3 + 2] = src[i * 4 + 2]; // R
	}
	return out;
}

/// Case-insensitive bidirectional substring match between desc and label (empty desc matches all)
bool labelMatches(const std::string& label, const std::string& desc) {
	if (desc.empty()) {
		return true;
	}
	const auto lower = [](std::string s) {
		std::transform(s.begin(), s.end(), s.begin(),
		               [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return s;
	};
	const std::string l = lower(label);
	const std::string d = lower(desc);
	return l.find(d) != std::string::npos || d.find(l) != std::string::npos;
}

/// Shared stage of the local detection path: frame capture → ModelHelpers::detectObjects →
/// desc filtering. outLabels returns the label list used this time (for filling in labels).
/// On failure set lastError and return false.
bool detectLocal(const std::string& desc, const Rect& region,
                 std::vector<ModelHelpers::Detection>& out,
                 std::vector<std::string>& outLabels) {
	ModelEngine* engine = nullptr;
	float minConf = 0.5f;
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		engine = s_localEngine.get();
		minConf = s_localMinConfidence;
		outLabels = s_localLabels;
	}
	if (!engine || !engine->isModelLoaded()) {
		setError("vision-ai: local engine not loaded");
		return false;
	}
	const auto frame = captureFrameUnlocked(region);
	if (!frame || frame->getWidth() <= 0 || frame->getHeight() <= 0) {
		setError("vision-ai: screen capture failed");
		return false;
	}
	const auto inputInfo = engine->getInputInfo();
	const std::string inputName =
	    inputInfo.empty() ? std::string{} : inputInfo[0].first;
	const auto bgr = toBgrPacked(*frame);
	out = ModelHelpers::detectObjects(*engine, inputName, bgr.data(),
	                                  frame->getWidth(), frame->getHeight(),
	                                  minConf, 0.45f);
	// desc filtering: an out-of-range classId is treated as no match and dropped
	// (missing labels fall back to class_N)
	std::vector<ModelHelpers::Detection> filtered;
	for (const auto& det : out) {
		const std::string label =
		    det.classId >= 0 && static_cast<size_t>(det.classId) < outLabels.size()
		        ? outLabels[det.classId]
		        : ("class_" + std::to_string(det.classId));
		if (labelMatches(label, desc)) {
			filtered.push_back(det);
		}
	}
	out = std::move(filtered);
	return true;
}

VisionAiBox toBox(const ModelHelpers::Detection& det) {
	VisionAiBox box;
	box.found = true;
	box.x = static_cast<int>(det.x);
	box.y = static_cast<int>(det.y);
	box.w = static_cast<int>(det.width);
	box.h = static_cast<int>(det.height);
	box.confidence = det.confidence;
	return box;
}
#endif // WINGMAN_ENABLE_ML

} // namespace

void VisionAi::setFrameProvider(FrameProvider provider) {
	std::lock_guard<std::mutex> lock(s_mutex);
	s_frameProvider = std::move(provider);
}

void VisionAi::setup(const VisionAiConfig& cfg) {
	std::lock_guard<std::mutex> lock(s_mutex);
	s_config = cfg;
	s_configured = true;
#if defined(WINGMAN_ENABLE_ML)
	s_localMode = false; // the later caller wins: HTTP config switches back to the default path
#endif
}

bool VisionAi::setupLocal(const VisionAiLocalConfig& cfg) {
#if defined(WINGMAN_ENABLE_ML)
	if (cfg.modelPath.empty()) {
		setError("vision-ai: local model path is empty");
		return false;
	}
	auto engine = std::make_unique<ModelEngine>();
	if (!engine->loadModel(cfg.modelPath)) {
		setError("vision-ai: failed to load local model: " + cfg.modelPath);
		return false;
	}
	std::lock_guard<std::mutex> lock(s_mutex);
	s_localEngine = std::move(engine);
	s_localLabels = cfg.labels;
	s_localMinConfidence = cfg.minConfidence > 0.0f ? cfg.minConfidence : 0.5f;
	s_localMode = true;
	s_configured = true; // local mode also counts as configured (isConfigured covers both forms)
	return true;
#else
	(void)cfg;
	setError("vision-ai: local ONNX provider requires ML support "
	         "(build with WINGMAN_ENABLE_ML)");
	return false;
#endif
}

bool VisionAi::isLocalMode() {
#if defined(WINGMAN_ENABLE_ML)
	std::lock_guard<std::mutex> lock(s_mutex);
	return s_localMode;
#else
	return false;
#endif
}

void VisionAi::reset() {
	std::lock_guard<std::mutex> lock(s_mutex);
	s_config = VisionAiConfig{};
	s_configured = false;
	s_lastError.clear();
#if defined(WINGMAN_ENABLE_ML)
	if (s_localEngine) {
		s_localEngine->unloadModel();
		s_localEngine.reset();
	}
	s_localLabels.clear();
	s_localMinConfidence = 0.5f;
	s_localMode = false;
#endif
}

bool VisionAi::isConfigured() {
	std::lock_guard<std::mutex> lock(s_mutex);
	return s_configured;
}

VisionAiConfig VisionAi::config() {
	std::lock_guard<std::mutex> lock(s_mutex);
	VisionAiConfig masked = s_config;
	masked.apiKey.clear(); // do not expose the plaintext key through this interface
	return masked;
}

bool VisionAi::hasApiKey() {
	std::lock_guard<std::mutex> lock(s_mutex);
	return !s_config.apiKey.empty();
}

std::string VisionAi::lastError() {
	std::lock_guard<std::mutex> lock(s_mutex);
	return s_lastError;
}

std::string VisionAi::buildLocateRequestBody(const std::string& model,
                                             const std::string& desc,
                                             const std::string& jpegBase64) {
	nlohmann::json prompt = nlohmann::json::array({
	    nlohmann::json{{"type", "text"},
	                   {"text", "You are a UI element locator for automation. "
	                            "Locate the following target on the screenshot: " +
	                               desc +
	                               ". Reply with ONLY a JSON object, no markdown fences, "
	                            "no extra text: {\"found\": <bool>, \"label\": <string>, "
	                            "\"bbox_2d\": [x1, y1, x2, y2], \"confidence\": <0-1>}. "
	                            "All coordinates are normalized to 0-1000 relative to the "
	                            "image, origin at top-left. If the target is absent, "
	                            "return found=false and zeros."}},
	    nlohmann::json{{"type", "image_url"},
	                   {"image_url",
	                    nlohmann::json{{"url", "data:image/jpeg;base64," + jpegBase64}}}},
	});
	nlohmann::json body = {
	    {"model", model},
	    {"messages", nlohmann::json::array({nlohmann::json{{"role", "user"}, {"content", prompt}}})},
	    {"temperature", 0},
	};
	return body.dump();
}

VisionAiBox VisionAi::parseLocateResponse(const std::string& responseBody,
                                          int frameWidth,
                                          int frameHeight) {
	VisionAiBox box;
	setError("");
	try {
		auto root = nlohmann::json::parse(responseBody);
		const auto objOpt = extractReplyObject(root);
		if (!objOpt) {
			return box;
		}
		const nlohmann::json& obj = *objOpt;
		box.found = obj.value("found", false);
		box.label = obj.value("label", "");
		box.confidence = obj.value("confidence", 0.0);
		if (box.found) {
			if (!obj.contains("bbox_2d") || !obj["bbox_2d"].is_array()
			    || obj["bbox_2d"].size() != 4) {
				setError("vision-ai: found=true but bbox_2d missing/invalid");
				box.found = false;
				return box;
			}
			// 0-1000 normalized → pixels; treat an invalid frame size or degenerate bbox as failure
			if (!normalizedBboxToPixels(obj["bbox_2d"], frameWidth, frameHeight,
			                            box.x, box.y, box.w, box.h)) {
				if (frameWidth <= 0 || frameHeight <= 0) {
					setError("vision-ai: invalid frame size");
				} else {
					setError("vision-ai: degenerate bbox (zero width/height)");
				}
				box.found = false;
			}
		}
	} catch (const nlohmann::json::exception& e) {
		box = VisionAiBox{};
		setError(std::string("vision-ai: json parse failed: ") + e.what());
	}
	return box;
}

VisionAiBox VisionAi::locate(const std::string& desc, const Rect& region) {
	VisionAiBox box;
	setError("");
#if defined(WINGMAN_ENABLE_ML)
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		if (s_localMode) {
			std::vector<ModelHelpers::Detection> dets;
			std::vector<std::string> labels;
			if (!detectLocal(desc, region, dets, labels)) {
				return box;
			}
			if (dets.empty()) {
				return box; // normal miss (lastError stays empty)
			}
			// pick the one with the highest confidence
			const auto best = std::max_element(
			    dets.begin(), dets.end(),
			    [](const auto& a, const auto& b) { return a.confidence < b.confidence; });
			return toBox(*best);
		}
	}
#endif
	VisionAiConfig cfg;
	std::unique_ptr<Bitmap> frame;
	std::vector<uint8_t> jpeg;
	if (!prepareProviderFrame(region, cfg, frame, jpeg)) {
		return box;
	}

	const std::string requestBody =
	    buildLocateRequestBody(cfg.model, desc, crypt::base64Encode(jpeg));
	const HttpResponse resp = postChatCompletions(cfg, requestBody);
	if (!resp.isSuccess()) {
		setError("vision-ai: provider http " + std::to_string(resp.statusCode)
		         + (resp.error.empty() ? "" : (": " + resp.error)));
		return box;
	}
	return parseLocateResponse(resp.body, frame->getWidth(), frame->getHeight());
}

std::string VisionAi::buildElementsRequestBody(const std::string& model,
                                               const std::string& desc,
                                               const std::string& jpegBase64) {
	const std::string task = desc.empty()
	    ? "List ALL interactive UI elements visible on the screenshot "
	      "(buttons, text fields, links, list items)."
	    : "Locate all UI elements on the screenshot matching: " + desc + ".";
	nlohmann::json prompt = nlohmann::json::array({
	    nlohmann::json{{"type", "text"},
	                   {"text", "You are a UI element detector for automation. " +
	                               task +
	                               " Reply with ONLY a JSON object, no markdown fences, "
	                            "no extra text: {\"found\": <bool>, \"elements\": "
	                            "[{\"label\": <string>, \"bbox_2d\": [x1, y1, x2, y2], "
	                            "\"confidence\": <0-1>}]}. All coordinates are normalized "
	                            "to 0-1000 relative to the image, origin at top-left. "
	                            "If nothing matches, return found=false and an empty "
	                            "elements list."}},
	    nlohmann::json{{"type", "image_url"},
	                   {"image_url",
	                    nlohmann::json{{"url", "data:image/jpeg;base64," + jpegBase64}}}},
	});
	nlohmann::json body = {
	    {"model", model},
	    {"messages", nlohmann::json::array({nlohmann::json{{"role", "user"}, {"content", prompt}}})},
	    {"temperature", 0},
	};
	return body.dump();
}

std::vector<VisionAiElement> VisionAi::parseElementsResponse(const std::string& responseBody,
                                                             int frameWidth,
                                                             int frameHeight) {
	std::vector<VisionAiElement> out;
	setError("");
	try {
		auto root = nlohmann::json::parse(responseBody);
		const auto objOpt = extractReplyObject(root);
		if (!objOpt) {
			return out;
		}
		const nlohmann::json& obj = *objOpt;
		if (!obj.value("found", false)) {
			return out; // model explicitly reports no match: normal empty batch (lastError stays empty)
		}
		if (!obj.contains("elements") || !obj["elements"].is_array()) {
			setError("vision-ai: found=true but elements missing/not array");
			return out;
		}
		for (const auto& item : obj["elements"]) {
			// Skip individual bad items (not an object / missing or degenerate bbox) without
			// discarding the whole batch
			if (!item.is_object() || !item.contains("bbox_2d")
			    || !item["bbox_2d"].is_array() || item["bbox_2d"].size() != 4) {
				continue;
			}
			VisionAiElement elem;
			elem.label = item.value("label", "");
			elem.confidence = item.value("confidence", 0.0);
			if (!normalizedBboxToPixels(item["bbox_2d"], frameWidth, frameHeight,
			                            elem.x, elem.y, elem.w, elem.h)) {
				continue;
			}
			out.push_back(std::move(elem));
		}
	} catch (const nlohmann::json::exception& e) {
		out.clear();
		setError(std::string("vision-ai: json parse failed: ") + e.what());
	}
	return out;
}

std::vector<VisionAiElement> VisionAi::elements(const std::string& desc, const Rect& region) {
	std::vector<VisionAiElement> out;
	setError("");
#if defined(WINGMAN_ENABLE_ML)
	{
		std::lock_guard<std::mutex> lock(s_mutex);
		if (s_localMode) {
			std::vector<ModelHelpers::Detection> dets;
			std::vector<std::string> labels;
			if (!detectLocal(desc, region, dets, labels)) {
				return out;
			}
			out.reserve(dets.size());
			for (const auto& det : dets) {
				VisionAiElement elem;
				if (det.classId >= 0 && static_cast<size_t>(det.classId) < labels.size()) {
					elem.label = labels[det.classId];
				}
				elem.x = static_cast<int>(det.x);
				elem.y = static_cast<int>(det.y);
				elem.w = static_cast<int>(det.width);
				elem.h = static_cast<int>(det.height);
				elem.confidence = det.confidence;
				out.push_back(std::move(elem));
			}
			return out;
		}
	}
#endif
	VisionAiConfig cfg;
	std::unique_ptr<Bitmap> frame;
	std::vector<uint8_t> jpeg;
	if (!prepareProviderFrame(region, cfg, frame, jpeg)) {
		return out;
	}

	const std::string requestBody =
	    buildElementsRequestBody(cfg.model, desc, crypt::base64Encode(jpeg));
	const HttpResponse resp = postChatCompletions(cfg, requestBody);
	if (!resp.isSuccess()) {
		setError("vision-ai: provider http " + std::to_string(resp.statusCode)
		         + (resp.error.empty() ? "" : (": " + resp.error)));
		return out;
	}
	return parseElementsResponse(resp.body, frame->getWidth(), frame->getHeight());
}

} // namespace wingman
