-- Wingman team coordination example
-- Demonstrates multi-Client coordination using the HTTP/JSON/KV modules

local wingman = require("wingman")

print("=== Team Coordination Example ===")

-- Configuration
local serverUrl = "http://localhost:8080"
local clientId = wingman.kv.get("client_id")
local username = "Player" .. math.random(1000, 9999)

-- Register the Client
if clientId == "" then
    print("Registering a new Client...")
    local resp = wingman.http.post(serverUrl .. "/api/client/register", "")
    if resp.success then
        local result = wingman.json.decode(resp.body)
        clientId = result.clientId
        wingman.kv.set("client_id", clientId)
        print(string.format("Registered: %s", clientId))
    else
        print("Registration failed")
        return
    end
else
    print(string.format("Using registered Client: %s", clientId))
end

-- Simulate logging into the game
print(string.format("Logging into the game as user %s...", username))

-- Report status
local function reportStatus(status, gameId)
    local resp = wingman.http.post(serverUrl .. "/api/client/heartbeat", wingman.json.encode({
        clientId = clientId,
        status = status,
        gameId = gameId or "",
        username = username
    }))
    return resp.success
end

-- Report after login
reportStatus("logged_in", "game_account_1")
print("Login status reported")

-- Request a team allocation
print("Requesting team allocation...")
local resp = wingman.http.post(serverUrl .. "/api/team/allocate", wingman.json.encode({
    clientId = clientId,
    username = username,
    preferredSize = 3
}))

if resp.success then
    local result = wingman.json.decode(resp.body)
    print(string.format("Team allocation succeeded!"))
    print(string.format("  Team ID: %s", result.teamId))
    print(string.format("  Is leader: %s", result.isLeader and "yes" or "no"))

    -- Save the team information
    wingman.kv.set("team_id", result.teamId)

    if #result.teammates > 0 then
        print("  Teammates:")
        for i, mate in ipairs(result.teammates) do
            print(string.format("    [%d] %s", i, mate))
        end
    end

    -- In-game team logic
    if result.isLeader then
        print("\nI am the leader, inviting teammates...")
        for _, mate in ipairs(result.teammates) do
            if mate ~= username then
                print(string.format("  Inviting %s", mate))
                -- Call the in-game invite function
                -- inviteToTeam(mate)
            end
        end
    end
else
    print("Team allocation failed: " .. resp.body)
end

-- Vote coordination
local function checkVotes()
    local resp = wingman.http.get(serverUrl .. "/api/vote/pending?clientId=" .. clientId)
    if resp.success then
        local actions = wingman.json.decode(resp.body)
        if #actions > 0 then
            print(string.format("Received %d pending votes", #actions))
            for _, action in ipairs(actions) do
                if action.agree then
                    print("  Server suggests agreeing")
                    -- Click the "Agree" button
                else
                    print("  Server suggests declining")
                    -- Click the "Decline" button
                end
            end
        end
    end
end

-- Report vote events
local function reportVote(voteType, target, initiator)
    local resp = wingman.http.post(serverUrl .. "/api/vote/report", wingman.json.encode({
        teamId = wingman.kv.get("team_id"),
        type = voteType,
        target = target,
        initiator = initiator
    }))
    if resp.success then
        local result = wingman.json.decode(resp.body)
        print(string.format("Vote reported: %s, suggestion: %s",
                           result.voteId,
                           result.recommendAction))
    end
end

print("\nRunning... (simulated vote checks)")
for i = 1, 3 do
    checkVotes()
    wingman.util.sleep(1000)
end

print("=== Done ===")