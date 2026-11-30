#include "wingman/ui_automation.hpp"
#include <spdlog/spdlog.h>
#include <memory>
#include <thread>
#include <chrono>
#include <map>
#include <mutex>
#include <condition_variable>

#ifdef __APPLE__
#include <ApplicationServices/ApplicationServices.h>

namespace wingman {

namespace {

bool copyBoolAttribute(AXUIElementRef element, CFStringRef attribute, bool defaultValue) {
    if (!element) return defaultValue;

    CFTypeRef value = nullptr;
    if (AXUIElementCopyAttributeValue(element, attribute, &value) != kAXErrorSuccess || !value) {
        return defaultValue;
    }

    bool result = defaultValue;
    CFTypeID typeId = CFGetTypeID(value);
    if (typeId == CFBooleanGetTypeID()) {
        result = CFBooleanGetValue(static_cast<CFBooleanRef>(value));
    } else if (typeId == CFNumberGetTypeID()) {
        int intValue = 0;
        if (CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberIntType, &intValue)) {
            result = intValue != 0;
        }
    }

    CFRelease(value);
    return result;
}

} // namespace

class UIAElement : public IUIAElement {
public:
    explicit UIAElement(AXUIElementRef element) : element_(element) {
        if (element_) CFRetain(element_);
    }

    ~UIAElement() override {
        if (element_) CFRelease(element_);
    }

    std::string getName() const override {
        if (!element_) return "";
        CFStringRef name = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXTitleAttribute, (CFTypeRef*)&name) == kAXErrorSuccess && name) {
            std::string result = cfStringToStdString(name);
            CFRelease(name);
            return result;
        }
        return "";
    }

    std::string getId() const override { return ""; }

    std::string getClassName() const override {
        if (!element_) return "";
        CFStringRef role = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXRoleAttribute, (CFTypeRef*)&role) == kAXErrorSuccess && role) {
            std::string result = cfStringToStdString(role);
            CFRelease(role);
            return result;
        }
        return "";
    }

    UIARole getRole() const override {
        if (!element_) return UIARole::Unknown;
        CFStringRef role = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXRoleAttribute, (CFTypeRef*)&role) == kAXErrorSuccess && role) {
            UIARole result = roleToElementRole(role);
            CFRelease(role);
            return result;
        }
        return UIARole::Unknown;
    }

    Rect getBounds() const override {
        if (!element_) return Rect{};
        CFTypeRef positionRef = nullptr;
        CFTypeRef sizeRef = nullptr;

        if (AXUIElementCopyAttributeValue(element_, kAXPositionAttribute, &positionRef) == kAXErrorSuccess &&
            AXUIElementCopyAttributeValue(element_, kAXSizeAttribute, &sizeRef) == kAXErrorSuccess) {

            AXValueRef position = (AXValueRef)positionRef;
            AXValueRef size = (AXValueRef)sizeRef;

            CGPoint pt;
            CGSize sz;
            if (AXValueGetValue(position, static_cast<AXValueType>(kAXValueCGPointType), &pt) &&
                AXValueGetValue(size, static_cast<AXValueType>(kAXValueCGSizeType), &sz)) {

                CFRelease(positionRef);
                CFRelease(sizeRef);
                return Rect{static_cast<int>(pt.x), static_cast<int>(pt.y), static_cast<int>(sz.width), static_cast<int>(sz.height)};
            }
        }

        if (positionRef) CFRelease(positionRef);
        if (sizeRef) CFRelease(sizeRef);
        return Rect{};
    }

    bool isVisible() const override { return true; }

    bool isEnabled() const override {
        if (!element_) return false;
        CFBooleanRef enabled = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXEnabledAttribute, (CFTypeRef*)&enabled) == kAXErrorSuccess && enabled) {
            bool result = CFBooleanGetValue(enabled);
            CFRelease(enabled);
            return result;
        }
        return true;
    }

    std::string getText() const override {
        if (!element_) return "";
        CFTypeRef value = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXValueAttribute, &value) == kAXErrorSuccess && value &&
            CFGetTypeID(value) == CFStringGetTypeID()) {
            CFStringRef stringValue = static_cast<CFStringRef>(value);
            std::string result = cfStringToStdString(stringValue);
            CFRelease(value);
            return result;
        }
        if (value) {
            CFRelease(value);
        }
        return getName();
    }

    bool setText(const std::string& text) override {
        if (!element_) return false;
        CFStringRef cfText = CFStringCreateWithCString(nullptr, text.c_str(), kCFStringEncodingUTF8);
        if (!cfText) return false;

        AXError err = AXUIElementSetAttributeValue(element_, kAXValueAttribute, cfText);
        CFRelease(cfText);
        return err == kAXErrorSuccess;
    }

    bool click() override {
        if (!element_) return false;
        AXError err = AXUIElementPerformAction(element_, kAXPressAction);
        return err == kAXErrorSuccess;
    }

    bool rightClick() override {
        if (!element_) return false;
        // AX has no right-click action; AXShowMenu is the equivalent context-menu popup
        AXError err = AXUIElementPerformAction(element_, kAXShowMenuAction);
        return err == kAXErrorSuccess;
    }

    bool setFocus() override {
        if (!element_) return false;
        AXError err = AXUIElementSetAttributeValue(element_, kAXFocusedAttribute, kCFBooleanTrue);
        return err == kAXErrorSuccess;
    }

    bool hasFocus() const override {
        if (!element_) return false;
        CFBooleanRef focused = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXFocusedAttribute, (CFTypeRef*)&focused) == kAXErrorSuccess && focused) {
            bool result = CFBooleanGetValue(focused);
            CFRelease(focused);
            return result;
        }
        return false;
    }

    bool isChecked() const override {
        return copyBoolAttribute(element_, kAXValueAttribute, false);
    }

    bool setChecked(bool checked) override {
        if (!element_) return false;
        CFBooleanRef cfValue = checked ? kCFBooleanTrue : kCFBooleanFalse;
        AXError err = AXUIElementSetAttributeValue(element_, kAXValueAttribute, cfValue);
        return err == kAXErrorSuccess;
    }

    bool isValid() const override {
        if (!element_) return false;
        CFBooleanRef focused = nullptr;
        AXError err = AXUIElementCopyAttributeValue(element_, kAXFocusedAttribute, (CFTypeRef*)&focused);
        if (focused) {
            CFRelease(focused);
        }
        return err == kAXErrorSuccess || err == kAXErrorNoValue;
    }

    UIAElementInfo getInfo() const override {
        UIAElementInfo info;
        info.name = getName();
        info.id = getId();
        info.className = getClassName();
        info.role = getRole();
        info.bounds = getBounds();
        info.isEnabled = isEnabled();
        info.isVisible = isVisible();
        info.hasFocus = hasFocus();
        info.text = getText();
        return info;
    }

    // Plan 6: new method implementations
    std::vector<std::shared_ptr<IUIAElement>> getChildren() override {
        std::vector<std::shared_ptr<IUIAElement>> results;
        if (!element_) return results;
        CFArrayRef children = nullptr;
        if (AXUIElementCopyAttributeValues(element_, kAXChildrenAttribute, 0, 100, &children) != kAXErrorSuccess || !children) {
            return results;
        }
        CFIndex count = CFArrayGetCount(children);
        for (CFIndex i = 0; i < count; ++i) {
            AXUIElementRef child = (AXUIElementRef)CFArrayGetValueAtIndex(children, i);
            if (child) results.push_back(std::make_shared<UIAElement>(child)); // UIAElement's constructor CFRetains
        }
        CFRelease(children);
        return results;
    }

    std::shared_ptr<IUIAElement> getParent() override {
        if (!element_) return nullptr;
        AXUIElementRef parent = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXParentAttribute, (CFTypeRef*)&parent) != kAXErrorSuccess || !parent) {
            return nullptr;
        }
        auto result = std::make_shared<UIAElement>(parent); // the constructor CFRetains
        CFRelease(parent);
        return result;
    }

    bool select() override {
        if (!element_) return false;
        return AXUIElementSetAttributeValue(element_, kAXSelectedAttribute, kCFBooleanTrue) == kAXErrorSuccess;
    }

    std::shared_ptr<IUIAElement> getSelection() override {
        if (!element_) return nullptr;
        // Tables expose selected rows, outlines/lists selected children; take the first
        CFArrayRef selection = nullptr;
        if (AXUIElementCopyAttributeValue(element_, kAXSelectedRowsAttribute, (CFTypeRef*)&selection) != kAXErrorSuccess || !selection) {
            if (AXUIElementCopyAttributeValue(element_, kAXSelectedChildrenAttribute, (CFTypeRef*)&selection) != kAXErrorSuccess || !selection) {
                return nullptr;
            }
        }
        if (CFArrayGetCount(selection) <= 0) {
            CFRelease(selection);
            return nullptr;
        }
        AXUIElementRef first = (AXUIElementRef)CFArrayGetValueAtIndex(selection, 0);
        auto result = std::make_shared<UIAElement>(first); // the constructor CFRetains
        CFRelease(selection);
        return result;
    }

    bool expand() override {
        if (!element_) return false;
        return AXUIElementSetAttributeValue(element_, kAXExpandedAttribute, kCFBooleanTrue) == kAXErrorSuccess;
    }

    bool collapse() override {
        if (!element_) return false;
        return AXUIElementSetAttributeValue(element_, kAXExpandedAttribute, kCFBooleanFalse) == kAXErrorSuccess;
    }

    bool isExpanded() const override {
        return copyBoolAttribute(element_, kAXExpandedAttribute, false);
    }

    bool doubleClick() override {
        if (!element_) return false;
        Rect b = getBounds();
        if (b.width <= 0 || b.height <= 0) return false;
        CGPoint center = CGPointMake(b.x + b.width / 2.0, b.y + b.height / 2.0);
        CGEventRef move = CGEventCreateMouseEvent(nullptr, kCGEventMouseMoved, center, kCGMouseButtonLeft);
        if (move) { CGEventPost(kCGHIDEventTap, move); CFRelease(move); }
        for (int i = 1; i <= 2; ++i) {
            CGEventRef down = CGEventCreateMouseEvent(nullptr, kCGEventLeftMouseDown, center, kCGMouseButtonLeft);
            CGEventRef up = CGEventCreateMouseEvent(nullptr, kCGEventLeftMouseUp, center, kCGMouseButtonLeft);
            if (down) { CGEventSetIntegerValueField(down, kCGMouseEventClickState, i); CGEventPost(kCGHIDEventTap, down); CFRelease(down); }
            if (up) { CGEventSetIntegerValueField(up, kCGMouseEventClickState, i); CGEventPost(kCGHIDEventTap, up); CFRelease(up); }
        }
        return true;
    }

    // Platform-internal accessor: used by UIAManager event listening (reached via a
    // same-file static_cast, not exposed on the IUIAElement interface)
    AXUIElementRef elementRef() const { return element_; }

private:
    AXUIElementRef element_;

    static std::string cfStringToStdString(CFStringRef cfStr) {
        if (!cfStr) return "";
        const char* ptr = CFStringGetCStringPtr(cfStr, kCFStringEncodingUTF8);
        if (ptr) return std::string(ptr);

        CFIndex length = CFStringGetLength(cfStr);
        CFIndex maxSize = CFStringGetMaximumSizeForEncoding(length, kCFStringEncodingUTF8) + 1;
        std::vector<char> buffer(maxSize);
        if (CFStringGetCString(cfStr, buffer.data(), maxSize, kCFStringEncodingUTF8)) {
            return std::string(buffer.data());
        }
        return "";
    }

    static UIARole roleToElementRole(CFStringRef role) {
        if (!role) return UIARole::Unknown;
        if (CFEqual(role, kAXWindowRole)) return UIARole::Window;
        if (CFEqual(role, kAXButtonRole)) return UIARole::Button;
        if (CFEqual(role, kAXCheckBoxRole)) return UIARole::CheckBox;
        if (CFEqual(role, kAXRadioButtonRole)) return UIARole::RadioButton;
        if (CFEqual(role, kAXTextFieldRole)) return UIARole::TextBox;
        if (CFEqual(role, kAXListRole)) return UIARole::ListBox;
        if (CFEqual(role, kAXMenuRole)) return UIARole::Menu;
        if (CFEqual(role, kAXMenuItemRole)) return UIARole::MenuItem;
        if (CFEqual(role, kAXTableRole)) return UIARole::Table;
        if (CFEqual(role, kAXOutlineRole)) return UIARole::Tree;
        if (CFEqual(role, kAXImageRole)) return UIARole::Image;
        if (CFEqual(role, kAXSliderRole)) return UIARole::Slider;
        if (CFEqual(role, kAXProgressIndicatorRole)) return UIARole::ProgressBar;
        if (CFEqual(role, kAXTabGroupRole)) return UIARole::Tab;
        // Hyperlink/Spinner/ListItem/TreeItem/TabItem have no public constants for
        // their AX role strings, so compare literals directly
        if (CFEqual(role, CFSTR("AXLink"))) return UIARole::Hyperlink;
        if (CFEqual(role, CFSTR("AXIncrementor"))) return UIARole::Spinner;
        if (CFEqual(role, CFSTR("AXRow"))) return UIARole::ListItem;
        return UIARole::Unknown;
    }
};

// ========== Plan 6 Phase 2: macOS event listening (AXObserver)==========
// AXObserver callbacks fire on their run loop thread and invoke the script
// callable from there. Callable thread-safety is the script layer's
// responsibility, enforced via the callableThreadSafe check in
// on_property_changed and friends.
struct MacUiaEventListener {
    AXObserverRef observer = nullptr;
    AXUIElementRef element = nullptr;   // retained, owned by the listener
    CFRunLoopRef loop = nullptr;
    std::mutex loopMutex;
    std::condition_variable loopCv;
    bool loopReady = false;  // guarded by loopMutex; set true after the run loop thread publishes loop
    std::thread runLoopThread;
    wingman::IUIAManager::UIAEventCallback callback;
    bool structureChanged = false;      // true=structure change (kAXCreatedNotification), false=property change (kAXValueChangedNotification)

    ~MacUiaEventListener() {
        // Defensive fallback: any path that skips cleanupListener() still reclaims
        // the run loop thread, avoiding a joinable-thread destructor triggering
        // std::terminate.
        if (runLoopThread.joinable()) {
            {
                std::lock_guard<std::mutex> lk(loopMutex);
                loopReady = true;  // wake up a possible wait_for
            }
            loopCv.notify_all();
            if (loop) CFRunLoopStop(loop);
            runLoopThread.join();
        }
    }
};

// AXObserver callback (C function signature), invoked from the run loop thread
static void macUiaObserverCallback(AXObserverRef observer, AXUIElementRef element,
                                   CFStringRef notification, void* context) {
    (void)observer;      // required by the AXObserver C signature; this callback fetches the listener via context
    (void)notification;  // ditto; the notification type is known at registration (kAXValueChanged/kAXCreated)
    auto* listener = static_cast<MacUiaEventListener*>(context);
    if (!listener || !listener->callback) return;
    try {
        listener->callback(std::make_shared<wingman::UIAElement>(element));
    } catch (const std::exception& e) {
        spdlog::error("[UIA] Mac event callback exception: {}", e.what());
    } catch (...) {
        spdlog::error("[UIA] Mac event callback unknown exception");
    }
}

class UIAManager : public IUIAManager {
public:
    bool initialize() override {
        if (initialized_) return true;
        if (!AXIsProcessTrusted()) {
            spdlog::error("Accessibility permissions not granted");
            return false;
        }
        initialized_ = true;
        return true;
    }

    void shutdown() override {
        // Clean up all event listeners first (stops the run loop thread)
        std::map<uint64_t, std::unique_ptr<MacUiaEventListener>> toCleanup;
        {
            std::lock_guard<std::mutex> lock(listenersMutex_);
            toCleanup.swap(listeners_);
        }
        for (auto& kv : toCleanup) {
            if (kv.second) cleanupListener(*kv.second);
        }
        initialized_ = false;
    }

    std::shared_ptr<IUIAElement> getFocusedElement() override {
        if (!initialized_) return nullptr;

        AXUIElementRef focusedElement = nullptr;
        AXUIElementRef systemWide = AXUIElementCreateSystemWide();
        if (!systemWide) return nullptr;

        AXError err = AXUIElementCopyAttributeValue(systemWide, kAXFocusedUIElementAttribute, (CFTypeRef*)&focusedElement);
        CFRelease(systemWide);

        if (err != kAXErrorSuccess || !focusedElement) return nullptr;

        auto result = std::make_shared<UIAElement>(focusedElement);
        CFRelease(focusedElement);
        return result;
    }

    std::shared_ptr<IUIAElement> getElementFromPoint(const Point& point) override {
        if (!initialized_) return nullptr;

        AXUIElementRef systemWide = AXUIElementCreateSystemWide();
        if (!systemWide) return nullptr;

        AXUIElementRef element = nullptr;
        AXError err = AXUIElementCopyElementAtPosition(systemWide, point.x, point.y, &element);
        CFRelease(systemWide);
        if (err != kAXErrorSuccess || !element) return nullptr;

        auto result = std::make_shared<UIAElement>(element);
        CFRelease(element);
        return result;
    }

    std::shared_ptr<IUIAElement> findElement(const UIASelector& selector) override {
        if (!initialized_) return nullptr;

        AXUIElementRef systemWide = AXUIElementCreateSystemWide();
        if (!systemWide) return nullptr;

        AXUIElementRef focusedApp = nullptr;
        AXError err = AXUIElementCopyAttributeValue(systemWide, kAXFocusedApplicationAttribute,
                                                    reinterpret_cast<CFTypeRef*>(&focusedApp));
        CFRelease(systemWide);
        if (err != kAXErrorSuccess || !focusedApp) {
            return nullptr;
        }

        auto result = findElementRecursive(focusedApp, selector);
        CFRelease(focusedApp);
        return result;
    }

    // Plan 6: new method implementations
    std::shared_ptr<IUIAElement> getElementFromWindow(uint64_t hwnd) override {
        if (!initialized_) return nullptr;
        // Mac has no HWND concept; the hwnd parameter is interpreted as the target process's PID (documented)
        pid_t pid = static_cast<pid_t>(hwnd);
        AXUIElementRef app = AXUIElementCreateApplication(pid);
        if (!app) return nullptr;
        auto result = std::make_shared<UIAElement>(app);
        CFRelease(app);
        return result;
    }

    std::vector<std::shared_ptr<IUIAElement>> findAllByRole(UIARole role) override {
        std::vector<std::shared_ptr<IUIAElement>> results;
        if (!initialized_ || role == UIARole::Unknown) return results;
        AXUIElementRef systemWide = AXUIElementCreateSystemWide();
        if (!systemWide) return results;
        AXUIElementRef focusedApp = nullptr;
        if (AXUIElementCopyAttributeValue(systemWide, kAXFocusedApplicationAttribute,
                                          reinterpret_cast<CFTypeRef*>(&focusedApp)) == kAXErrorSuccess && focusedApp) {
            findAllRecursive(focusedApp, role, results);
            CFRelease(focusedApp);
        }
        CFRelease(systemWide);
        return results;
    }

    std::shared_ptr<IUIAElement> waitForElement(const UIASelector& selector, int timeoutMs) override {
        if (!initialized_) return nullptr;
        const int stepMs = 100;
        int elapsed = 0;
        while (elapsed < timeoutMs) {
            auto result = findElement(selector);
            if (result) return result;
            std::this_thread::sleep_for(std::chrono::milliseconds(stepMs));
            elapsed += stepMs;
        }
        return findElement(selector); // one last lookup before timeout
    }

    // Plan 6 Phase 2: event listening implementation
    uint64_t addPropertyChangedListener(const UIASelector& selector, UIAEventCallback cb) override {
        return addListenerCommon(selector, std::move(cb), false);
    }
    uint64_t addStructureChangedListener(const UIASelector& selector, UIAEventCallback cb) override {
        return addListenerCommon(selector, std::move(cb), true);
    }
    bool removeEventListener(uint64_t listenerId) override {
        std::unique_ptr<MacUiaEventListener> listener;
        {
            std::lock_guard<std::mutex> lock(listenersMutex_);
            auto it = listeners_.find(listenerId);
            if (it == listeners_.end()) return false;
            listener = std::move(it->second);
            listeners_.erase(it);
        }
        if (listener) cleanupListener(*listener);
        return true;
    }

    std::string getBackendName() const override { return "macOS Accessibility API"; }
    bool isAvailable() const override { return initialized_; }

private:
    bool initialized_ = false;

    uint64_t nextListenerId_ = 1;
    std::map<uint64_t, std::unique_ptr<MacUiaEventListener>> listeners_;
    std::mutex listenersMutex_;

    // Resolve the scope element: all-empty selector -> frontmost application;
    // non-empty -> findElement to match an element. Returns a retained
    // AXUIElementRef (caller is responsible for CFRelease) plus the output
    // pid; nullptr on failure.
    AXUIElementRef resolveScopeElement(const UIASelector& selector, pid_t& outPid) {
        outPid = 0;
        AXUIElementRef scopeRef = nullptr;
        bool selectorEmpty = selector.name.empty() && selector.id.empty() &&
                             selector.className.empty() && selector.role == UIARole::Unknown &&
                             selector.text.empty();
        if (selectorEmpty) {
            AXUIElementRef systemWide = AXUIElementCreateSystemWide();
            if (systemWide) {
                AXError err = AXUIElementCopyAttributeValue(systemWide, kAXFocusedApplicationAttribute,
                                              reinterpret_cast<CFTypeRef*>(&scopeRef));
                if (err != kAXErrorSuccess) scopeRef = nullptr;
                CFRelease(systemWide);
            }
        } else {
            auto scope = findElement(selector);
            if (scope) {
                scopeRef = static_cast<UIAElement*>(scope.get())->elementRef();
                if (scopeRef) CFRetain(scopeRef);
            }
        }
        if (scopeRef) AXUIElementGetPid(scopeRef, &outPid);
        return scopeRef;
    }

    uint64_t addListenerCommon(const UIASelector& selector, UIAEventCallback cb, bool structureChanged) {
        if (!initialized_) return 0;
        pid_t pid = 0;
        AXUIElementRef elemRef = resolveScopeElement(selector, pid);
        if (!elemRef || pid == 0) {
            if (elemRef) CFRelease(elemRef);
            return 0;
        }
        auto listener = std::make_unique<MacUiaEventListener>();
        listener->callback = std::move(cb);
        listener->structureChanged = structureChanged;
        listener->element = elemRef;  // takes ownership of the retained elemRef (CFReleased when the listener is destructed)

        AXObserverRef observer = nullptr;
        if (AXObserverCreate(pid, macUiaObserverCallback, &observer) != kAXErrorSuccess || !observer) {
            CFRelease(elemRef);
            return 0;
        }
        listener->observer = observer;

        CFStringRef notification = structureChanged ? kAXCreatedNotification : kAXValueChangedNotification;
        if (AXObserverAddNotification(observer, elemRef, notification, listener.get()) != kAXErrorSuccess) {
            CFRelease(observer);
            CFRelease(elemRef);
            return 0;
        }

        // Start a dedicated run loop thread to dispatch observer callbacks
        MacUiaEventListener* raw = listener.get();
        listener->runLoopThread = std::thread([raw]() {
            CFRunLoopRef loop = CFRunLoopGetCurrent();
            CFRunLoopAddSource(loop, AXObserverGetRunLoopSource(raw->observer), kCFRunLoopDefaultMode);
            {
                std::lock_guard<std::mutex> lk(raw->loopMutex);
                raw->loop = loop;
                raw->loopReady = true;
            }
            raw->loopCv.notify_all();
            CFRunLoopRun();  // blocks until CFRunLoopStop
        });

        std::lock_guard<std::mutex> lock(listenersMutex_);
        uint64_t id = nextListenerId_++;
        listeners_[id] = std::move(listener);
        return id;
    }

    void cleanupListener(MacUiaEventListener& l) {
        if (l.observer && l.element) {
            CFStringRef notification = l.structureChanged ? kAXCreatedNotification : kAXValueChangedNotification;
            AXError rmErr = AXObserverRemoveNotification(l.observer, l.element, notification);
            if (rmErr != kAXErrorSuccess) {
                spdlog::warn("[UIA] AXObserverRemoveNotification failed: {}", static_cast<int>(rmErr));
            }
        }
        // Wait for the run loop thread to publish loop (with a 2s timeout guard),
        // closing the cross-thread read/write visibility window on raw->loop
        {
            std::unique_lock<std::mutex> lk(l.loopMutex);
            l.loopCv.wait_for(lk, std::chrono::seconds(2), [&l]{ return l.loopReady; });
        }
        // Remove the notification before stopping the loop, so no callbacks linger
        // after the stop wakes the thread
        if (l.loop) CFRunLoopStop(l.loop);
        if (l.runLoopThread.joinable()) l.runLoopThread.join();
        if (l.observer) CFRelease(l.observer);
        if (l.element) CFRelease(l.element);
    }

    std::shared_ptr<IUIAElement> findElementRecursive(AXUIElementRef parent, const UIASelector& selector) {
        if (!parent) return nullptr;

        auto current = std::make_shared<UIAElement>(parent);
        if (selector.matches(current->getInfo())) {
            return current;
        }

        // Recursively find child elements
        CFArrayRef children = nullptr;
        if (AXUIElementCopyAttributeValues(parent, kAXChildrenAttribute, 0, 100, &children) != kAXErrorSuccess || !children) {
            return nullptr;
        }

        CFIndex count = CFArrayGetCount(children);
        for (CFIndex i = 0; i < count; ++i) {
            AXUIElementRef child = (AXUIElementRef)CFArrayGetValueAtIndex(children, i);
            if (!child) continue;

            CFRetain(child);
            auto result = findElementRecursive(child, selector);
            CFRelease(child);

            if (result) {
                CFRelease(children);
                return result;
            }
        }

        CFRelease(children);
        return nullptr;
    }

    void findAllRecursive(AXUIElementRef parent, UIARole role, std::vector<std::shared_ptr<IUIAElement>>& results) {
        if (!parent) return;
        auto current = std::make_shared<UIAElement>(parent);
        if (current->getRole() == role) results.push_back(current);
        CFArrayRef children = nullptr;
        if (AXUIElementCopyAttributeValues(parent, kAXChildrenAttribute, 0, 100, &children) != kAXErrorSuccess || !children) {
            return;
        }
        CFIndex count = CFArrayGetCount(children);
        for (CFIndex i = 0; i < count; ++i) {
            AXUIElementRef child = (AXUIElementRef)CFArrayGetValueAtIndex(children, i);
            if (!child) continue;
            CFRetain(child);
            findAllRecursive(child, role, results);
            CFRelease(child);
        }
        CFRelease(children);
    }
};

} // namespace wingman

std::unique_ptr<wingman::IUIAManager> createUIAManager() {
    return std::make_unique<wingman::UIAManager>();
}

#endif // __APPLE__
