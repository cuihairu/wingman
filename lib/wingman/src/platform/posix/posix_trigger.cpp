#include "wingman/trigger.hpp"
#include "wingman/event.hpp"
#include "wingman/script_manager.hpp"
#include "wingman/script/script_engine_factory.hpp"
#include "wingman/script/module_registry.hpp"
#include "wingman/platform/input_factory.hpp"

#if defined(__linux__) || defined(__APPLE__)

#include "wingman/screen.hpp"
#include "wingman/window.hpp"
#include "wingman/process.hpp"
#include <spdlog/spdlog.h>

#include <chrono>
#include <thread>
#include <algorithm>
#include <unordered_map>
#include <cstring>
#include <sys/time.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace wingman {

static uint64_t getTickCount() {
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    return static_cast<uint64_t>(tv.tv_sec * 1000 + tv.tv_usec / 1000);
}

TriggerManager::TriggerManager()
    : TriggerManager(platform::defaultSharedInput()) {}

TriggerManager::TriggerManager(std::shared_ptr<spdlog::logger> logger)
    : TriggerManager(platform::defaultSharedInput(), logger) {}

TriggerManager::TriggerManager(std::shared_ptr<platform::IInput> input)
    : TriggerManager(std::move(input), spdlog::default_logger()) {}

TriggerManager::TriggerManager(std::shared_ptr<platform::IInput> input, std::shared_ptr<spdlog::logger> logger)
    : m_running(false), m_scriptManager(nullptr), m_logger(logger), m_input(std::move(input)) {
    if (!m_logger) {
        m_logger = spdlog::default_logger();
    }
}

TriggerManager::~TriggerManager() {
    stop();
}

void TriggerManager::setScriptManager(ScriptManager* mgr) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_scriptManager = mgr;
}

void TriggerManager::setLogger(std::shared_ptr<spdlog::logger> logger) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_logger = logger ? logger : spdlog::default_logger();
}

void TriggerManager::setInput(std::shared_ptr<platform::IInput> input) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_input = std::move(input);
}

size_t TriggerManager::add(const TriggerConfig& config) {
    std::lock_guard<std::mutex> lock(m_mutex);

    static size_t nextId = 1;
    TriggerInstance instance;
    instance.id = nextId++;
    instance.config = config;
    instance.startTime = getTickCount();
    instance.lastTriggerTime = 0;
    instance.triggered = false;

    m_triggers.push_back(instance);
    return instance.id;
}

bool TriggerManager::update(size_t id, const TriggerConfig& config) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& t : m_triggers) {
        if (t.id == id) {
            t.config = config;
            t.lastTriggerTime = 0;
            t.triggered = false;
            return true;
        }
    }
    return false;
}

void TriggerManager::remove(size_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_triggers.erase(
        std::remove_if(m_triggers.begin(), m_triggers.end(),
            [id](const TriggerInstance& t) { return t.id == id; }),
        m_triggers.end()
    );
}

void TriggerManager::enable(size_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& t : m_triggers) {
        if (t.id == id) {
            t.config.enabled = true;
            break;
        }
    }
}

void TriggerManager::disable(size_t id) {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (auto& t : m_triggers) {
        if (t.id == id) {
            t.config.enabled = false;
            break;
        }
    }
}

void TriggerManager::start() {
    bool expected = false;
    if (!m_running.compare_exchange_strong(expected, true)) {
        return;
    }
    m_thread = std::thread(&TriggerManager::checkThread, this);
}

void TriggerManager::stop() {
    if (!m_running.exchange(false)) {
        return;
    }
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

bool TriggerManager::isRunning(size_t id) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& t : m_triggers) {
        if (t.id == id) {
            return t.config.enabled;
        }
    }
    return false;
}

std::vector<TriggerConfig> TriggerManager::getAllTriggerConfigs() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<TriggerConfig> result;
    result.reserve(m_triggers.size());
    for (const auto& t : m_triggers) {
        result.push_back(t.config);
    }
    return result;
}

std::vector<TriggerInstance> TriggerManager::getAllTriggerInstances() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_triggers;
}

std::optional<TriggerConfig> TriggerManager::getTriggerConfig(size_t id) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& t : m_triggers) {
        if (t.id == id) {
            return t.config;
        }
    }
    return std::nullopt;
}

bool TriggerManager::hasTrigger(size_t id) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& t : m_triggers) {
        if (t.id == id) {
            return true;
        }
    }
    return false;
}

size_t TriggerManager::getTriggerCount() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_triggers.size();
}

void TriggerManager::checkThread() {
    while (m_running.load()) {
        std::vector<TriggerInstance> snapshot;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            snapshot.reserve(m_triggers.size());
            for (const auto& trigger : m_triggers) {
                if (trigger.config.enabled) {
                    snapshot.push_back(trigger);
                }
            }
        }

        for (auto& trigger : snapshot) {
            if (!m_running.load()) {
                break;
            }

            if (!checkTrigger(trigger)) {
                continue;
            }

            std::vector<TriggerActionData> actions;
            std::optional<TriggerInstance> firedInstance;
            const uint64_t now = getTickCount();
            {
                std::lock_guard<std::mutex> lock(m_mutex);
                auto it = std::find_if(m_triggers.begin(), m_triggers.end(),
                    [id = trigger.id](const TriggerInstance& candidate) {
                        return candidate.id == id;
                    });

                if (it == m_triggers.end() || !it->config.enabled) {
                    continue;
                }

                if (now - it->lastTriggerTime < static_cast<uint64_t>(it->config.cooldown)) {
                    continue;
                }

                it->lastTriggerTime = now;
                actions = it->config.actions;

                if (it->config.oneShot) {
                    it->config.enabled = false;
                    it->triggered = true;
                }
                firedInstance = *it;
            }

            if (firedInstance) {
                // Unified event source: a hit is dispatched synchronously to
                // wingman.event (the script event.on subscription surface).
                // Same source and shape as the runtime's buffered trigger.fired
                // push; note emit runs subscriber callbacks synchronously and
                // this line is called from the watchLoop thread — script-side
                // non-thread-safe callables carry the same constraint as
                // systemwatch/filewatcher.
                EventHub::instance().emit("trigger.fired", {
                    {"id", firedInstance->id},
                    {"name", firedInstance->config.name},
                    {"type", static_cast<int>(firedInstance->config.condition.type)},
                    {"triggered", firedInstance->triggered},
                    {"lastTriggerTime", firedInstance->lastTriggerTime},
                }, "trigger");
                if (m_onFired) {
                    m_onFired(*firedInstance);
                }
            }

            executeActions(actions);

            if (firedInstance) {
                // After actions finish, emit trigger.action (one per hit,
                // carrying the action count) — lets scripts/GUI observe that a
                // trigger has executed its actions, distinct from
                // trigger.fired: fired = condition hit, action = actions done.
                EventHub::instance().emit("trigger.action", {
                    {"id", firedInstance->id},
                    {"name", firedInstance->config.name},
                    {"actionCount", actions.size()},
                }, "trigger");
            }
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

bool TriggerManager::checkTrigger(TriggerInstance& trigger) {
    const auto& cond = trigger.config.condition;

    if (!cond.enabled) return false;

    switch (cond.type) {
        case TriggerType::ColorFound: {
            Point result;
            unsigned long colorVal = 0;
            try {
                colorVal = std::stoul(cond.value, nullptr, 0);
            } catch (...) {
                return false;
            }
            return Screen::findColor(
                Color::fromRGB(colorVal),
                cond.region,
                cond.tolerance,
                result
            );
        }

        case TriggerType::ImageFound: {
            Point result;
            return Screen::findImage(cond.value, cond.region, cond.tolerance / 100.0, result);
        }

        case TriggerType::ColorLost: {
            Point result;
            unsigned long colorVal = 0;
            try {
                colorVal = std::stoul(cond.value, nullptr, 0);
            } catch (...) {
                return false;
            }
            return !Screen::findColor(
                Color::fromRGB(colorVal),
                cond.region,
                cond.tolerance,
                result
            );
        }

        case TriggerType::ImageLost: {
            Point result;
            return !Screen::findImage(cond.value, cond.region, cond.tolerance / 100.0, result);
        }

        case TriggerType::HotkeyPressed: {
            int vk = 0;
            try {
                vk = std::stoi(cond.value);
            } catch (...) {
                return false;
            }
            return m_input && m_input->isKeyPressed(static_cast<platform::KeyCode>(vk));
        }

        case TriggerType::WindowOpened: {
            return Window::find(cond.value) != platform::NullWindowHandle;
        }

        case TriggerType::WindowClosed: {
            return Window::find(cond.value) == platform::NullWindowHandle;
        }

        case TriggerType::ProcessStarted: {
            return Process::find(cond.value) != 0;
        }

        case TriggerType::ProcessStopped: {
            return Process::find(cond.value) == 0;
        }

        case TriggerType::TimeElapsed: {
            uint64_t elapsed = getTickCount() - trigger.startTime;
            return elapsed >= static_cast<uint64_t>(cond.interval);
        }

        case TriggerType::PixelChanged: {
            static std::unordered_map<size_t, Color> lastPixelMap;

            Color currentPixel = Screen::getPixel(cond.region.x, cond.region.y);
            auto it = lastPixelMap.find(trigger.id);

            if (it == lastPixelMap.end()) {
                lastPixelMap[trigger.id] = currentPixel;
                return false;
            }

            if (it->second.distance(currentPixel) > cond.tolerance * cond.tolerance) {
                it->second = currentPixel;
                return true;
            }
            return false;
        }

        default:
            return false;
    }
}

void TriggerManager::executeActions(const std::vector<TriggerActionData>& actions) {
    for (const auto& action : actions) {
        switch (action.type) {
            case BasicTriggerAction::Click:
                if (m_input) {
                    m_input->mouseMove(action.x, action.y);
                    m_input->mouseClick(platform::MouseButton::Left);
                }
                if (m_logger) m_logger->debug("Trigger action: click at ({}, {})", action.x, action.y);
                break;

            case BasicTriggerAction::KeyPress:
                try {
                    if (m_input) {
                        m_input->keyPress(static_cast<platform::KeyCode>(std::stoi(action.value)));
                    }
                    if (m_logger) m_logger->debug("Trigger action: key press '{}'", action.value);
                } catch (const std::exception& e) {
                    if (m_logger) m_logger->error("Trigger action: invalid key value '{}': {}", action.value, e.what());
                }
                break;

            case BasicTriggerAction::Type:
                if (m_input) {
                    m_input->textInput(action.value);
                }
                if (action.delay > 0) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(action.delay));
                }
                if (m_logger) m_logger->debug("Trigger action: type text");
                break;

            case BasicTriggerAction::RunScript: {
                if (!action.value.empty()) {
                    auto& factory = script::ScriptEngineFactory::instance();
                    std::string lang = factory.detectLanguage("script.lua");
                    auto engine = factory.createEngine(lang);
                    if (engine && engine->initialize()) {
                        script::modules::registerAllModules(*engine);
                        if (engine->executeString(action.value)) {
                            if (m_logger) m_logger->info("Trigger action: executed script successfully");
                        } else {
                            if (m_logger) m_logger->error("Trigger action: script error: {}", engine->getLastError());
                        }
                        engine->shutdown();
                    } else {
                        if (m_logger) m_logger->warn("Trigger action: cannot create script engine");
                    }
                } else {
                    if (m_logger) m_logger->warn("Trigger action: empty script");
                }
                break;
            }

            case BasicTriggerAction::StopScript:
                if (m_logger) m_logger->info("Trigger action: stop script requested");
                break;

            case BasicTriggerAction::PauseScript:
                if (m_logger) m_logger->info("Trigger action: pause script requested");
                break;

            case BasicTriggerAction::ShowMessage:
                showMessage(action.value);
                if (m_logger) m_logger->info("Trigger action: showed message '{}'", action.value);
                break;

            case BasicTriggerAction::PlayAudio:
                playAudio(action.value);
                if (m_logger) m_logger->info("Trigger action: played sound '{}'", action.value);
                break;

            case BasicTriggerAction::Log:
                if (m_logger) {
                    m_logger->info("Trigger log: {}", action.value);
                }
                break;

            case BasicTriggerAction::Delay:
                std::this_thread::sleep_for(std::chrono::milliseconds(action.delay > 0 ? action.delay : 100));
                break;
        }

        if (action.type != BasicTriggerAction::Delay && action.delay > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(action.delay));
        }
    }
}

void TriggerManager::showMessage(const std::string& message) {
    // Sanitize: only allow printable ASCII, reject shell metacharacters
    auto sanitize = [](const std::string& s) -> std::string {
        std::string out;
        for (char c : s) {
            if (c >= ' ' && c <= '~' && c != '\'' && c != '"' &&
                c != '\\' && c != '$' && c != '`' && c != '!' && c != '(' && c != ')') {
                out += c;
            }
        }
        return out;
    };
    std::string safe = sanitize(message);

#if defined(__linux__)
    // Use execvp via fork to avoid shell injection
    pid_t pid = fork();
    if (pid == 0) {
        execlp("zenity", "zenity", "--info", "--text", safe.c_str(), nullptr);
        _exit(127);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
    }
#elif defined(__APPLE__)
    pid_t pid = fork();
    if (pid == 0) {
        execlp("osascript", "osascript", "-e",
               ("display dialog \"" + safe + "\" buttons \"OK\"").c_str(), nullptr);
        _exit(127);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
    }
#endif
}

void TriggerManager::playAudio(const std::string& filepath) {
    // Validate filepath exists and is a regular file
    struct stat st;
    if (stat(filepath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
        spdlog::warn("playAudio: invalid file path: {}", filepath);
        return;
    }

#if defined(__linux__)
    pid_t pid = fork();
    if (pid == 0) {
        execlp("aplay", "aplay", filepath.c_str(), nullptr);
        _exit(127);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
    }
#elif defined(__APPLE__)
    pid_t pid = fork();
    if (pid == 0) {
        execlp("afplay", "afplay", filepath.c_str(), nullptr);
        _exit(127);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
    }
#endif
}

} // namespace wingman

#endif // __linux__ || __APPLE__
