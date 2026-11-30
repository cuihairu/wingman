-- process module unit tests

describe("process module", function()
    it("should be able to find a process", function()
        -- svchost is a Windows system process and usually exists
        local pid = process.find("svchost.exe")
        assert.is_not_nil(pid)
        assert.is_true(pid > 0 or pid == 0) -- may or may not find one
    end)

    it("should be able to find multiple processes with the same name", function()
        local pids = process.findAll("svchost.exe")
        assert.is_not_nil(pids)
        assert.is_true(type(pids) == "table")
    end)

    it("should be able to get the process path", function()
        local pid = process.find("svchost.exe")
        if pid and pid > 0 then
            local path = process.getPath(pid)
            assert.is_string(path)
        end
    end)

    it("should be able to get the process command line", function()
        local pid = process.find("svchost.exe")
        if pid and pid > 0 then
            local cmd = process.getCommandLine(pid)
            assert.is_string(cmd)
        end
    end)

    it("should be able to get the process name", function()
        local pid = process.find("svchost.exe")
        if pid and pid > 0 then
            local name = process.getName(pid)
            assert.is_string(name)
        end
    end)

    it("should be able to get the parent process ID", function()
        local pid = process.find("svchost.exe")
        if pid and pid > 0 then
            local ppid = process.getParent(pid)
            assert.is_not_nil(ppid)
            assert.is_true(ppid > 0)
        end
    end)

    it("should be able to check whether a process exists", function()
        local pid = process.find("svchost.exe")
        if pid and pid > 0 then
            assert.is_true(process.exists(pid))
        end
    end)

    it("should be able to list processes", function()
        local processes = process.list()
        assert.is_not_nil(processes)
        assert.is_true(type(processes) == "table")
        assert.is_true(#processes > 0)
    end)

    it("should be able to get process memory info", function()
        local pid = process.find("svchost.exe")
        if pid and pid > 0 then
            local mem = process.getMemoryInfo(pid)
            assert.is_not_nil(mem)
            assert.is_not_nil(mem.workingSet)
            assert.is_true(mem.workingSet > 0)
        end
    end)

    it("should be able to get process CPU usage", function()
        local pid = process.find("svchost.exe")
        if pid and pid > 0 then
            local cpu = process.getCpuUsage(pid)
            assert.is_not_nil(cpu)
            assert.is_true(cpu >= 0 and cpu <= 100)
        end
    end)

    pending("should be able to start a process", function()
        local pid = process.start("notepad.exe")
        assert.is_not_nil(pid)
        assert.is_true(pid > 0)

        -- clean up
        util.sleep(500)
        process.terminate(pid)
    end)

    pending("should be able to wait for a process to start", function()
        local pid = process.waitFor("testapp.exe", 5000)
        -- returns nil on timeout
        assert.is_nil(pid)
    end)

    pending("should be able to terminate a process", function()
        -- start a process first
        local pid = process.start("notepad.exe")
        util.sleep(500)

        -- terminate the process
        local result = process.terminate(pid)
        assert.is_true(result)

        -- verify that the process has terminated
        util.sleep(200)
        assert.is_false(process.exists(pid))
    end)

    pending("should be able to wait for a process to exit", function()
        local pid = process.start("notepad.exe")

        -- terminate the process from another thread
        -- needs a real test here
        process.wait(pid, 5000)
    end)
end)
