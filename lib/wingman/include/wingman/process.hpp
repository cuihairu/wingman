#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace wingman {

// Cross-platform process id: DWORD on Windows, pid_t on POSIX; both are the same
// width, so it is unified as unsigned 32-bit. Platform differences (signedness /
// error codes) are converted at the implementation layer; see
// src/platform/win/win32_process.cpp and src/platform/*/posix_process.cpp.
// Convention: 0 = absent / no result.
using ProcessId = uint32_t;

struct ProcessInfo {
    ProcessId pid;
    std::string name;
    std::string path;

    ProcessInfo() : pid(0) {}
};

class Process {
public:
    static ProcessId find(const std::string& name);
    static std::vector<ProcessId> findAll(const std::string& name);
    static std::vector<ProcessInfo> enumerate();

    static ProcessId start(const std::string& path,
                          const std::string& args = "",
                          const std::string& workingDir = "");
    static bool wait(ProcessId pid, int timeoutMs = 0);
    static bool terminate(ProcessId pid, bool force = false);
    static bool exists(ProcessId pid);

    static std::string getName(ProcessId pid);
    static std::string getPath(ProcessId pid);
    static ProcessId getCurrentId();

    static bool waitFor(const std::string& name, int timeoutMs = 5000);
    static bool waitExit(const std::string& name, int timeoutMs = 5000);
};

} // namespace wingman
