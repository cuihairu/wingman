-- Wingman KV store example
-- Demonstrates the various key-value store operations

local wingman = require("wingman")

print("=== KV Store Example ===")

-- ========== String operations ==========

local function stringExample()
    print("\n--- String operations ---")

    -- Set values
    wingman.kv.set("user:name", "Wingman User")
    wingman.kv.set("user:level", "42")

    -- Get values
    local name = wingman.kv.get("user:name")
    local level = wingman.kv.get("user:level")
    print(string.format("User: %s, Level: %s", name, level))

    -- Check whether a key exists
    local exists = wingman.kv.exists("user:name")
    print(string.format("'user:name' exists: %s", exists and "yes" or "no"))

    -- Append a value (current kv has no append; implement it with read-modify-write)
    -- os disabled in sandbox: use util.getTime for timestamps (epoch milliseconds)
    wingman.kv.set("user:log", "Login time (ms): " .. wingman.util.getTime() .. "\n")
    wingman.kv.set("user:log", wingman.kv.get("user:log") .. "Action executed: test\n")
    local log = wingman.kv.get("user:log")
    print("Log content:")
    print(log)

    -- Get the string length
    local len = #name
    print(string.format("'user:name' length: %d", len))

    -- Clean up (delete accepts an array of keys for batch removal)
    wingman.kv.delete({ "user:name", "user:level", "user:log" })
end

-- ========== Number operations ==========

local function numberExample()
    print("\n--- Number operations ---")

    -- Set initial values
    wingman.kv.set("counter:hits", "0")
    wingman.kv.set("counter:misses", "0")

    -- Increment
    wingman.kv.incr("counter:hits")
    wingman.kv.incr("counter:hits")
    wingman.kv.incr("counter:hits")
    print("Click count: " .. wingman.kv.get("counter:hits"))

    -- Decrement (incr with a negative step is equivalent to decr)
    wingman.kv.incr("counter:misses", -1)
    print("Miss count: " .. wingman.kv.get("counter:misses"))

    -- Increase/decrease by a given amount
    wingman.kv.incr("counter:hits", 10)
    print("Clicks after increase: " .. wingman.kv.get("counter:hits"))

    wingman.kv.incr("counter:misses", -5)
    print("Misses after decrease: " .. wingman.kv.get("counter:misses"))

    -- Clean up
    wingman.kv.delete({ "counter:hits", "counter:misses" })
end

-- ========== Hash operations ==========

local function hashExample()
    print("\n--- Hash operations ---")

    local hashKey = "session:" .. wingman.util.getTime()

    -- Set fields
    wingman.kv.hset(hashKey, "user_id", "12345")
    wingman.kv.hset(hashKey, "username", "wingman")
    wingman.kv.hset(hashKey, "login_time", wingman.util.getTime())
    wingman.kv.hset(hashKey, "ip", "192.168.1.100")

    -- Get a single field
    local user = wingman.kv.hget(hashKey, "username")
    print(string.format("Username: %s", user))

    -- Get all fields
    local fields = wingman.kv.hgetall(hashKey)
    print("All fields:")
    for k, v in pairs(fields) do
        print(string.format("  %s: %s", k, v))
    end

    -- Check whether fields exist
    local hasUser = wingman.kv.hexists(hashKey, "username")
    local hasEmail = wingman.kv.hexists(hashKey, "email")
    print(string.format("Has username: %s, has email: %s", hasUser, hasEmail))

    -- Get all field names
    local keys = wingman.kv.hkeys(hashKey)
    print("Field names: " .. table.concat(keys, ", "))

    -- Get the field count
    local count = #keys
    print(string.format("Field count: %d", count))

    -- Clean up
    wingman.kv.delete(hashKey)
end

-- ========== List operations ==========

local function listExample()
    print("\n--- List operations ---")

    local listKey = "queue:tasks"

    -- Clear any existing list
    wingman.kv.delete(listKey)

    -- Push from the left
    wingman.kv.lpush(listKey, "task1")
    wingman.kv.lpush(listKey, "task2")
    wingman.kv.lpush(listKey, "task3")

    -- Push from the right
    wingman.kv.rpush(listKey, "task4")

    -- Get the list length
    local len = wingman.kv.llen(listKey)
    print(string.format("Queue length: %d", len))

    -- Get a range
    local items = wingman.kv.lrange(listKey, 0, -1)
    print("All tasks:")
    for i, item in ipairs(items) do
        print(string.format("  [%d] %s", i, item))
    end

    -- Pop from the left
    local task = wingman.kv.lpop(listKey)
    print(string.format("Processing task: %s", task))

    -- Pop from the right
    task = wingman.kv.rpop(listKey)
    print(string.format("Taken from the right: %s", task))

    -- Index access (current kv has no lindex; use lrange to fetch a single element)
    task = wingman.kv.lrange(listKey, 0, 0)[1]
    print(string.format("First task: %s", task))

    -- Clean up
    wingman.kv.delete(listKey)
end

-- ========== Set operations ==========
-- The current kv module does not provide sadd/smembers or other set primitives;
-- the following simulates set semantics with a Hash

local function setAdd(key, member)
    wingman.kv.hset(key, member, "1")
end

local function setMembers(key)
    return wingman.kv.hkeys(key)
end

local function setIntersect(a, b)
    local mark, out = {}, {}
    for _, v in ipairs(b) do mark[v] = true end
    for _, v in ipairs(a) do
        if mark[v] then out[#out + 1] = v end
    end
    return out
end

local function setUnion(a, b)
    local seen, out = {}, {}
    for _, v in ipairs(a) do
        if not seen[v] then seen[v] = true; out[#out + 1] = v end
    end
    for _, v in ipairs(b) do
        if not seen[v] then seen[v] = true; out[#out + 1] = v end
    end
    return out
end

local function setDiff(a, b)
    local mark, out = {}, {}
    for _, v in ipairs(b) do mark[v] = true end
    for _, v in ipairs(a) do
        if not mark[v] then out[#out + 1] = v end
    end
    return out
end

local function setExample()
    print("\n--- Set operations (Hash-based) ---")

    local setKey = "online:users"

    -- Add members (idempotent on duplicates)
    setAdd(setKey, "user1")
    setAdd(setKey, "user2")
    setAdd(setKey, "user3")
    setAdd(setKey, "user2")  -- user2 duplicated

    -- Get the member count
    local count = #setMembers(setKey)
    print(string.format("Online user count: %d", count))

    -- Get all members
    local members = setMembers(setKey)
    print("Online users: " .. table.concat(members, ", "))

    -- Check whether a member exists
    local isOnline = wingman.kv.hexists(setKey, "user1")
    print(string.format("user1 online: %s", isOnline and "yes" or "no"))

    -- Set operations
    local setKey2 = "vip:users"
    setAdd(setKey2, "user2")
    setAdd(setKey2, "user3")
    setAdd(setKey2, "user5")

    -- Intersection
    local common = setIntersect(setMembers(setKey), setMembers(setKey2))
    print("Online and VIP: " .. table.concat(common, ", "))

    -- Union
    local all = setUnion(setMembers(setKey), setMembers(setKey2))
    print("All users: " .. table.concat(all, ", "))

    -- Difference
    local diff = setDiff(setMembers(setKey), setMembers(setKey2))
    print("Online but not VIP: " .. table.concat(diff, ", "))

    -- Clean up
    wingman.kv.delete({ setKey, setKey2 })
end

-- ========== Expiration ==========

local function expiryExample()
    print("\n--- Expiration example ---")

    -- Set a key with an expiration time
    wingman.kv.set("temp:data", "This will expire soon")
    wingman.kv.expire("temp:data", 10)  -- expires after 10 seconds
    print("Set a key that expires in 10 seconds")

    -- Check the remaining time
    local ttl = wingman.kv.ttl("temp:data")
    print(string.format("Remaining time: %d seconds", ttl))

    wingman.util.sleep(2000)

    ttl = wingman.kv.ttl("temp:data")
    print(string.format("Remaining time after 2 seconds: %d seconds", ttl))

    -- Specify the expiration at set time (ttl passed via the options table)
    wingman.kv.set("temp:data2", "With TTL", { ttl = 5 })
    print("Set a key that expires in 5 seconds")

    -- Clean up
    wingman.kv.delete({ "temp:data", "temp:data2" })
end

-- ========== Practical example: game config cache ==========

local function gameConfigExample()
    print("\n--- Game config cache example ---")

    local configKey = "game:config:default"

    -- Check whether the config exists
    if wingman.kv.exists(configKey) then
        print("Loading config from cache")
        local configJson = wingman.kv.get(configKey)
        local config = wingman.json.decode(configJson)
        print("Config:")
        print(wingman.json.encode(config, 2))
    else
        print("Creating a new config")
        local config = {
            autoHP = true,
            hpThreshold = 30,
            autoMP = true,
            mpThreshold = 20,
            skills = {
                {key = "1", cooldown = 5000},
                {key = "2", cooldown = 8000},
                {key = "3", cooldown = 10000}
            }
        }

        wingman.kv.set(configKey, wingman.json.encode(config))
        wingman.kv.expire(configKey, 3600)  -- 1 hour
        print("Config cached")
    end

    -- Clean up
    wingman.kv.delete(configKey)
end

-- Run all examples
stringExample()
numberExample()
hashExample()
listExample()
setExample()
expiryExample()
gameConfigExample()

print("\n=== Done ===")