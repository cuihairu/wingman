#ifdef _WIN32
#include <windows.h>
#include <ole2.h>
#include <uiautomation.h>
#include <atlbase.h>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uiautomationcore.lib")
#endif

#include "wingman/ui_automation.hpp"
#include "wingman/platform/input_factory.hpp"
#include <spdlog/spdlog.h>
#include <memory>
#include <thread>
#include <chrono>
#include <atomic>
#include <map>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <functional>

#ifdef _WIN32

namespace wingman {

class UIAElement : public IUIAElement {
public:
    explicit UIAElement(CComPtr<IUIAutomationElement> element, CComPtr<IUIAutomation> automation = nullptr)
        : element_(element), automation_(automation) {}

    std::string getName() const override {
        if (!element_) return "";
        CComBSTR name;
        if (SUCCEEDED(element_->get_CurrentName(&name)) && name) {
            CW2A converted(name);
            return std::string(converted);
        }
        return "";
    }

    std::string getId() const override {
        if (!element_) return "";
        CComBSTR bstr;
        if (SUCCEEDED(element_->get_CurrentAutomationId(&bstr)) && bstr) {
            CW2A converted(bstr);
            return std::string(converted);
        }
        return "";
    }

    std::string getClassName() const override {
        if (!element_) return "";
        CComBSTR bstr;
        if (SUCCEEDED(element_->get_CurrentClassName(&bstr)) && bstr) {
            CW2A converted(bstr);
            return std::string(converted);
        }
        return "";
    }

    UIARole getRole() const override {
        CONTROLTYPEID controlType = 0;
        if (element_ && SUCCEEDED(element_->get_CurrentControlType(&controlType))) {
            return controlTypeToRole(controlType);
        }
        return UIARole::Unknown;
    }

    Rect getBounds() const override {
        if (!element_) return Rect{};
        RECT rect;
        if (SUCCEEDED(element_->get_CurrentBoundingRectangle(&rect))) {
            return Rect{rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top};
        }
        return Rect{};
    }

    bool isVisible() const override {
        if (!element_) return false;
        BOOL isOffscreen = FALSE;
        return SUCCEEDED(element_->get_CurrentIsOffscreen(&isOffscreen)) && !isOffscreen;
    }

    bool isEnabled() const override {
        if (!element_) return false;
        BOOL isEnabled = FALSE;
        return SUCCEEDED(element_->get_CurrentIsEnabled(&isEnabled)) && isEnabled;
    }

    std::string getText() const override {
        CComPtr<IUIAutomationValuePattern> valuePattern;
        if (element_ && SUCCEEDED(element_->GetCurrentPatternAs(UIA_ValuePatternId,
            __uuidof(IUIAutomationValuePattern), reinterpret_cast<void**>(&valuePattern))) && valuePattern) {
            CComBSTR value;
            if (SUCCEEDED(valuePattern->get_CurrentValue(&value)) && value) {
                CW2A converted(value);
                return std::string(converted);
            }
        }
        return getName();
    }

    bool setText(const std::string& text) override {
        CComPtr<IUIAutomationValuePattern> valuePattern;
        if (element_ && SUCCEEDED(element_->GetCurrentPatternAs(UIA_ValuePatternId,
            __uuidof(IUIAutomationValuePattern), reinterpret_cast<void**>(&valuePattern))) && valuePattern) {
            CComBSTR value = CComBSTR(text.c_str());
            return SUCCEEDED(valuePattern->SetValue(value));
        }
        return false;
    }

    bool click() override {
        CComPtr<IUIAutomationInvokePattern> invokePattern;
        if (element_ && SUCCEEDED(element_->GetCurrentPatternAs(UIA_InvokePatternId,
            __uuidof(IUIAutomationInvokePattern), reinterpret_cast<void**>(&invokePattern))) && invokePattern) {
            return SUCCEEDED(invokePattern->Invoke());
        }
        return false;
    }

    bool rightClick() override {
        if (!element_) return false;
        RECT rect;
        if (FAILED(element_->get_CurrentBoundingRectangle(&rect))) return false;
        POINT center = { rect.left + (rect.right - rect.left) / 2,
                         rect.top + (rect.bottom - rect.top) / 2 };
        auto input = wingman::platform::defaultSharedInput();
        if (!input) return false;
        input->mouseMove(center.x, center.y);
        input->mouseClick(wingman::platform::MouseButton::Right);
        return true;
    }

    bool setFocus() override {
        return element_ && SUCCEEDED(element_->SetFocus());
    }

    bool hasFocus() const override {
        if (!element_) return false;
        BOOL hasFocus = FALSE;
        return SUCCEEDED(element_->get_CurrentHasKeyboardFocus(&hasFocus)) && hasFocus;
    }

    bool isChecked() const override {
        CComPtr<IUIAutomationTogglePattern> togglePattern;
        if (element_ && SUCCEEDED(element_->GetCurrentPatternAs(UIA_TogglePatternId,
            __uuidof(IUIAutomationTogglePattern), reinterpret_cast<void**>(&togglePattern))) && togglePattern) {
            ToggleState state;
            if (SUCCEEDED(togglePattern->get_CurrentToggleState(&state))) {
                return state == ToggleState_On;
            }
        }
        return false;
    }

    bool setChecked(bool checked) override {
        CComPtr<IUIAutomationTogglePattern> togglePattern;
        if (element_ && SUCCEEDED(element_->GetCurrentPatternAs(UIA_TogglePatternId,
            __uuidof(IUIAutomationTogglePattern), reinterpret_cast<void**>(&togglePattern))) && togglePattern) {
            // Check current state first
            ToggleState current;
            if (SUCCEEDED(togglePattern->get_CurrentToggleState(&current))) {
                bool isCurrentlyChecked = (current == ToggleState_On);
                if (isCurrentlyChecked != checked) {
                    // State mismatch, toggle it
                    return SUCCEEDED(togglePattern->Toggle());
                }
                return true;
            }
        }
        return false;
    }

    bool isValid() const override {
        if (!element_) return false;
        BOOL isOffscreen = FALSE;
        return SUCCEEDED(element_->get_CurrentIsOffscreen(&isOffscreen));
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

    // Platform-internal accessor: used by UIAManager event listening (reached via a same-file static_cast)
    CComPtr<IUIAutomationElement> elementRef() const { return element_; }

    // Plan 6: new method implementations
    std::vector<std::shared_ptr<IUIAElement>> getChildren() override {
        std::vector<std::shared_ptr<IUIAElement>> results;
        if (!element_ || !automation_) return results;

        CComPtr<IUIAutomationTreeWalker> walker;
        if (FAILED(automation_->get_RawViewWalker(&walker)) || !walker) return results;

        CComPtr<IUIAutomationElement> child;
        if (FAILED(walker->GetFirstChildElement(element_, &child))) return results;

        while (child) {
            results.push_back(std::make_shared<UIAElement>(child, automation_));
            CComPtr<IUIAutomationElement> next;
            if (FAILED(walker->GetNextSiblingElement(child, &next))) break;
            child = next;
        }
        return results;
    }

    std::shared_ptr<IUIAElement> getParent() override {
        if (!element_ || !automation_) return nullptr;

        CComPtr<IUIAutomationTreeWalker> walker;
        if (FAILED(automation_->get_RawViewWalker(&walker)) || !walker) return nullptr;

        CComPtr<IUIAutomationElement> parent;
        if (FAILED(walker->GetParentElement(element_, &parent)) || !parent) return nullptr;
        return std::make_shared<UIAElement>(parent, automation_);
    }

    bool select() override {
        if (!element_) return false;
        CComPtr<IUIAutomationSelectionItemPattern> pattern;
        if (FAILED(element_->GetCurrentPatternAs(UIA_SelectionItemPatternId,
            __uuidof(IUIAutomationSelectionItemPattern), reinterpret_cast<void**>(&pattern))) || !pattern) return false;
        return SUCCEEDED(pattern->Select());
    }

    std::shared_ptr<IUIAElement> getSelection() override {
        if (!element_) return nullptr;
        CComPtr<IUIAutomationSelectionPattern> pattern;
        if (FAILED(element_->GetCurrentPatternAs(UIA_SelectionPatternId,
            __uuidof(IUIAutomationSelectionPattern), reinterpret_cast<void**>(&pattern))) || !pattern) return nullptr;
        CComPtr<IUIAutomationElementArray> selection;
        if (FAILED(pattern->GetCurrentSelection(&selection)) || !selection) return nullptr;
        int count = 0;
        if (FAILED(selection->get_Length(&count)) || count <= 0) return nullptr;
        CComPtr<IUIAutomationElement> first;
        if (FAILED(selection->GetElement(0, &first)) || !first) return nullptr;
        return std::make_shared<UIAElement>(first, automation_);
    }

    bool expand() override {
        if (!element_) return false;
        CComPtr<IUIAutomationExpandCollapsePattern> pattern;
        if (FAILED(element_->GetCurrentPatternAs(UIA_ExpandCollapsePatternId,
            __uuidof(IUIAutomationExpandCollapsePattern), reinterpret_cast<void**>(&pattern))) || !pattern) return false;
        return SUCCEEDED(pattern->Expand());
    }

    bool collapse() override {
        if (!element_) return false;
        CComPtr<IUIAutomationExpandCollapsePattern> pattern;
        if (FAILED(element_->GetCurrentPatternAs(UIA_ExpandCollapsePatternId,
            __uuidof(IUIAutomationExpandCollapsePattern), reinterpret_cast<void**>(&pattern))) || !pattern) return false;
        return SUCCEEDED(pattern->Collapse());
    }

    bool isExpanded() const override {
        if (!element_) return false;
        CComPtr<IUIAutomationExpandCollapsePattern> pattern;
        if (FAILED(element_->GetCurrentPatternAs(UIA_ExpandCollapsePatternId,
            __uuidof(IUIAutomationExpandCollapsePattern), reinterpret_cast<void**>(&pattern))) || !pattern) return false;
        ExpandCollapseState state;
        if (FAILED(pattern->get_CurrentExpandCollapseState(&state))) return false;
        return state == ExpandCollapseState_Expanded;
    }

    bool doubleClick() override {
        // Simple implementation: invoke click twice
        if (!click()) return false;
        return click();
    }

private:
    CComPtr<IUIAutomationElement> element_;
    CComPtr<IUIAutomation> automation_;  // Plan 6: holds the automation reference, used for TreeWalker etc.

    static UIARole controlTypeToRole(CONTROLTYPEID controlType) {
        switch (controlType) {
            case UIA_ButtonControlTypeId: return UIARole::Button;
            case UIA_CheckBoxControlTypeId: return UIARole::CheckBox;
            case UIA_ComboBoxControlTypeId: return UIARole::ComboBox;
            case UIA_EditControlTypeId: return UIARole::TextBox;
            case UIA_WindowControlTypeId: return UIARole::Window;
            case UIA_RadioButtonControlTypeId: return UIARole::RadioButton;
            case UIA_ListControlTypeId: return UIARole::ListBox;
            case UIA_ListItemControlTypeId: return UIARole::ListItem;
            case UIA_MenuControlTypeId: return UIARole::Menu;
            case UIA_MenuItemControlTypeId: return UIARole::MenuItem;
            case UIA_TableControlTypeId: return UIARole::Table;
            case UIA_TreeControlTypeId: return UIARole::Tree;
            case UIA_TreeItemControlTypeId: return UIARole::TreeItem;
            case UIA_HyperlinkControlTypeId: return UIARole::Hyperlink;
            case UIA_ImageControlTypeId: return UIARole::Image;
            case UIA_SliderControlTypeId: return UIARole::Slider;
            case UIA_SpinnerControlTypeId: return UIARole::Spinner;
            case UIA_ProgressBarControlTypeId: return UIARole::ProgressBar;
            case UIA_TabControlTypeId: return UIARole::Tab;
            case UIA_TabItemControlTypeId: return UIARole::TabItem;
            default: return UIARole::Unknown;
        }
    }
};

// ========== Plan 6 Phase 2: Windows UIA event listening (COM)==========
// COM event handler callbacks fire on UIA's internal RPC thread and invoke
// the script callable from there. Callable thread-safety is the script
// layer's responsibility, enforced via the callableThreadSafe check in
// on_property_changed and friends.
class WinUiaPropertyChangedHandler : public IUIAutomationPropertyChangedEventHandler {
public:
    WinUiaPropertyChangedHandler(CComPtr<IUIAutomation> automation, wingman::IUIAManager::UIAEventCallback cb)
        : automation_(automation), callback_(std::move(cb)), refCount_(1) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refCount_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG c = InterlockedDecrement(&refCount_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationPropertyChangedEventHandler)) {
            *ppv = static_cast<IUIAutomationPropertyChangedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(IUIAutomationElement* sender, PROPERTYID /*propertyId*/, VARIANT /*newValue*/) override {
        if (callback_ && sender) {
            try {
                callback_(std::make_shared<UIAElement>(sender, automation_));
            } catch (const std::exception& e) {
                spdlog::error("[UIA] Win property-changed callback exception: {}", e.what());
            } catch (...) {
                spdlog::error("[UIA] Win property-changed callback unknown exception");
            }
        }
        return S_OK;
    }
private:
    CComPtr<IUIAutomation> automation_;
    wingman::IUIAManager::UIAEventCallback callback_;
    LONG refCount_;
};

class WinUiaStructureChangedHandler : public IUIAutomationStructureChangedEventHandler {
public:
    WinUiaStructureChangedHandler(CComPtr<IUIAutomation> automation, wingman::IUIAManager::UIAEventCallback cb)
        : automation_(automation), callback_(std::move(cb)), refCount_(1) {}

    ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refCount_)); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG c = InterlockedDecrement(&refCount_);
        if (c == 0) delete this;
        return static_cast<ULONG>(c);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(IUIAutomationStructureChangedEventHandler)) {
            *ppv = static_cast<IUIAutomationStructureChangedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE HandleStructureChangedEvent(IUIAutomationElement* sender, StructureChangeType /*changeType*/, SAFEARRAY* /*runtimeId*/) override {
        if (callback_ && sender) {
            try {
                callback_(std::make_shared<UIAElement>(sender, automation_));
            } catch (const std::exception& e) {
                spdlog::error("[UIA] Win structure-changed callback exception: {}", e.what());
            } catch (...) {
                spdlog::error("[UIA] Win structure-changed callback unknown exception");
            }
        }
        return S_OK;
    }
private:
    CComPtr<IUIAutomation> automation_;
    wingman::IUIAManager::UIAEventCallback callback_;
    LONG refCount_;
};

class UIAManager : public IUIAManager {
public:
    ~UIAManager() {
        // Fallback: paths that never call shutdown() explicitly (e.g. exceptions)
        // still clean up listeners and join the event thread, avoiding a
        // joinable-thread destructor triggering std::terminate.
        if (initialized_) shutdown();
    }

    bool initialize() override {
        if (initialized_) return true;
        HRESULT hr = automation_.CoCreateInstance(__uuidof(CUIAutomation8));
        if (FAILED(hr)) {
            spdlog::error("Failed to create UIAutomation: 0x{:X}", hr);
            return false;
        }
        initialized_ = true;
        return true;
    }

    void shutdown() override {
        // Clean up all event listeners first (must happen before the event
        // thread stops, as cleanupListener depends on the event thread)
        std::map<uint64_t, std::unique_ptr<WinUiaEventListener>> toCleanup;
        {
            std::lock_guard<std::mutex> lk(listenersMutex_);
            toCleanup.swap(listeners_);
        }
        for (auto& kv : toCleanup) {
            if (kv.second) cleanupListener(*kv.second);
        }
        // Stop the event thread
        if (eventThread_.joinable()) {
            {
                std::lock_guard<std::mutex> lk(eventMutex_);
                eventStop_ = true;
            }
            eventCv_.notify_all();
            eventThread_.join();
        }
        automation_.Release();
        initialized_ = false;
    }

    std::shared_ptr<IUIAElement> getFocusedElement() override {
        if (!initialized_) return nullptr;
        CComPtr<IUIAutomationElement> focused;
        if (FAILED(automation_->GetFocusedElement(&focused))) return nullptr;
        return std::make_shared<UIAElement>(focused, automation_);
    }

    std::shared_ptr<IUIAElement> getElementFromPoint(const Point& point) override {
        if (!initialized_) return nullptr;
        CComPtr<IUIAutomationElement> element;
        POINT pt = { point.x, point.y };
        if (FAILED(automation_->ElementFromPoint(pt, &element))) return nullptr;
        return std::make_shared<UIAElement>(element, automation_);
    }

    std::shared_ptr<IUIAElement> findElement(const UIASelector& selector) override {
        if (!initialized_) return nullptr;

        CComPtr<IUIAutomationElement> root;
        if (FAILED(automation_->GetRootElement(&root)) || !root) return nullptr;

        return findElementRecursive(root, selector);
    }

    // Plan 6: new method implementations
    std::shared_ptr<IUIAElement> getElementFromWindow(uint64_t hwnd) override {
        if (!initialized_) return nullptr;
        CComPtr<IUIAutomationElement> element;
        if (FAILED(automation_->ElementFromHandle(reinterpret_cast<UIA_HWND>(hwnd), &element))) return nullptr;
        return std::make_shared<UIAElement>(element, automation_);
    }

    std::vector<std::shared_ptr<IUIAElement>> findAllByRole(UIARole role) override {
        std::vector<std::shared_ptr<IUIAElement>> results;
        if (!initialized_ || role == UIARole::Unknown) return results;

        CComPtr<IUIAutomationElement> root;
        if (FAILED(automation_->GetRootElement(&root)) || !root) return results;

        // UIARole -> ControlType mapping
        CONTROLTYPEID controlType = 0;
        switch (role) {
            case UIARole::Button: controlType = UIA_ButtonControlTypeId; break;
            case UIARole::CheckBox: controlType = UIA_CheckBoxControlTypeId; break;
            case UIARole::ComboBox: controlType = UIA_ComboBoxControlTypeId; break;
            case UIARole::TextBox: controlType = UIA_EditControlTypeId; break;
            case UIARole::Window: controlType = UIA_WindowControlTypeId; break;
            case UIARole::RadioButton: controlType = UIA_RadioButtonControlTypeId; break;
            case UIARole::ListBox: controlType = UIA_ListControlTypeId; break;
            case UIARole::ListItem: controlType = UIA_ListItemControlTypeId; break;
            case UIARole::Menu: controlType = UIA_MenuControlTypeId; break;
            case UIARole::MenuItem: controlType = UIA_MenuItemControlTypeId; break;
            case UIARole::Table: controlType = UIA_TableControlTypeId; break;
            case UIARole::Tree: controlType = UIA_TreeControlTypeId; break;
            case UIARole::TreeItem: controlType = UIA_TreeItemControlTypeId; break;
            case UIARole::Hyperlink: controlType = UIA_HyperlinkControlTypeId; break;
            case UIARole::Image: controlType = UIA_ImageControlTypeId; break;
            case UIARole::Slider: controlType = UIA_SliderControlTypeId; break;
            case UIARole::Spinner: controlType = UIA_SpinnerControlTypeId; break;
            case UIARole::ProgressBar: controlType = UIA_ProgressBarControlTypeId; break;
            case UIARole::Tab: controlType = UIA_TabControlTypeId; break;
            case UIARole::TabItem: controlType = UIA_TabItemControlTypeId; break;
            default: return results;
        }

        CComPtr<IUIAutomationCondition> cond;
        CComVariant controlTypeValue(controlType);
        if (FAILED(automation_->CreatePropertyCondition(UIA_ControlTypePropertyId, controlTypeValue, &cond)) || !cond) return results;

        CComPtr<IUIAutomationElementArray> array;
        if (FAILED(root->FindAll(TreeScope_Descendants, cond, &array)) || !array) return results;

        int count = 0;
        if (FAILED(array->get_Length(&count))) return results;
        for (int i = 0; i < count; ++i) {
            CComPtr<IUIAutomationElement> elem;
            if (SUCCEEDED(array->GetElement(i, &elem)) && elem) {
                results.push_back(std::make_shared<UIAElement>(elem, automation_));
            }
        }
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
        if (!initialized_) return 0;
        CComPtr<IUIAutomationElement> scope = resolveScopeElement(selector);
        if (!scope) return 0;

        auto listener = std::make_unique<WinUiaEventListener>();
        listener->scopeElement = scope;
        listener->structureChanged = false;
        // Watch the common properties: name/value/enabled/visible
        PROPERTYID propIds[] = { UIA_NamePropertyId, UIA_ValueValuePropertyId,
                                 UIA_IsEnabledPropertyId, UIA_IsOffscreenPropertyId };
        auto* handler = new WinUiaPropertyChangedHandler(automation_, std::move(cb));
        listener->propHandler = handler;

        HRESULT hrAdd = E_FAIL;
        runOnEventThread([this, &scope, handler, &hrAdd, &propIds]() {
            hrAdd = automation_->AddPropertyChangedEventHandlerNativeArray(scope, TreeScope_Subtree, nullptr, handler, propIds, 4);
        });
        if (FAILED(hrAdd)) {
            handler->Release();  // clean up the new reference
            spdlog::warn("[UIA] AddPropertyChangedEventHandler failed: 0x{:X}", static_cast<unsigned long>(hrAdd));
            return 0;
        }

        std::lock_guard<std::mutex> lk(listenersMutex_);
        uint64_t id = nextListenerId_++;
        listeners_[id] = std::move(listener);
        return id;
    }

    uint64_t addStructureChangedListener(const UIASelector& selector, UIAEventCallback cb) override {
        if (!initialized_) return 0;
        CComPtr<IUIAutomationElement> scope = resolveScopeElement(selector);
        if (!scope) return 0;

        auto listener = std::make_unique<WinUiaEventListener>();
        listener->scopeElement = scope;
        listener->structureChanged = true;
        auto* handler = new WinUiaStructureChangedHandler(automation_, std::move(cb));
        listener->structHandler = handler;

        HRESULT hrAdd = E_FAIL;
        runOnEventThread([this, &scope, handler, &hrAdd]() {
            hrAdd = automation_->AddStructureChangedEventHandler(scope, TreeScope_Subtree, nullptr, handler);
        });
        if (FAILED(hrAdd)) {
            handler->Release();
            spdlog::warn("[UIA] AddStructureChangedEventHandler failed: 0x{:X}", static_cast<unsigned long>(hrAdd));
            return 0;
        }

        std::lock_guard<std::mutex> lk(listenersMutex_);
        uint64_t id = nextListenerId_++;
        listeners_[id] = std::move(listener);
        return id;
    }

    bool removeEventListener(uint64_t listenerId) override {
        std::unique_ptr<WinUiaEventListener> listener;
        {
            std::lock_guard<std::mutex> lk(listenersMutex_);
            auto it = listeners_.find(listenerId);
            if (it == listeners_.end()) return false;
            listener = std::move(it->second);
            listeners_.erase(it);
        }
        if (listener) cleanupListener(*listener);
        return true;
    }

    std::string getBackendName() const override { return "Windows UIAutomation"; }
    bool isAvailable() const override { return initialized_; }

private:
    CComPtr<IUIAutomation> automation_;
    bool initialized_ = false;

    // Plan 6 Phase 2: event listening
    struct WinUiaEventListener {
        CComPtr<IUIAutomationElement> scopeElement;
        WinUiaPropertyChangedHandler* propHandler = nullptr;       // raw pointer, manually Released
        WinUiaStructureChangedHandler* structHandler = nullptr;
        bool structureChanged = false;
    };
    uint64_t nextListenerId_ = 1;
    std::map<uint64_t, std::unique_ptr<WinUiaEventListener>> listeners_;
    std::mutex listenersMutex_;

    // Dedicated event thread (MTA; COM Add/RemoveEventHandler must run on the COM-initialized thread)
    std::thread eventThread_;
    std::mutex eventMutex_;
    std::condition_variable eventCv_;
    std::queue<std::function<void()>> eventTasks_;
    std::atomic<bool> eventStop_{false};
    std::once_flag eventThreadStartFlag_;

    void ensureEventThread() {
        std::call_once(eventThreadStartFlag_, [this]() {
            eventThread_ = std::thread([this]() {
                // UIA events registered with MTA; callbacks fire on UIA's
                // internal RPC thread, so no user message pump is needed
                CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                while (true) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lk(eventMutex_);
                        eventCv_.wait(lk, [this]{ return eventStop_.load() || !eventTasks_.empty(); });
                        if (eventStop_.load() && eventTasks_.empty()) break;
                        if (!eventTasks_.empty()) { task = std::move(eventTasks_.front()); eventTasks_.pop(); }
                    }
                    if (task) {
                        try { task(); } catch (const std::exception& e) {
                            spdlog::error("[UIA] Win event-thread task exception: {}", e.what());
                        } catch (...) {
                            spdlog::error("[UIA] Win event-thread task unknown exception");
                        }
                    }
                }
                CoUninitialize();
            });
        });
    }

    // Synchronously execute a COM operation on the event thread and wait for
    // completion. Note: this function synchronously waits on task
    // (doneCv.wait), so caller-captured locals referenced by the task
    // (scope/handler/propIds/hrAdd etc.) stay live while the task runs.
    // Do not make it asynchronous, or those references would dangle.
    void runOnEventThread(const std::function<void()>& task) {
        ensureEventThread();
        std::mutex doneMutex;
        std::condition_variable doneCv;
        bool done = false;
        {
            std::lock_guard<std::mutex> lk(eventMutex_);
            eventTasks_.push([&task, &doneMutex, &doneCv, &done]() {
                task();
                std::lock_guard<std::mutex> dk(doneMutex);
                done = true;
                doneCv.notify_one();
            });
        }
        eventCv_.notify_one();
        std::unique_lock<std::mutex> lk(doneMutex);
        doneCv.wait(lk, [&]{ return done; });
    }

    // scope resolution: all-empty selector -> root; non-empty -> findElement
    // to match an element; nullptr on failure
    CComPtr<IUIAutomationElement> resolveScopeElement(const UIASelector& selector) {
        bool selectorEmpty = selector.name.empty() && selector.id.empty() &&
                             selector.className.empty() && selector.role == UIARole::Unknown &&
                             selector.text.empty();
        if (selectorEmpty) {
            CComPtr<IUIAutomationElement> root;
            if (FAILED(automation_->GetRootElement(&root)) || !root) return nullptr;
            return root;
        }
        auto scope = findElement(selector);
        if (!scope) return nullptr;
        return static_cast<UIAElement*>(scope.get())->elementRef();
    }

    void cleanupListener(WinUiaEventListener& l) {
        runOnEventThread([this, &l]() {
            if (l.structureChanged && l.structHandler && l.scopeElement) {
                HRESULT hr = automation_->RemoveStructureChangedEventHandler(l.scopeElement, l.structHandler);
                if (FAILED(hr)) spdlog::warn("[UIA] RemoveStructureChangedEventHandler failed: 0x{:X}", static_cast<unsigned long>(hr));
            } else if (l.propHandler && l.scopeElement) {
                HRESULT hr = automation_->RemovePropertyChangedEventHandler(l.scopeElement, l.propHandler);
                if (FAILED(hr)) spdlog::warn("[UIA] RemovePropertyChangedEventHandler failed: 0x{:X}", static_cast<unsigned long>(hr));
            }
        });
        // After RemoveEventHandler, UIA releases its handler reference; then
        // Release our new reference (refCount->0 delete)
        if (l.propHandler) { l.propHandler->Release(); l.propHandler = nullptr; }
        if (l.structHandler) { l.structHandler->Release(); l.structHandler = nullptr; }
    }

    std::shared_ptr<IUIAElement> findElementRecursive(CComPtr<IUIAutomationElement> parent, const UIASelector& selector) {
        if (!parent) return nullptr;

        // Check if current element matches
        auto current = std::make_shared<UIAElement>(parent, automation_);
        if (selector.matches(current->getInfo())) {
            return current;
        }

        // Recursively find child elements
        CComPtr<IUIAutomationTreeWalker> walker;
        if (FAILED(automation_->get_ControlViewWalker(&walker)) || !walker) return nullptr;

        CComPtr<IUIAutomationElement> child;
        if (FAILED(walker->GetFirstChildElement(parent, &child))) return nullptr;

        while (child) {
            auto result = findElementRecursive(child, selector);
            if (result) return result;

            CComPtr<IUIAutomationElement> next;
            if (FAILED(walker->GetNextSiblingElement(child, &next))) break;
            child = next;
        }

        return nullptr;
    }
};

} // namespace wingman

std::unique_ptr<wingman::IUIAManager> createUIAManager() {
    return std::make_unique<wingman::UIAManager>();
}

#endif // _WIN32
