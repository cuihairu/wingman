// MCP tools implementation (7 tools). No platform macros at the call surface: platform
// differences appear only in screen_shot's vision build branch and in the runtime fallback of the
// production singleton (no UIA factory on Linux -> explicit "not supported" error). Windows CI
// (the sole codecov data source) compiles this whole file.
#include "wingman/mcp/mcp_tools.hpp"

#include "wingman/process.hpp"
#include "wingman/screen.hpp"
#include "wingman/script_manager.hpp"
#include "wingman/ui_automation.hpp"
#include "wingman/window.hpp"

#include "wingman/platform/input_factory.hpp"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#ifdef WINGMAN_ENABLE_VISION
#include <opencv2/opencv.hpp>

#include "wingman/crypt.hpp"
#endif

namespace wingman::mcp {

namespace {

// ========== Common shapes ==========

nlohmann::json textContent(const nlohmann::json& payload) {
    return {{"type", "text"}, {"text", payload.dump()}};
}

nlohmann::json textResult(nlohmann::json payload) {
    return {{"content", nlohmann::json::array({textContent(std::move(payload))})}};
}

nlohmann::json errorResult(const std::string& message) {
    return {
        {"content", nlohmann::json::array({textContent({{"error", message}})})},
        {"isError", true},
    };
}

// ========== UIA ==========

// UIARole -> string (full enumeration; the repo has no ready-made helper, and the LLM consumer
// wants names, not integers).
const char* roleToString(UIARole role) {
    switch (role) {
        case UIARole::Unknown: return "Unknown";
        case UIARole::Window: return "Window";
        case UIARole::Button: return "Button";
        case UIARole::TextBox: return "TextBox";
        case UIARole::CheckBox: return "CheckBox";
        case UIARole::RadioButton: return "RadioButton";
        case UIARole::ComboBox: return "ComboBox";
        case UIARole::ListBox: return "ListBox";
        case UIARole::ListItem: return "ListItem";
        case UIARole::Menu: return "Menu";
        case UIARole::MenuItem: return "MenuItem";
        case UIARole::Table: return "Table";
        case UIARole::Tree: return "Tree";
        case UIARole::TreeItem: return "TreeItem";
        case UIARole::Hyperlink: return "Hyperlink";
        case UIARole::Image: return "Image";
        case UIARole::Slider: return "Slider";
        case UIARole::Spinner: return "Spinner";
        case UIARole::ProgressBar: return "ProgressBar";
        case UIARole::Tab: return "Tab";
        case UIARole::TabItem: return "TabItem";
    }
    return "Unknown";
}

// String -> UIARole (the role parameter of uia_find; an unknown name maps to Unknown and the
// caller reports the error).
UIARole roleFromString(const std::string& name) {
    static const std::map<std::string, UIARole> table = {
        {"Unknown", UIARole::Unknown},
        {"Window", UIARole::Window},
        {"Button", UIARole::Button},
        {"TextBox", UIARole::TextBox},
        {"CheckBox", UIARole::CheckBox},
        {"RadioButton", UIARole::RadioButton},
        {"ComboBox", UIARole::ComboBox},
        {"ListBox", UIARole::ListBox},
        {"ListItem", UIARole::ListItem},
        {"Menu", UIARole::Menu},
        {"MenuItem", UIARole::MenuItem},
        {"Table", UIARole::Table},
        {"Tree", UIARole::Tree},
        {"TreeItem", UIARole::TreeItem},
        {"Hyperlink", UIARole::Hyperlink},
        {"Image", UIARole::Image},
        {"Slider", UIARole::Slider},
        {"Spinner", UIARole::Spinner},
        {"ProgressBar", UIARole::ProgressBar},
        {"Tab", UIARole::Tab},
        {"TabItem", UIARole::TabItem},
    };
    const auto it = table.find(name);
    return it != table.end() ? it->second : UIARole::Unknown;
}

// UIA element handle registry (same pattern as misc_modules.cpp: int handles increment from 1,
// 0 is invalid). The MCP session is single-threaded (McpServer::run's single-thread premise), so
// the registry is lock-free and grows only -- its lifetime matches the process and the server, and
// the leaked amount is bounded by the number of elements queried in a session.
std::map<int, std::shared_ptr<IUIAElement>>& elementRegistry() {
    static std::map<int, std::shared_ptr<IUIAElement>> registry;
    return registry;
}

int storeElement(const std::shared_ptr<IUIAElement>& element) {
    static std::atomic<int> nextId{0};
    const int id = ++nextId;
    elementRegistry()[id] = element;
    return id;
}

std::shared_ptr<IUIAElement> elementByHandle(int handle) {
    auto& registry = elementRegistry();
    const auto it = registry.find(handle);
    return it != registry.end() ? it->second : nullptr;
}

nlohmann::json boundsToJson(const Rect& bounds) {
    return {
        {"x", bounds.x},
        {"y", bounds.y},
        {"width", bounds.width},
        {"height", bounds.height},
    };
}

// Element JSON keys follow the misc_modules uia module convention (plus handle / role as a name).
nlohmann::json elementToJson(const std::shared_ptr<IUIAElement>& element,
                             bool withHandle, int depth = 0) {
    const auto info = element->getInfo();
    nlohmann::json node = {
        {"name", info.name},
        {"id", info.id},
        {"className", info.className},
        {"role", roleToString(info.role)},
        {"text", info.text},
        {"is_enabled", element->isEnabled()},
        {"is_visible", element->isVisible()},
        {"has_focus", element->hasFocus()},
        {"bounds", boundsToJson(info.bounds)},
    };
    if (withHandle) {
        node["handle"] = storeElement(element);
    }
    if (depth > 0) {
        nlohmann::json children = nlohmann::json::array();
        for (const auto& child : element->getChildren()) {
            if (child) {
                children.push_back(elementToJson(child, withHandle, depth - 1));
            }
        }
        node["children"] = std::move(children);
    }
    return node;
}

// Resolves the UIA backend: injected instance first (test mock), production goes through the
// wingman::uia() facade (lazy init is idempotent; the Linux factory returns nullptr ->
// initialize false -> explicit "not supported" error).
bool resolveUia(const ToolContext& ctx, std::string& error) {
    if (ctx.uiaManager != nullptr) {
        return true;
    }
    auto& facade = uia();
    if (!facade.initialize()) {
        error = "UI Automation is not supported on this platform";
        return false;
    }
    return true;
}

std::shared_ptr<IUIAElement> elementFromWindow(const ToolContext& ctx, uint64_t hwnd) {
    if (ctx.uiaManager != nullptr) {
        return ctx.uiaManager->getElementFromWindow(hwnd);
    }
    return uia().fromWindow(hwnd);
}

std::shared_ptr<IUIAElement> findElementBySelector(const ToolContext& ctx,
                                                   const UIASelector& selector) {
    if (ctx.uiaManager != nullptr) {
        return ctx.uiaManager->findElement(selector);
    }
    return uia().find(selector);
}

std::vector<std::shared_ptr<IUIAElement>> findAllByRole(const ToolContext& ctx, UIARole role) {
    if (ctx.uiaManager != nullptr) {
        return ctx.uiaManager->findAllByRole(role);
    }
    return uia().findAllByRole(role);
}

nlohmann::json uiaTreeTool(const ToolContext& ctx, const nlohmann::json& args) {
    std::string error;
    if (!resolveUia(ctx, error)) {
        return errorResult(error);
    }

    // Default window = the foreground window; a given title that cannot be found = explicit error
    // (never silently switch to the foreground).
    WindowHandle hwnd = 0;
    if (args.contains("window") && args.at("window").is_string()) {
        const auto title = args.at("window").get<std::string>();
        hwnd = Window::find(title);
        if (hwnd == 0) {
            return errorResult("window not found: " + title);
        }
    } else {
        hwnd = Window::getForeground();
    }

    const auto root = elementFromWindow(ctx, hwnd);
    if (!root) {
        // No element is a normal empty result (that window has no UIA tree), not an error.
        return textResult({{"window", hwnd}, {"elements", nlohmann::json::array()}});
    }
    return textResult({{"window", hwnd},
                       {"elements", elementToJson(root, /*withHandle=*/true, /*depth=*/3)}});
}

nlohmann::json uiaFindTool(const ToolContext& ctx, const nlohmann::json& args) {
    std::string error;
    if (!resolveUia(ctx, error)) {
        return errorResult(error);
    }

    UIASelector selector;
    if (args.contains("name") && args.at("name").is_string()) {
        selector.withName(args.at("name").get<std::string>());
    }
    if (args.contains("id") && args.at("id").is_string()) {
        selector.withId(args.at("id").get<std::string>());
    }
    if (args.contains("className") && args.at("className").is_string()) {
        selector.withClassName(args.at("className").get<std::string>());
    }
    if (args.contains("text") && args.at("text").is_string()) {
        selector.withText(args.at("text").get<std::string>());
    }
    UIARole role = UIARole::Unknown;
    if (args.contains("role") && args.at("role").is_string()) {
        role = roleFromString(args.at("role").get<std::string>());
        if (role == UIARole::Unknown) {
            return errorResult("unknown role name (use e.g. Button, TextBox, CheckBox)");
        }
        selector.withRole(role);
    }
    // An empty selector = match everything ~ dump the entire desktop tree to the LLM -- explicitly
    // rejected.
    if (selector.name.empty() && selector.id.empty() && selector.className.empty() &&
        selector.text.empty() && role == UIARole::Unknown) {
        return errorResult("at least one criterion is required: name/id/className/role/text");
    }

    nlohmann::json matches = nlohmann::json::array();
    if (role != UIARole::Unknown) {
        // Roles are enumerable: findAllByRole (the backend's only multi-element query surface)
        // plus selector filtering.
        for (const auto& element : findAllByRole(ctx, role)) {
            if (element && selector.matches(element->getInfo())) {
                matches.push_back(elementToJson(element, /*withHandle=*/true));
            }
        }
    } else {
        if (const auto element = findElementBySelector(ctx, selector)) {
            matches.push_back(elementToJson(element, /*withHandle=*/true));
        }
    }
    return textResult({{"elements", std::move(matches)}});
}

// click resolution order: handle -> name/id selector. Failures report explicit errors and never
// silently fall back to coordinates.
nlohmann::json uiaClickTool(const ToolContext& ctx, const nlohmann::json& args) {
    std::string error;
    if (!resolveUia(ctx, error)) {
        return errorResult(error);
    }

    std::shared_ptr<IUIAElement> element;
    if (args.contains("handle") && args.at("handle").is_number_integer()) {
        element = elementByHandle(args.at("handle").get<int>());
        if (!element) {
            return errorResult("invalid element handle (expired or from another session)");
        }
    } else {
        UIASelector selector;
        if (args.contains("name") && args.at("name").is_string()) {
            selector.withName(args.at("name").get<std::string>());
        }
        if (args.contains("id") && args.at("id").is_string()) {
            selector.withId(args.at("id").get<std::string>());
        }
        if (selector.name.empty() && selector.id.empty()) {
            return errorResult("identify the element via handle, name or id");
        }
        element = findElementBySelector(ctx, selector);
        if (!element) {
            return errorResult("element not found");
        }
    }

    if (!element->click()) {
        return errorResult("click failed (element may not support the invoke pattern)");
    }
    const auto info = element->getInfo();
    return textResult({{"clicked", true},
                       {"name", info.name},
                       {"role", roleToString(info.role)}});
}

nlohmann::json uiaActionTool(const ToolContext& ctx, const nlohmann::json& args) {
    std::string error;
    if (!resolveUia(ctx, error)) {
        return errorResult(error);
    }
    if (!args.contains("handle") || !args.at("handle").is_number_integer()) {
        return errorResult("integer handle is required");
    }
    const auto element = elementByHandle(args.at("handle").get<int>());
    if (!element) {
        return errorResult("invalid element handle (expired or from another session)");
    }
    if (!args.contains("action") || !args.at("action").is_string()) {
        return errorResult("string action is required");
    }
    const auto action = args.at("action").get<std::string>();

    bool ok = false;
    if (action == "click") {
        ok = element->click();
    } else if (action == "doubleClick") {
        ok = element->doubleClick();
    } else if (action == "rightClick") {
        ok = element->rightClick();
    } else if (action == "setFocus") {
        ok = element->setFocus();
    } else if (action == "select") {
        ok = element->select();
    } else if (action == "expand") {
        ok = element->expand();
    } else if (action == "collapse") {
        ok = element->collapse();
    } else if (action == "setText") {
        ok = element->setText(args.value("value", ""));
    } else if (action == "setChecked") {
        ok = element->setChecked(args.value("checked", false));
    } else {
        return errorResult("unknown action (click/doubleClick/rightClick/setFocus/"
                           "select/expand/collapse/setText/setChecked)");
    }
    if (!ok) {
        return errorResult("action failed: " + action);
    }
    return textResult({{"action", action}, {"ok", true}});
}

// ========== screen_shot ==========

nlohmann::json screenShotTool(const ToolContext& /*ctx*/, const nlohmann::json& args) {
#ifdef WINGMAN_ENABLE_VISION
    // region: [x, y, width, height]; default = full screen (primary monitor bounds).
    Rect region = Screen::getScreenBounds();
    if (args.contains("region") && args.at("region").is_array() &&
        args.at("region").size() == 4) {
        const auto& r = args.at("region");
        region = Rect(r[0].get<int>(), r[1].get<int>(), r[2].get<int>(), r[3].get<int>());
        if (region.width <= 0 || region.height <= 0) {
            return errorResult("region width/height must be positive");
        }
    }

    const auto bitmap = Screen::capture(region);
    if (!bitmap) {
        return errorResult("failed to capture screen");
    }

    const int width = bitmap->getWidth();
    const int height = bitmap->getHeight();
    cv::Mat bgraMat(height, width, CV_8UC4, bitmap->getData());
    cv::Mat bgrMat;
    cv::cvtColor(bgraMat, bgrMat, cv::COLOR_BGRA2BGR);

    std::vector<uchar> jpegBuffer;
    std::vector<int> encodeParams = {cv::IMWRITE_JPEG_QUALITY, 82};
    if (!cv::imencode(".jpg", bgrMat, jpegBuffer, encodeParams)) {
        return errorResult("failed to encode screenshot");
    }
    const std::vector<uint8_t> bytes(jpegBuffer.begin(), jpegBuffer.end());

    // MCP image content block (directly renderable by clients) + text metadata (structured
    // consumer surface).
    return {
        {"content", nlohmann::json::array({
            {{"type", "image"},
             {"data", crypt::base64Encode(bytes)},
             {"mimeType", "image/jpeg"}},
            textContent({
                {"width", width},
                {"height", height},
                {"region", boundsToJson(region)},
            }),
        })},
    };
#else
    (void)args;
    return errorResult("screenshot requires a vision build (OpenCV)");
#endif
}

// ========== input_click ==========

nlohmann::json inputClickTool(const ToolContext& ctx, const nlohmann::json& args) {
    if (!args.contains("x") || !args.at("x").is_number_integer() ||
        !args.contains("y") || !args.at("y").is_number_integer()) {
        return errorResult("integer x and y are required");
    }
    const auto button = args.value("button", "left");
    if (button != "left" && button != "right") {
        return errorResult("button must be left or right");
    }

    platform::IInput* input = ctx.input != nullptr ? ctx.input : platform::defaultSharedInput().get();
    if (input == nullptr) {
        return errorResult("input backend unavailable");
    }
    // The shared singleton may already be initialized by another path in the process; calling
    // initialize again replaces the underlying display connection (an X11 leak), so probe
    // BackendInfo.isInitialized first, then init.
    if (!input->getBackendInfo().isInitialized && !input->initialize({})) {
        return errorResult("input backend initialization failed (no display?)");
    }

    const int x = args.at("x").get<int>();
    const int y = args.at("y").get<int>();
    input->mouseMove(x, y);
    input->mouseClick(button == "right" ? platform::MouseButton::Right
                                        : platform::MouseButton::Left);
    return textResult({{"clicked", true}, {"x", x}, {"y", y}, {"button", button}});
}

// ========== script_run ==========

// RAII for the temporary script file (process-wide unique name, includes the pid to avoid
// collisions between parallel runs).
class TempScriptFile {
public:
    TempScriptFile(const std::string& code, const char* extension) {
        static std::atomic<int> seq{0};
        path_ = std::filesystem::temp_directory_path() /
                ("wingman_mcp_" + std::to_string(wingman::Process::getCurrentId()) + "_" +
                 std::to_string(seq.fetch_add(1)) + extension);
        std::ofstream out(path_, std::ios::binary | std::ios::trunc);
        if (out) {
            out << code;
            valid_ = true;
        }
    }
    ~TempScriptFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }
    TempScriptFile(const TempScriptFile&) = delete;
    TempScriptFile& operator=(const TempScriptFile&) = delete;

    bool valid() const { return valid_; }
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
    bool valid_ = false;
};

nlohmann::json scriptRunTool(const ToolContext& ctx, const nlohmann::json& args) {
    if (!args.contains("code") || !args.at("code").is_string() ||
        args.at("code").get<std::string>().empty()) {
        return errorResult("non-empty string code is required");
    }
    int timeoutMs = 30000;
    if (args.contains("timeoutMs")) {
        if (!args.at("timeoutMs").is_number_integer()) {
            return errorResult("timeoutMs must be an integer");
        }
        timeoutMs = args.at("timeoutMs").get<int>();
        if (timeoutMs <= 0) {
            return errorResult("timeoutMs must be positive");
        }
    }

    TempScriptFile file(args.at("code").get<std::string>(), ".lua");
    if (!file.valid()) {
        return errorResult("failed to write temp script file");
    }

    // Local manager: session isolation (script names / output callback / env are not shared with
    // other paths); uses the injected instance when ctx.scriptManager is non-null (test seam).
    ScriptManager localManager;
    ScriptManager& manager =
        ctx.scriptManager != nullptr ? *ctx.scriptManager : localManager;
    // The Lua engine is registered by the host process (wingman-agent main / test SetUp) and is
    // not visible to lib at compile time -- detect it at runtime; if unregistered, report an
    // explicit error instead of failing silently.
    const auto& languages = manager.getAvailableLanguages();
    if (std::find(languages.begin(), languages.end(), "lua") == languages.end()) {
        return errorResult("script engine unavailable (no lua engine registered)");
    }
    std::string output;
    manager.setOutputCallback(
        [&output](const std::string& /*name*/, const std::string& line) {
            output += line;
            output += '\n';
        });

    const std::string scriptName = "__mcp__:" + file.path().filename().string();
    ScriptConfig config;
    config.name = scriptName;
    config.sandboxed = true; // MCP faces an LLM: sandbox by default (same as the CLI script command)
    config.timeoutMs = timeoutMs;
    if (!manager.loadScript(scriptName, file.path().string(), config)) {
        return errorResult("failed to load script");
    }
    const bool ok = manager.runScript(scriptName);
    auto info = manager.getScriptInfo(scriptName);
    nlohmann::json payload = {
        {"ok", ok},
        {"output", output},
    };
    if (!ok && info && !info->lastError.empty()) {
        payload["error"] = info->lastError; // timeout / script exception text (for cooperative-stop
                                            // semantics see the timeout wrap-up in
                                            // script_manager.cpp)
    }
    manager.unloadScript(scriptName);
    return textResult(std::move(payload));
}

struct ToolEntry {
    const char* name;
    nlohmann::json (*fn)(const ToolContext&, const nlohmann::json&);
};

constexpr ToolEntry kTools[] = {
    {"wingman_uia_tree", uiaTreeTool},
    {"wingman_uia_find", uiaFindTool},
    {"wingman_uia_click", uiaClickTool},
    {"wingman_uia_action", uiaActionTool},
    {"wingman_screen_shot", screenShotTool},
    {"wingman_input_click", inputClickTool},
    {"wingman_script_run", scriptRunTool},
};

} // namespace

std::optional<nlohmann::json> callTool(const std::string& name,
                                       const nlohmann::json& args,
                                       const ToolContext& ctx) {
    for (const auto& tool : kTools) {
        if (name == tool.name) {
            return tool.fn(ctx, args);
        }
    }
    return std::nullopt;
}

} // namespace wingman::mcp
