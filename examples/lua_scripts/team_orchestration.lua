-- Wingman Team Orchestration example
-- Demonstrates team coordination with the wingman.team module

local wingman = require("wingman")

print("=== Wingman Team Coordination Example ===")

-- Configuration
local TEAM_ID = "team_demo_001"
local MY_NAME = "Player" .. math.random(1000, 9999)

-- 1. Join the team (joinTeam generates/uses a member ID and returns whether it succeeded)
print(string.format("As member %s, joining team %s...", MY_NAME, TEAM_ID))
if wingman.team.joinTeam(TEAM_ID, MY_NAME) then
    print("Joined successfully")
else
    print("Failed to join")
    return
end

-- 2. Get my member ID
local myId = wingman.team.getMemberId()
print(string.format("My client ID: %s", myId))

-- 3. Get team info (getTeamStatus returns a JSON string)
local status = wingman.json.decode(wingman.team.getTeamStatus())
print(string.format("Team ID: %s", status.teamId))
print(string.format("Leader ID: %s", status.leaderId))
print(string.format("Team state: %s", status.state))
print(string.format("Member count: %d", #status.members))

-- 4. Get the member list
print("Members:")
for i, memberId in ipairs(status.members) do
    local mark = (memberId == status.leaderId) and " [leader]" or ""
    print(string.format("  [%d] %s%s", i, memberId, mark))
end

-- 5. Broadcast a message to the team
print("\nBroadcasting a message to the team...")
local sent = wingman.team.broadcast({
    action = "ready",
    position = {x = 100, y = 200},
    status = "ready"
})
print("Broadcast ready message: " .. tostring(sent))

sent = wingman.team.broadcast({
    action = "scan_complete",
    enemies_found = 3,
    position = {x = 150, y = 250}
})
print("Broadcast scan_complete message: " .. tostring(sent))

-- 6. Report status
print("\nReporting status...")
local reported = wingman.team.reportStatus({
    hp = 100,
    status = "ready"
})
print("Status report: " .. tostring(reported))
print("Note: inbound team messages (broadcast/vote) are received through wingman.team.on event subscriptions; the team module has no synchronous polling API")

-- 7. Coordination example: start a mission once the team is confirmed ready
print("\nCoordination example: confirming the team is ready...")
local allReady = false
local checkCount = 0

while not allReady and checkCount < 10 do
    local cur = wingman.json.decode(wingman.team.getTeamStatus())
    -- The local team state updates as server messages such as team.joined arrive;
    -- here "joined and at least one member" is used as the ready condition
    if cur.teamId ~= "" and #cur.members > 0 then
        allReady = true
        print("Team is ready!")
    else
        checkCount = checkCount + 1
        wingman.util.sleep(1000)
    end
end

if allReady then
    -- os disabled in sandbox: use wingman.util.getTime() for timestamps (epoch milliseconds)
    wingman.team.broadcast({action = "start_mission", timestamp = wingman.util.getTime()})
    print("Mission started!")
end

-- 8. Clean up
print("\nLeaving the team...")
wingman.team.leaveTeam()

print("=== Example finished ===")