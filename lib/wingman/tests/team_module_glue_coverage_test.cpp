#include <gtest/gtest.h>
#include "test_helpers.hpp" // Static-init WINGMAN_CONFIG_DIR -> temp dir, avoids polluting real config
#include "wingman/script/module_registry.hpp"
#include "wingman/script/iscript_engine.hpp"
#include "wingman/event.hpp"

using namespace wingman;
using namespace wingman::script;
using namespace wingman::script::modules;

// team_module.cpp glue-layer supplemental tests (2026-09-22 coverage batch 2): the existing
// TeamModuleFunctionsTest in script_function_test.cpp is shallow. This file covers argument branches
// (missing args / type fallback / already-joined rejection) and full paths in the joined state.
// TeamManager is a process-wide singleton and the glue hardcodes handle 1, which existing tests
// already touched; each case sets up its own state via ensureJoined/ensureLeft instead of relying on order.
// The getVoteResult branch hitting votes_ was once unreachable because handleServerMessage had no glue entry;
// after the team.inbound bridge (2026-10-13) it is reached by the InboundBridgeDrives* cases.

namespace {

ModuleDescriptor getModule(const std::string& name) {
    for (auto& mod : getAllModules()) {
        if (mod.name == name) return mod;
    }
    return {};
}

const ModuleDescriptor::FunctionEntry* findFunction(const ModuleDescriptor& mod, const std::string& name) {
    for (const auto& f : mod.functions) {
        if (f.name == name) return &f;
    }
    return nullptr;
}

class TeamGlueCoverageTest : public ::testing::Test {
protected:
    void SetUp() override {
        mod_ = getModule("team");
        ASSERT_FALSE(mod_.name.empty());
    }

    bool isJoined() {
        const auto* fn = findFunction(mod_, "isJoined");
        return (*fn)({}).asBool();
    }

    // Regardless of prior state, end up joined (custom memberId for assertions)
    void ensureJoined() {
        const auto* joinFn = findFunction(mod_, "joinTeam");
        if (!isJoined()) {
            ASSERT_TRUE((*joinFn)({ScriptValue::fromString("cov-team"),
                                   ScriptValue::fromString("cov-member")}).asBool());
        }
    }

    void ensureLeft() {
        const auto* leaveFn = findFunction(mod_, "leaveTeam");
        if (isJoined()) {
            ASSERT_TRUE((*leaveFn)({}).asBool());
        }
    }

    ModuleDescriptor mod_;
};

// ========== joinTeam branches ==========

TEST_F(TeamGlueCoverageTest, JoinWithoutArgsRejected) {
    ensureLeft();
    const auto* joinFn = findFunction(mod_, "joinTeam");
    EXPECT_FALSE((*joinFn)({}).asBool());
}

TEST_F(TeamGlueCoverageTest, JoinWhileJoinedRejectedAndLeaveTwiceRejected) {
    ensureLeft();
    const auto* joinFn = findFunction(mod_, "joinTeam");
    const auto* leaveFn = findFunction(mod_, "leaveTeam");
    ASSERT_TRUE((*joinFn)({ScriptValue::fromString("cov-team"),
                           ScriptValue::fromString("cov-member")}).asBool());
    // Joining again while already joined is rejected
    EXPECT_FALSE((*joinFn)({ScriptValue::fromString("other-team"),
                            ScriptValue::fromString("other-member")}).asBool());
    // memberId takes effect
    const auto* memberIdFn = findFunction(mod_, "getMemberId");
    EXPECT_EQ((*memberIdFn)({}).asString(), "cov-member");
    ASSERT_TRUE((*leaveFn)({}).asBool());
    // leave is rejected when not joined
    EXPECT_FALSE((*leaveFn)({}).asBool());
}

// ========== createVote / castVote ==========

TEST_F(TeamGlueCoverageTest, VotePathsWithJoinStateAndArgs) {
    const auto* voteFn = findFunction(mod_, "createVote");
    const auto* castFn = findFunction(mod_, "castVote");

    // Not joined: vote creation / voting are both rejected
    ensureLeft();
    EXPECT_FALSE((*voteFn)({ScriptValue::fromString("topic-a")}).asBool());
    EXPECT_FALSE((*castFn)({ScriptValue::fromString("v1"), ScriptValue::fromString("yes")}).asBool());

    // Missing-args branches (checked before connection state)
    EXPECT_FALSE((*voteFn)({}).asBool());
    EXPECT_FALSE((*castFn)({ScriptValue::fromString("v1")}).asBool());

    // Joined: default and explicit timeouts both pass; vote sent successfully
    ensureJoined();
    EXPECT_TRUE((*voteFn)({ScriptValue::fromString("topic-b")}).asBool());
    EXPECT_TRUE((*voteFn)({ScriptValue::fromString("topic-c"), ScriptValue::fromInt(5000)}).asBool());
    EXPECT_TRUE((*castFn)({ScriptValue::fromString("vote-x"), ScriptValue::fromString("yes")}).asBool());
}

// ========== getVoteResult: missing-arg null + vote-not-found error JSON ==========
// (the votes_ hit branch is unreachable via glue, see file header comment)

TEST_F(TeamGlueCoverageTest, GetVoteResultMissingArgsAndUnknownVote) {
    const auto* fn = findFunction(mod_, "getVoteResult");
    EXPECT_TRUE((*fn)({}).isNull());

    // Under ctest with separate processes (gtest_discover_tests) TeamManager is a clean singleton,
    // so glue getClient(1) returns null early and never reaches the votes_ lookup -- set up state
    // locally per the file header rather than depending on another case creating a client.
    ensureJoined();
    std::string result = (*fn)({ScriptValue::fromString("no-such-vote")}).asString();
    EXPECT_NE(result.find("Vote not found"), std::string::npos);
    ensureLeft();
}

// ========== reportStatus: JSON parsing three branches + joined guard ==========

TEST_F(TeamGlueCoverageTest, ReportStatusBranches) {
    const auto* fn = findFunction(mod_, "reportStatus");

    // Missing args / not joined are rejected
    EXPECT_FALSE((*fn)({}).asBool());
    ensureLeft();
    EXPECT_FALSE((*fn)({ScriptValue::fromString("{\"cpu\":1}")}).asBool());

    ensureJoined();
    // Valid JSON string carried verbatim
    EXPECT_TRUE((*fn)({ScriptValue::fromString("{\"cpu\":1}")}).asBool());
    // Invalid JSON string falls back to {"value": ...} rather than failing
    EXPECT_TRUE((*fn)({ScriptValue::fromString("not-json")}).asBool());
    // Object branch simplified to {"reported": true}
    EXPECT_TRUE((*fn)({ScriptValue::fromObject({
        {"k", ScriptValue::fromString("v")}})}).asBool());
}

// ========== broadcast: JSON parsing three branches + joined guard ==========

TEST_F(TeamGlueCoverageTest, BroadcastBranches) {
    const auto* fn = findFunction(mod_, "broadcast");

    EXPECT_FALSE((*fn)({}).asBool());
    ensureLeft();
    EXPECT_FALSE((*fn)({ScriptValue::fromString("\"hi\"")}).asBool());

    ensureJoined();
    EXPECT_TRUE((*fn)({ScriptValue::fromString("\"hi\"")}).asBool());
    EXPECT_TRUE((*fn)({ScriptValue::fromString("plain text")}).asBool()); // Fallback {"text": ...}
    EXPECT_TRUE((*fn)({ScriptValue::fromObject({
        {"data", ScriptValue::fromInt(1)}})}).asBool());
}

// ========== getTeamStatus: complete fields after join ==========

TEST_F(TeamGlueCoverageTest, TeamStatusFieldsWhenJoined) {
    ensureJoined();
    const auto* fn = findFunction(mod_, "getTeamStatus");
    std::string status = (*fn)({}).asString();
    // joinTeam optimistic update: teamId and member list visible locally immediately
    EXPECT_NE(status.find("\"teamId\":\"cov-team\""), std::string::npos);
    EXPECT_NE(status.find("cov-member"), std::string::npos);
    EXPECT_NE(status.find("\"leaderId\""), std::string::npos);
    EXPECT_NE(status.find("\"state\""), std::string::npos);
}

// ========== on: event subscription branches ==========

TEST_F(TeamGlueCoverageTest, SubscribeBranches) {
    const auto* fn = findFunction(mod_, "on");

    // Missing args / non-callable callback
    EXPECT_FALSE((*fn)({}).asBool());
    EXPECT_FALSE((*fn)({ScriptValue::fromString("vote_started")}).asBool());
    EXPECT_FALSE((*fn)({ScriptValue::fromString("vote_started"),
                        ScriptValue::fromString("not-callable")}).asBool());

    // Valid subscription: callback exceptions swallowed (not propagated to event thread)
    auto boom = ScriptValue::fromCallable([](const std::vector<ScriptValue>&) -> ScriptValue {
        throw std::runtime_error("cov-team-cb");
    });
    EXPECT_TRUE((*fn)({ScriptValue::fromString("vote_started"), boom}).asBool());

    // Subscription effective: callback invoked on emit (exception path also reached)
    int called = 0;
    auto counter = ScriptValue::fromCallable([&called](const std::vector<ScriptValue>& args) -> ScriptValue {
        ++called;
        EXPECT_FALSE(args.empty());
        EXPECT_FALSE(args[0].asString().empty());
        return ScriptValue::fromBool(true);
    });
    ASSERT_TRUE((*fn)({ScriptValue::fromString("vote_started"), counter}).asBool());
    EventHub::instance().emit("team.vote_started", {{"voteId", "v-cov"}});
    EXPECT_EQ(called, 1);
}

// ========== team.inbound bridge downstream: server-driven state and events ==========
// (apps/agent converts inbound inbox.message on the agent channel to a team.inbound event;
//  team_module hooks handleServerMessage by name -- the test emits directly to simulate it)

TEST_F(TeamGlueCoverageTest, InboundBridgeDrivesJoinedStateAndMemberEvents) {
    // Create the default client via glue first (handle 1) so bridge dispatch has a target
    ensureJoined();

    // team.joined payload drives local state (distinct from joinTeam's optimistic update path)
    EventHub::instance().emit("team.inbound", {
        {"type", "team.joined"},
        {"teamId", "bridge-team"},
        {"leaderId", "admin"},
        {"members", nlohmann::json::array({"bridge-member"})},
    });
    EXPECT_TRUE(isJoined());
    const auto* statusFn = findFunction(mod_, "getTeamStatus");
    const std::string status = (*statusFn)({}).asString();
    EXPECT_NE(status.find("\"teamId\":\"bridge-team\""), std::string::npos);
    EXPECT_NE(status.find("\"leaderId\":\"admin\""), std::string::npos);
    EXPECT_NE(status.find("bridge-member"), std::string::npos);

    // member_joined event reached via on() subscription (payload JSON string passed to callback)
    const auto* onFn = findFunction(mod_, "on");
    std::string seenPayload;
    auto memberCb = ScriptValue::fromCallable([&seenPayload](const std::vector<ScriptValue>& args) -> ScriptValue {
        seenPayload = args.at(0).asString();
        return ScriptValue::fromBool(true);
    });
    ASSERT_TRUE((*onFn)({ScriptValue::fromString("member_joined"), memberCb}).asBool());
    EventHub::instance().emit("team.inbound", {
        {"type", "team.member_joined"},
        {"teamId", "bridge-team"},
        {"memberId", "late-member"},
    });
    EXPECT_NE(seenPayload.find("late-member"), std::string::npos);

    // Member list appended
    const std::string after = (*statusFn)({}).asString();
    EXPECT_NE(after.find("late-member"), std::string::npos);

    // Finish in the "joined" terminal state: the A11 empty-state case skips when teamId is nonempty;
    // leaving "client exists but not joined" would make its state=idle assertion unreachable and not skipped
    ensureJoined();
}

TEST_F(TeamGlueCoverageTest, InboundBridgeDrivesVoteLifecycle) {
    ensureJoined();
    const auto* voteResultFn = findFunction(mod_, "getVoteResult");

    // vote_started enters the local vote table (votes_ was long only writable by handleServerMessage,
    // deemed unreachable via glue -- reachable after the team.inbound bridge was connected)
    EventHub::instance().emit("team.inbound", {
        {"type", "team.vote_started"},
        {"voteId", "v-bridge"},
        {"teamId", "cov-team"},
        {"proposerId", "admin"},
        {"subject", "switch map"},
        {"deadline", 1715299200000},
    });
    const std::string started = (*voteResultFn)({ScriptValue::fromString("v-bridge")}).asString();
    EXPECT_NE(started.find("\"voteId\":\"v-bridge\""), std::string::npos);
    EXPECT_NE(started.find("\"active\":true"), std::string::npos);

    // vote_ended fills responses with the result and settles active=false
    EventHub::instance().emit("team.inbound", {
        {"type", "team.vote_ended"},
        {"voteId", "v-bridge"},
        {"result", {{"cov-member", "yes"}}},
    });
    const std::string ended = (*voteResultFn)({ScriptValue::fromString("v-bridge")}).asString();
    EXPECT_NE(ended.find("cov-member"), std::string::npos);
    EXPECT_NE(ended.find("\"active\":false"), std::string::npos);

    // Same as above: keep the "joined" terminal state to avoid the A11 empty-state blind spot
    ensureJoined();
}

TEST_F(TeamGlueCoverageTest, InboundBridgeDrivesCustomPushTypes) {
    ensureJoined();

    // Unrecognized messageType (custom type in team-wide push) reaches script subscriptions as a
    // team.<type> event instead of being silently dropped for lack of local state handling
    const auto* onFn = findFunction(mod_, "on");
    std::string seenPayload;
    auto noticeCb = ScriptValue::fromCallable([&seenPayload](const std::vector<ScriptValue>& args) -> ScriptValue {
        seenPayload = args.at(0).asString();
        return ScriptValue::fromBool(true);
    });
    ASSERT_TRUE((*onFn)({ScriptValue::fromString("system.notice"), noticeCb}).asBool());

    EventHub::instance().emit("team.inbound", {
        {"type", "system.notice"},
        {"teamId", "cov-team"},
        {"text", "maintenance in 5 min"},
    });
    EXPECT_NE(seenPayload.find("system.notice"), std::string::npos);
    EXPECT_NE(seenPayload.find("maintenance in 5 min"), std::string::npos);

    // Same as above: keep the joined terminal state
    ensureJoined();
}

} // anonymous namespace
