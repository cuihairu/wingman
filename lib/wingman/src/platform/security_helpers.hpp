// Thin platform layer for the security subsystem: low-level detection
// primitives for anti-debug/anti-VM/signature verification/memory protection.
// Platform branches are converged via CMake directory-based source selection
// (platform/win/ vs platform/posix/); this header and its call sites stay
// free of platform macros (thin-layer discipline, see
// docs/platform-abstraction-design.md §8).
#pragma once

#include "wingman/security.hpp"

#include <cstddef>
#include <string>

namespace wingman::platform {

// Brief pause mimicking human operation rhythm (Windows Sleep / POSIX std::this_thread)
void sleepMilliseconds(int milliseconds);

// Process protection (Windows elevation via SE_DEBUG_NAME; no POSIX counterpart, always false)
bool enableProcessProtection();

// Anti-debug: PEB BeingDebugged / IsDebuggerPresent + debugger windows / Dr0-Dr7 debug registers
bool checkDebuggerPEB();
bool checkDebuggerFlags();
bool checkHardwareBreakpoints();

// Anti-VM: registry fingerprints / VM process names / VM device drivers / CPUID vendor string
bool checkVMRegistry();
bool checkVMProcesses();
bool checkVMDrivers();
bool checkVMCPUID();

// Code signature verification (Windows WinTrust/CryptoAPI; no POSIX counterpart, always false / defaults to unsigned)
bool verifySignature();
CodeSignature getSignatureInfo();

// Memory protection (Windows VirtualProtect/VirtualLock / POSIX mprotect/mlock)
bool protectMemory(void* addr, size_t size, bool protect);

// Secure zeroing (Windows SecureZeroMemory / POSIX volatile byte-wise writes, defeating optimizer elision)
void secureZero(void* ptr, size_t size);
bool lockMemory(void* ptr, size_t size);
void unlockMemory(void* ptr, size_t size);

// Redacted log output (Windows OutputDebugStringA / POSIX spdlog debug)
void logSecureMessage(const std::string& message);

} // namespace wingman::platform
