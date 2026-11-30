-- Wingman system information example
-- Demonstrates how to get system and hardware information

local wingman = require("wingman")

print("=== Wingman System Info ===\n")

-- CPU information
print("--- CPU info ---")
local cpu = wingman.system.getCpuInfo()
print(string.format("  Vendor: %s", cpu.vendor))
print(string.format("  Model: %s", cpu.brand))
print(string.format("  Cores: %d", cpu.cores))
print(string.format("  Threads: %d", cpu.threads))
print(string.format("  Max frequency: %d MHz", cpu.maxClock))
print(string.format("  Current frequency: %d MHz", cpu.currentClock))
print(string.format("  Usage: %.1f%%", cpu.usage))

-- Memory information
print("\n--- Memory info ---")
local mem = wingman.system.getMemoryInfo()
print(string.format("  Total: %.2f GB", mem.total / 1024 / 1024 / 1024))
print(string.format("  Available: %.2f GB", mem.available / 1024 / 1024 / 1024))
print(string.format("  Used: %.2f GB", mem.used / 1024 / 1024 / 1024))
print(string.format("  Usage: %.1f%%", mem.usage))

-- Disk information
print("\n--- Disk info ---")
local disks = wingman.system.getDiskInfo()
for i, disk in ipairs(disks) do
    print(string.format("  [%s]", disk.drive))
    print(string.format("    Total: %.2f GB", disk.total / 1024 / 1024 / 1024))
    print(string.format("    Available: %.2f GB", disk.free / 1024 / 1024 / 1024))
    print(string.format("    File system: %s", disk.fileSystem))
end

-- GPU information
print("\n--- GPU info ---")
local gpus = wingman.system.getGpuInfo()
for i, gpu in ipairs(gpus) do
    print(string.format("  [%d] %s", i, gpu.name))
end

-- Operating system information
print("\n--- OS info ---")
local os = wingman.system.getOsInfo()
print(string.format("  Platform: %s", os.platform))
print(string.format("  Version: %s", os.version))
print(string.format("  Build: %s", os.build))
print(string.format("  Architecture: %s", os.architecture))
print(string.format("  Computer name: %s", os.computerName))
print(string.format("  User name: %s", os.userName))

-- Network adapters
print("\n--- Network adapters ---")
local adapters = wingman.system.getNetworkAdapters()
for i, adapter in ipairs(adapters) do
    print(string.format("  [%d] %s", i, adapter.description))
    print(string.format("    MAC: %s", adapter.macAddress))
    print(string.format("    IP: %s", adapter.ipAddress))
    print(string.format("    Status: %s", adapter.isUp and "UP" or "DOWN"))
end

-- Display information
print("\n--- Display info ---")
local displays = wingman.system.getDisplayInfo()
for i, display in ipairs(displays) do
    print(string.format("  [%d] %s", i, display.name))
    print(string.format("    Resolution: %dx%d", display.width, display.height))
    print(string.format("    Refresh rate: %d Hz", display.refreshRate))
    print(string.format("    Primary display: %s", display.isPrimary and "yes" or "no"))
end

-- Other information
print("\n--- Other info ---")
print(string.format("  System uptime: %d seconds", wingman.system.getUptime()))
print(string.format("  Current time: %s", wingman.system.getDateTime()))
print(string.format("  Process count: %d", wingman.system.getProcessCount()))
print(string.format("  Thread count: %d", wingman.system.getThreadCount()))

print("\n=== Done ===")