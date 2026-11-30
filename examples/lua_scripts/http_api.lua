-- Wingman HTTP API example
-- Demonstrates HTTP requests and JSON handling

local wingman = require("wingman")

print("=== HTTP API Example ===")

-- GET request example (the second argument of the http module is an options table; custom headers go in options.headers)
local function getRequest(url, headers)
    headers = headers or {}
    print(string.format("GET: %s", url))

    local resp = wingman.http.get(url, {headers = headers})
    print(string.format("Status code: %d", resp.status))
    print(string.format("Success: %s", resp.success and "yes" or "no"))

    if resp.success then
        print(string.format("Response length: %d bytes", #resp.body))
        return resp.body
    else
        print(string.format("Error: %s", resp.body))
        return nil
    end
end

-- POST request example
local function postRequest(url, data, headers)
    headers = headers or {}
    print(string.format("POST: %s", url))

    local body = wingman.json.encode(data)
    print(string.format("Request body: %s", body))

    local resp = wingman.http.post(url, body, {headers = headers})
    print(string.format("Status code: %d", resp.status))
    print(string.format("Success: %s", resp.success and "yes" or "no"))

    if resp.success then
        local result = wingman.json.decode(resp.body)
        return result
    else
        print(string.format("Error: %s", resp.body))
        return nil
    end
end

-- Example: call httpbin.org
local function httpbinExample()
    print("\n--- httpbin.org example ---")

    -- GET request
    local body = getRequest("https://httpbin.org/get")
    if body then
        local data = wingman.json.decode(body)
        print("Response data:")
        print(wingman.json.encode(data, 2))
    end

    wingman.util.sleep(1000)

    -- POST request
    print("\nPOST request:")
    -- os disabled in sandbox: use util.getTime for timestamps (epoch milliseconds)
    local result = postRequest("https://httpbin.org/post", {
        message = "Hello from Wingman",
        timestamp = wingman.util.getTime()
    })
    if result then
        print("Response data:")
        print(wingman.json.encode(result.json, 2))
    end
end

-- Example: call the local Wingman Server
local function wingmanServerExample()
    print("\n--- Wingman Server API example ---")

    local baseUrl = "http://localhost:8080/api"

    -- Get server status
    print("Getting server status...")
    local resp = wingman.http.get(baseUrl .. "/status")
    if resp.success then
        local data = wingman.json.decode(resp.body)
        print(string.format("Server status: %s", data.status or "unknown"))
    else
        print("Server not responding, please start the wingman server first")
    end

    -- Execute a Lua script
    print("\nExecuting remote script...")
    local script = [[
        local wingman = require("wingman")
        return {
            screen = {
                width = wingman.screen.getScreenWidth(),
                height = wingman.screen.getScreenHeight()
            }
        }
    ]]

    resp = wingman.http.post(baseUrl .. "/execute", wingman.json.encode({
        script = script
    }))

    if resp.success then
        local data = wingman.json.decode(resp.body)
        print("Execution result:")
        print(wingman.json.encode(data, 2))
    end
end

-- Example: request with custom headers
local function customHeadersExample()
    print("\n--- Custom Headers example ---")

    local headers = {
        ["User-Agent"] = "Wingman/1.0",
        ["Accept"] = "application/json",
        ["X-Custom-Header"] = "test-value"
    }

    local resp = wingman.http.get("https://httpbin.org/headers", {headers = headers})
    if resp then
        local data = wingman.json.decode(resp.body)
        print("Request Headers:")
        print(wingman.json.encode(data.headers, 2))
    end
end

-- Example: error handling
local function errorHandlingExample()
    print("\n--- Error handling example ---")

    -- Invalid URL
    print("Testing invalid URL:")
    local resp = wingman.http.get("http://this-domain-does-not-exist-12345.com")
    print(string.format("Success: %s", resp.success and "yes" or "no"))
    if not resp.success then
        print("Error handling succeeded!")
    end

    -- Timeout handling (timeout goes through the options table)
    print("\nTesting timeout:")
    resp = wingman.http.get("https://httpbin.org/delay/10", {timeout = 2000})
    print(string.format("Success: %s", resp.success and "yes" or "no"))
end

-- Run examples
-- Uncomment to run a specific example
-- httpbinExample()
-- wingmanServerExample()
-- customHeadersExample()
errorHandlingExample()

print("=== Done ===")