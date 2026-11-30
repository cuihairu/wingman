// Linux UI Automation stub: CUIA has no macOS/iOS, so return nullptr and let the facade layer
// log a warning and fall back to empty semantics (same as the old non-Win/Mac ifdef branch).
#include "wingman/ui_automation.hpp"
#include "platform/ui_automation_factory.hpp"

std::unique_ptr<wingman::IUIAManager> createUIAManager() {
    return nullptr;
}
