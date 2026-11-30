// Platform implementation of the static Window class, moved wholesale from
// src/window.cpp (platform branches are funneled into the platform section,
// a boundary-guard exempt zone): Windows talks to Win32 directly, Linux/macOS
// go through the IWindow backend factory. win32_window.cpp is the parallel
// implementation of the Windows-side IWindow interface (script/modules
// consume the static Window class in this file).
#include "wingman/window.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#pragma comment(lib, "psapi.lib")

#include "platform/win/handle_traits.hpp"

#include <chrono>
#include <thread>

// ============================================================================
// Data structure and callback for window enumeration
// ============================================================================

namespace {

// The anonymous namespace sits at global scope, so platform::win must be
// brought in explicitly
using wingman::platform::win::opaqueHwnd;

struct EnumWindowsData {
    std::string title;
    std::vector<wingman::WindowHandle> results;
    std::vector<wingman::WindowInfo>* windowInfos;
};

BOOL CALLBACK enumWindowsProc(HWND hwnd, LPARAM lParam) {
    auto* data = reinterpret_cast<EnumWindowsData*>(lParam);

    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }

    wchar_t titleBuf[512];
    int len = GetWindowTextW(hwnd, titleBuf, 512);
    if (len == 0) {
        return TRUE;
    }

    char titleUtf8[1024];
    WideCharToMultiByte(CP_UTF8, 0, titleBuf, -1,
                       titleUtf8, 1024, nullptr, nullptr);
    std::string title(titleUtf8);

    if (!data->title.empty()) {
        if (title.find(data->title) == std::string::npos) {
            return TRUE;
        }
    }

    data->results.push_back(opaqueHwnd(hwnd));

    if (data->windowInfos) {
        wingman::WindowInfo info;
        info.handle = opaqueHwnd(hwnd);
        info.title = title;
        info.bounds = wingman::Window::getBounds(opaqueHwnd(hwnd));
        info.isForeground = (GetForegroundWindow() == hwnd);
        data->windowInfos->push_back(info);
    }

    return TRUE;
}

}  // anonymous namespace

namespace wingman {

// ============================================================================
// Window implementation
// ============================================================================

WindowHandle Window::find(const std::string& title) {
    EnumWindowsData data;
    data.title = title;
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&data));

    return data.results.empty() ? 0 : data.results[0];
}

std::vector<WindowHandle> Window::findAll(const std::string& title) {
    EnumWindowsData data;
    data.title = title;
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&data));
    return data.results;
}

WindowHandle Window::getForeground() {
    return platform::win::opaqueHwnd(GetForegroundWindow());
}

std::vector<WindowInfo> Window::enumerate() {
    EnumWindowsData data;
    std::vector<WindowInfo> infos;
    data.windowInfos = &infos;
    EnumWindows(enumWindowsProc, reinterpret_cast<LPARAM>(&data));
    return infos;
}

bool Window::activate(WindowHandle hwnd) {
    if (!isValid(hwnd)) {
        return false;
    }

    HWND h = platform::win::nativeHwnd(hwnd);

    if (IsIconic(h)) {
        ShowWindow(h, SW_RESTORE);
    }

    DWORD threadId = GetWindowThreadProcessId(h, nullptr);
    AttachThreadInput(GetCurrentThreadId(), threadId, TRUE);

    ShowWindow(h, SW_SHOW);
    SetForegroundWindow(h);
    SetFocus(h);

    AttachThreadInput(GetCurrentThreadId(), threadId, FALSE);

    return true;
}

bool Window::minimize(WindowHandle hwnd) {
    return ShowWindow(platform::win::nativeHwnd(hwnd), SW_MINIMIZE) != 0;
}

bool Window::maximize(WindowHandle hwnd) {
    return ShowWindow(platform::win::nativeHwnd(hwnd), SW_MAXIMIZE) != 0;
}

bool Window::restore(WindowHandle hwnd) {
    return ShowWindow(platform::win::nativeHwnd(hwnd), SW_RESTORE) != 0;
}

bool Window::close(WindowHandle hwnd) {
    return PostMessage(platform::win::nativeHwnd(hwnd), WM_CLOSE, 0, 0) != 0;
}

std::string Window::getTitle(WindowHandle hwnd) {
    if (!isValid(hwnd)) {
        return "";
    }

    wchar_t titleBuf[512];
    GetWindowTextW(platform::win::nativeHwnd(hwnd), titleBuf, 512);

    char titleUtf8[1024];
    WideCharToMultiByte(CP_UTF8, 0, titleBuf, -1,
                       titleUtf8, 1024, nullptr, nullptr);

    return std::string(titleUtf8);
}

Rect Window::getBounds(WindowHandle hwnd) {
    RECT rect = {};
    GetWindowRect(platform::win::nativeHwnd(hwnd), &rect);
    return Rect(rect.left, rect.top,
                rect.right - rect.left,
                rect.bottom - rect.top);
}

bool Window::setBounds(WindowHandle hwnd, const Rect& bounds) {
    return SetWindowPos(platform::win::nativeHwnd(hwnd), nullptr,
                       bounds.x, bounds.y,
                       bounds.width, bounds.height,
                       SWP_NOZORDER) != 0;
}

bool Window::isValid(WindowHandle hwnd) {
    return IsWindow(platform::win::nativeHwnd(hwnd)) != 0;
}

bool Window::isForeground(WindowHandle hwnd) {
    return platform::win::nativeHwnd(hwnd) == GetForegroundWindow();
}

bool Window::isVisible(WindowHandle hwnd) {
    return IsWindowVisible(platform::win::nativeHwnd(hwnd)) != 0;
}

bool Window::move(WindowHandle hwnd, int x, int y) {
    Rect bounds = getBounds(hwnd);
    bounds.x = x;
    bounds.y = y;
    return setBounds(hwnd, bounds);
}

bool Window::resize(WindowHandle hwnd, int width, int height) {
    Rect bounds = getBounds(hwnd);
    bounds.width = width;
    bounds.height = height;
    return setBounds(hwnd, bounds);
}

uint64_t Window::key(WindowHandle hwnd) {
    return static_cast<uint64_t>(hwnd);
}

WindowHandle Window::fromKey(uint64_t key) {
    return static_cast<WindowHandle>(key);
}

bool Window::waitFor(const std::string& title, int timeoutMs) {
    auto start = std::chrono::steady_clock::now();
    while (true) {
        if (find(title) != 0) {
            return true;
        }

        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        if (elapsed >= timeoutMs) {
            return false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

bool Window::waitClose(const std::string& title, int timeoutMs) {
    auto start = std::chrono::steady_clock::now();
    while (true) {
        if (find(title) == 0) {
            return true;
        }

        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        if (elapsed >= timeoutMs) {
            return false;
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

} // namespace wingman

#endif // _WIN32

#ifndef _WIN32

#include "wingman/platform/iwindow.hpp"
#include <memory>

// Platform window backend factory wiring (consumed via forward declaration,
// no public header, same pattern as clipboard.cpp). Wired for Linux on
// 2026-09-15 and macOS on 2026-09-16; before that this branch was a
// permanently empty stub on both platforms, with X11Window/CocoaWindow fully
// implemented yet zero consumers anywhere in the library (assembly gap). On
// remaining platforms windowBackend stays empty, and the null guards in the
// forwarded methods naturally give stub semantics.
#if defined(__linux__)
// gcc defines `linux` as 1 on Linux (legacy macro); the namespace qualifier needs undoing (same as x11_factory.cpp)
#if defined(linux)
#undef linux
#endif

namespace wingman::platform::linux {
std::unique_ptr<IWindow> createX11Window();
}
#elif defined(__APPLE__)
namespace wingman::platform::mac {
std::unique_ptr<IWindow> createCocoaWindow();
}
#endif

namespace wingman {

namespace {

// Each call creates a fresh IWindow through the factory (which owns its own
// platform connection), following the screen.cpp precedent: avoids the
// thread-safety issues of sharing a Display/connection across threads;
// connection setup goes over a local channel and costs sub-millisecond.
// The factory runs initialize() internally; when the environment is missing,
// methods gracefully return empty values along the !initialized_ path,
// matching the original stub semantics.
std::unique_ptr<platform::IWindow> windowBackend() {
#if defined(__linux__)
    return platform::linux::createX11Window();
#elif defined(__APPLE__)
    return platform::mac::createCocoaWindow();
#else
    return nullptr;
#endif
}

} // namespace

WindowHandle Window::find(const std::string& title) {
    auto backend = windowBackend();
    return backend ? backend->find(title) : 0;
}

std::vector<WindowHandle> Window::findAll(const std::string& title) {
    auto backend = windowBackend();
    return backend ? backend->findAll(title) : std::vector<WindowHandle>{};
}

WindowHandle Window::getForeground() {
    auto backend = windowBackend();
    return backend ? backend->getForeground() : 0;
}

std::vector<WindowInfo> Window::enumerate() {
    auto backend = windowBackend();
    std::vector<WindowInfo> result;
    if (!backend) {
        return result;
    }
    // Semantics aligned with the Windows branch: list only user-visible
    // top-level windows (Windows filters via IsWindowVisible; the X11 side's
    // _NET_CLIENT_LIST also contains minimized/hidden windows)
    for (auto& info : backend->enumerate()) {
        if (!backend->isVisible(info.handle)) {
            continue;
        }
        WindowInfo wi;
        wi.handle = info.handle;
        wi.title = info.title;
        wi.bounds = Rect(info.bounds.x, info.bounds.y,
                         info.bounds.width, info.bounds.height);
        wi.isForeground = info.isForeground;
        result.push_back(wi);
    }
    return result;
}

// Write operations (activate/close/move/...) uniformly check isValid first:
// the Windows branch's APIs naturally fail on invalid handles, while on the
// X11 side BadWindow is an async error (the function body always returns
// true), so results are normalized to false to keep scripts from getting a
// false success.

bool Window::activate(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->activate(hwnd);
}

bool Window::minimize(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->minimize(hwnd);
}

bool Window::maximize(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->maximize(hwnd);
}

bool Window::restore(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->restore(hwnd);
}

bool Window::close(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->close(hwnd);
}

std::string Window::getTitle(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend ? backend->getTitle(hwnd) : std::string{};
}

Rect Window::getBounds(WindowHandle hwnd) {
    auto backend = windowBackend();
    if (!backend) {
        return Rect();
    }
    const auto bounds = backend->getBounds(hwnd);
    return Rect(bounds.x, bounds.y, bounds.width, bounds.height);
}

bool Window::setBounds(WindowHandle hwnd, const Rect& bounds) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->setBounds(
        hwnd, platform::Rect{bounds.x, bounds.y, bounds.width, bounds.height});
}

bool Window::isValid(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd);
}

bool Window::isForeground(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isForeground(hwnd);
}

bool Window::isVisible(WindowHandle hwnd) {
    auto backend = windowBackend();
    return backend && backend->isVisible(hwnd);
}

bool Window::move(WindowHandle hwnd, int x, int y) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->move(hwnd, x, y);
}

bool Window::resize(WindowHandle hwnd, int width, int height) {
    auto backend = windowBackend();
    return backend && backend->isValid(hwnd) && backend->resize(hwnd, width, height);
}

uint64_t Window::key(WindowHandle hwnd) {
    // On non-Windows platforms WindowHandle is already a uint64_t
    return static_cast<uint64_t>(hwnd);
}

WindowHandle Window::fromKey(uint64_t key) {
    return static_cast<WindowHandle>(key);
}

bool Window::waitFor(const std::string& title, int timeoutMs) {
    auto backend = windowBackend();
    return backend && backend->waitFor(title, timeoutMs);
}

bool Window::waitClose(const std::string& title, int timeoutMs) {
    auto backend = windowBackend();
    return backend && backend->waitClose(title, timeoutMs);
}

} // namespace wingman

#endif
