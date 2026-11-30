-- Wingman process management example
-- Demonstrates process lookup, start, wait, and terminate operations

local wingman = require("wingman")

print("=== Process Management Example ===")

-- Find a process (returns array: result[1]=PID or nil, result[2]=whether found)
local function findProcess(name)
    print(string.format("Finding process: %s", name))
    local result = wingman.process.find(name)
    if result[2] then
        local pid = result[1]
        print(string.format("Process found! PID: %d", pid))
        return pid
    else
        print("Process not found")
        return 0
    end
end

-- Start a process
local function startProcess(path, args)
    args = args or ""
    print(string.format("Starting process: %s %s", path, args))
    local pid = wingman.process.start(path, args)
    if pid ~= 0 then
        print(string.format("Process started! PID: %d", pid))
        return pid
    else
        print("Failed to start the process")
        return 0
    end
end

-- Wait for a process to appear (waitFor returns whether it appeared within the timeout; call find afterwards to get the PID)
local function waitForProcess(name, timeout)
    timeout = timeout or 10000
    print(string.format("Waiting for the process to start: %s (timeout: %dms)", name, timeout))
    if wingman.process.waitFor(name, timeout) then
        local result = wingman.process.find(name)
        local pid = result[2] and result[1] or 0
        print(string.format("Process started! PID: %d", pid))
        return pid
    else
        print("Wait timed out")
        return 0
    end
end

-- Wait for a process to exit
local function waitForExit(pid, timeout)
    timeout = timeout or 30000
    print(string.format("Waiting for the process to exit: PID=%d (timeout: %dms)", pid, timeout))
    local result = wingman.process.wait(pid, timeout)
    if result then
        print("Process exited")
        return true
    else
        print("Wait timed out or the process does not exist")
        return false
    end
end

-- Terminate a process
local function terminateProcess(pid)
    print(string.format("Terminating process: PID=%d", pid))
    if wingman.process.terminate(pid) then
        print("Process terminated")
        return true
    else
        print("Failed to terminate the process")
        return false
    end
end

-- Check whether a process exists
local function processExists(pid)
    local exists = wingman.process.exists(pid)
    print(string.format("Process PID=%d %s", pid, exists and "exists" or "does not exist"))
    return exists
    end

-- Example: notepad operations
local function notepadExample()
    print("\n--- Notepad process example ---")

    -- Find notepad
    local pid = findProcess("notepad.exe")

    -- If not found, start it
    if pid == 0 then
        print("Notepad is not running, starting it...")
        pid = startProcess("notepad.exe")
        if pid == 0 then
            print("Failed to start notepad")
            return
        end
        wingman.util.sleep(1000)
    end

    -- Confirm the process exists
    if processExists(pid) then
        print(string.format("Notepad is running (PID: %d)", pid))

        -- Close it after 3 seconds
        print("Closing notepad in 3 seconds...")
        wingman.util.sleep(3000)

        terminateProcess(pid)
    end
end

-- Example: game process monitoring
local function gameMonitorExample()
    print("\n--- Game process monitoring example ---")

    local gameProcess = "explorer.exe"  -- explorer is used in place of a game in this example

    print(string.format("Monitoring process: %s", gameProcess))
    print("Press Ctrl+C to stop monitoring")

    while true do
        local result = wingman.process.find(gameProcess)
        -- os disabled in sandbox: use util.getTime for timestamps (epoch milliseconds)
        if result[2] then
            print(string.format("[%d] %s (PID: %d)",
                wingman.util.getTime(), gameProcess, result[1]))
        else
            print(string.format("[%d] %s not running",
                wingman.util.getTime(), gameProcess))
        end

        wingman.util.sleep(5000)  -- check every 5 seconds
    end
end

-- Run examples
findProcess("chrome.exe")
notepadExample()

-- Uncomment to run the game monitoring example
-- gameMonitorExample()

print("=== Done ===")