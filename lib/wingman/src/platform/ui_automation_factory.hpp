// UI Automation platform factory declaration.
// Platform-private implementations (src/platform/<os>) provide the concrete
// definition; unsupported platforms such as Linux/Unix provide a stub that
// returns nullptr, keeping the facade layer platform-neutral.
#pragma once

#include <memory>

namespace wingman {
class IUIAManager;
}

std::unique_ptr<wingman::IUIAManager> createUIAManager();
