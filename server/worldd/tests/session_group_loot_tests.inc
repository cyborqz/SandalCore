// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/session_group_loot_tests.inc
//
//  Registered tests of test_worldd_session: the loot rules of a party and a raid (social, group chat and group loot).  A group holds its party's rules, its raid's rules and
//  the raid's "Use Party Loot Rules" box, and the frame and the settings update every member is sent carry what it holds.  The leader's change of the rules (992 in a party, 993 in a
//  raid) opens the game's vote window for the other members (ClientRequestGroupLootAllocationMethodsApproval) and 80% yes, the leader counting as a yes, makes it count: 2 of 2, 3 of
//  3, 4 of 4, 4 of 5, 7 of 8.  The answers (406 yes, 768 no) count once, only with exactly the rules asked; a leave is counted again; 125 s end the vote; the leader changing, a conversion
//  and a disband end it with no result.  Everybody reads the result as an info line.  The box (892) and the master looter (871) are the leader's at once.  The helpers of the party, raid
//  and chat tests and of session_group_chat_tests.inc and session_group_lines_tests.inc are reused.
// ============================================================================

namespace {

using group_loot::Rules;

/// A rule set that is not the game's starting one: Free for All with every rarity on Default.
Rules gloot_ffa() {
    Rules r;
    r.default_rule = group_loot::kFreeForAll;
    r.by_rarity = {0, 0, 0, 0, 0, 0, 0};
    return r;
}

/// A second one: Round Robin with every rarity on Master Looter.
Rules gloot_master_rules() {
    Rules r;
    r.default_rule = group_loot::kRoundRobin;
    r.by_rarity = {3, 3, 3, 3, 3, 3, 3};
    return r;
}

const char* const kGlootMethodNames[8] = {"DefaultLootAllocationMethod", "CommonLootAllocationMethod",    "UncommonLootAllocationMethod", "RareLootAllocationMethod",
                                          "HeroicLootAllocationMethod",  "EpicLootAllocationMethod",     "LegendaryLootAllocationMethod", "ArtifactLootAllocationMethod"};

/// The eight numbers of `r`, the default rule first.
std::array<uint64_t, 8> gloot_numbers(const Rules& r) {
    std::array<uint64_t, 8> n{};
    n[0] = r.default_rule;
    for (size_t i = 0; i < group_loot::kRarities; ++i) n[1 + i] = r.by_rarity[i];
    return n;
}

/// The parameters of a call that carries FLootAllocationMethods as "Methods", with any eight numbers.
repl::RpcParams gloot_params(const schema::ClassSchema& pc_cls, const char* call, const std::array<uint64_t, 8>& numbers) {
    repl::RpcParams params;
    const schema::RpcSchema* rpc = pc_cls.rpc(call);
    if (!rpc) return params;
    bool ok = true;
    for (size_t i = 0; i < numbers.size(); ++i) ok = ok && repl::set_rpc_param(*rpc, params, std::string("Methods.") + kGlootMethodNames[i], repl::Value::u64(numbers[i]));
    return ok ? params : repl::RpcParams{};
}

/// Player `who` sends the leader's change of the party's (992) or the raid's (993) rules.
bool gloot_propose(PartyWorld& w, size_t who, const Rules& r, bool raid = false) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const char* call = raid ? "ServerTrySetRaidLootAllocationMethods" : "ServerTrySetPartyLootAllocationMethods";
    return party_send(w, who, call, gloot_params(pc_cls, call, gloot_numbers(r)));
}

/// ... with any eight numbers (the ones the game does not know too).
bool gloot_propose_numbers(PartyWorld& w, size_t who, const std::array<uint64_t, 8>& numbers, bool raid = false) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const char* call = raid ? "ServerTrySetRaidLootAllocationMethods" : "ServerTrySetPartyLootAllocationMethods";
    return party_send(w, who, call, gloot_params(pc_cls, call, numbers));
}

/// Player `who` answers a vote: 406 for yes, 768 for no, with `r`.
bool gloot_answer(PartyWorld& w, size_t who, bool yes, const Rules& r) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const char* call = yes ? "ServerApproveGroupLootAllocationMethods" : "ServerRejectGroupLootAllocationMethods";
    return party_send(w, who, call, gloot_params(pc_cls, call, gloot_numbers(r)));
}

/// The rules a call or a frame carries at `prefix` ("Methods", "NewGroup.PartySettings.LootAllocationMethods" ...).
Rules gloot_methods_of(const repl::RpcCall& call, const std::string& prefix) {
    Rules r;
    const auto number = [&](const char* name) { return repl::rpcf::uint_or(repl::rpcf::value_of(*call.rpc, call.params, prefix + "." + name), 0).value_or(99); };
    r.default_rule = static_cast<uint8_t>(number(kGlootMethodNames[0]));
    for (size_t i = 0; i < group_loot::kRarities; ++i) r.by_rarity[i] = static_cast<uint8_t>(number(kGlootMethodNames[1 + i]));
    return r;
}

struct GlootRequest {
    std::string from;
    Rules       rules;
};

/// The votes a player's client was asked to answer from chain `from` on.
std::vector<GlootRequest> gloot_requests_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<GlootRequest> out;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientRequestGroupLootAllocationMethodsApproval");
        if (!call) continue;
        GlootRequest request;
        if (const auto* s = repl::rpcf::as<std::string>(repl::rpcf::value_of(*call->rpc, call->params, "RequestingPlayer"))) request.from = *s;
        request.rules = gloot_methods_of(*call, "Methods");
        out.push_back(std::move(request));
    }
    return out;
}

/// What a ClientUpdateGroupSettings carries of the loot.
struct GlootSettings {
    Rules party, raid;
    bool  use_party = false;
};

std::vector<GlootSettings> gloot_settings_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<GlootSettings> out;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientUpdateGroupSettings");
        if (!call) continue;
        GlootSettings s;
        s.party = gloot_methods_of(*call, "PartySettings.LootAllocationMethods");
        s.raid = gloot_methods_of(*call, "RaidSettings.LootAllocationMethods");
        s.use_party = repl::rpcf::bool_or(repl::rpcf::value_of(*call->rpc, call->params, "RaidSettings.bOverridePartyLootSettings"), false).value_or(false);
        out.push_back(s);
    }
    return out;
}

/// What a ClientUpdateGroup carries of the loot, and the master looter.
struct GlootFrame {
    bool                    present = false;
    Rules                   party, raid;
    bool                    use_party = false;
    std::array<uint32_t, 4> master{};
    uint64_t                group_type = 0;
};

std::optional<GlootFrame> gloot_frame_of(const fake::Delivered& d, const schema::ClassSchema& pc_cls) {
    const auto call = party_single_rpc(d, pc_cls, "ClientUpdateGroup");
    if (!call) return std::nullopt;
    GlootFrame f;
    f.present = true;
    f.party = gloot_methods_of(*call, "NewGroup.PartySettings.LootAllocationMethods");
    f.raid = gloot_methods_of(*call, "NewGroup.RaidSettings.LootAllocationMethods");
    f.use_party = repl::rpcf::bool_or(repl::rpcf::value_of(*call->rpc, call->params, "NewGroup.RaidSettings.bOverridePartyLootSettings"), false).value_or(false);
    f.master = party_words(*call, "NewGroup.MasterLooterGuid");
    f.group_type = repl::rpcf::uint_or(repl::rpcf::value_of(*call->rpc, call->params, "NewGroup.GroupType"), 0).value_or(0);
    return f;
}

std::vector<GlootFrame> gloot_frames_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<GlootFrame> out;
    for (size_t i = from; i < got.size(); ++i) {
        if (auto f = gloot_frame_of(got[i], pc_cls)) out.push_back(*f);
    }
    return out;
}

GlootFrame gloot_last_frame(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls) {
    const auto frames = gloot_frames_in(got, pc_cls, 0);
    return frames.empty() ? GlootFrame{} : frames.back();
}

/// The ClientUpdatePartyMasterLooter a player's client was given from chain `from` on.
std::vector<std::array<uint32_t, 4>> gloot_master_updates_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<std::array<uint32_t, 4>> out;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientUpdatePartyMasterLooter");
        if (call) out.push_back(party_words(*call, "MasterLooter"));
    }
    return out;
}

/// ServerSetGroupMasterLooter(name) and ServerSetOverridePartyLootSettings(on) from player `who`.
bool gloot_set_master(PartyWorld& w, size_t who, const std::string& name) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerSetGroupMasterLooter");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "MasterLooterName", repl::Value::str(name))) return false;
    return party_send(w, who, "ServerSetGroupMasterLooter", params);
}

bool gloot_set_use_party(PartyWorld& w, size_t who, bool on) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerSetOverridePartyLootSettings");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "bOverridePartyLootSettings", repl::Value::boolean(on))) return false;
    return party_send(w, who, "ServerSetOverridePartyLootSettings", params);
}

/// A quiet party (or raid) of `n` with p1 leading: the lines of forming it have been read and gone.
bool gloot_group(PartyWorld& w, size_t n, bool raid, const schema::ClassSchema& pc_cls) {
    if (!party_enter(w, n)) return false;
    return gl_group(w, n, raid, pc_cls);
}

}  // namespace

// -------------------------------------------------------------------------------------------------------------------------------
//  what the group holds
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_starting_rules_in_frame_and_settings() {
    std::printf("a new party holds the game's starting loot rules, and its frame and settings update carry what it holds\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 2), "two players enter the world");
    if (!w[0].s || !w[1].s) return;
    CHECK(form_party(w, 2, pc_cls), "p1 leads a party of two");
    const Rules start;
    const GlootFrame frame = gloot_last_frame(w[1].got, pc_cls);
    CHECK(frame.present && frame.party == start && frame.raid == start && !frame.use_party, "the frame holds Round Robin, Common on Default and the other six on Need or Greed, for the party and for the raid, and the box off");
    const auto settings = gloot_settings_in(w[1].got, pc_cls, 0);
    CHECK(settings.size() == 1 && settings[0].party == start && settings[0].raid == start && !settings[0].use_party, "the settings update after the first two-member frame holds the same");
}

AOC_REGISTER_TEST(test_group_loot_starting_rules_in_frame_and_settings);

// -------------------------------------------------------------------------------------------------------------------------------
//  the vote
// -------------------------------------------------------------------------------------------------------------------------------

/// A party of `n`, p1 proposes Free for All; the first `yes` of the others answer yes and the next `no` answer no, each with the proposed rules.  True when the vote came to
/// `passes`: every member reads the result (and nothing else), every member holds the new rules (or the old ones) in the frame and the settings update, and each of the others was asked once.
static bool gloot_vote_case(size_t n, size_t yes, size_t no, bool passes, std::string* why) {
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    if (!gloot_group(w, n, false, pc_cls)) {
        *why = "the party of " + std::to_string(n) + " did not form";
        return false;
    }
    const Rules proposed = gloot_ffa();
    GcMarks marks(w);
    if (!gloot_propose(w, 0, proposed)) {
        *why = "the call was not sent";
        return false;
    }
    w.settle();
    for (size_t i = 0; i < n; ++i) {
        const auto asked = gloot_requests_in(w[i].got, pc_cls, marks.at[i]);
        if (i == 0 ? !asked.empty() : (asked.size() != 1 || asked[0].from != "p1" || !(asked[0].rules == proposed))) {
            *why = "p" + std::to_string(i + 1) + " was asked " + std::to_string(asked.size()) + " time(s)" + (asked.size() == 1 ? ", by " + asked[0].from + " or for other rules" : "");
            return false;
        }
    }
    if (!w[0].s->loot_vote_running()) {
        *why = "no vote is running";
        return false;
    }
    for (size_t k = 0; k < yes; ++k) gloot_answer(w, 1 + k, true, proposed);
    for (size_t k = 0; k < no; ++k) gloot_answer(w, 1 + yes + k, false, proposed);
    w.settle();
    std::vector<std::pair<size_t, std::string>> expected;
    for (size_t i = 0; i < n; ++i) expected.push_back({i, passes ? "16 LootRulesChanged" : "16 LootRulesDeclined"});
    if (!gl_told_all(w, marks, expected, n, why)) return false;
    if (w[0].s->loot_vote_running()) {
        *why = "the vote still runs";
        return false;
    }
    for (size_t i = 0; i < n; ++i) {
        const GlootFrame frame = gloot_last_frame(w[i].got, pc_cls);
        const auto updates = gloot_settings_in(w[i].got, pc_cls, marks.at[i]);
        const Rules want = passes ? proposed : Rules{};
        if (!(frame.party == want) || !(frame.raid == Rules{})) {
            *why = "p" + std::to_string(i + 1) + "'s last frame does not hold the rules";
            return false;
        }
        // a vote that passes sends every member the new rules; one that fails or runs out sends the settings again too, with the old rules, so that the leader's open settings window
        // does not keep the rules he picked
        if (updates.size() != 1 || !(updates[0].party == want) || !(updates[0].raid == Rules{})) {
            *why = "p" + std::to_string(i + 1) + " got " + std::to_string(updates.size()) + " settings update(s), or one that does not hold the " + (passes ? "new" : "old") + " rules";
            return false;
        }
    }
    return true;
}

static void test_group_loot_vote_pass_and_fail() {
    std::printf("the vote: 80%% of the members, rounded up, passes it; the others are asked, the result is an info line to everybody, and the settings follow\n");
    std::string why;
    struct Row {
        size_t n, yes, no;
        bool   passes;
        const char* what;
    };
    const Row rows[] = {
        {2, 1, 0, true, "2 of 2: his yes passes it"},
        {2, 0, 1, false, "2 of 2: his no fails it"},
        {3, 2, 0, true, "3 of 3: both yes pass it"},
        {3, 1, 1, false, "3 of 3: one no fails it"},
        {4, 3, 0, true, "4 of 4: all three yes pass it"},
        {4, 2, 1, false, "4 of 4: one no fails it"},
        {5, 3, 0, true, "4 of 5: three yes (and the leader) pass it before the fifth answers"},
        {5, 3, 1, true, "4 of 5: ... and the fifth's no comes too late to change it"},
        {5, 2, 2, false, "4 of 5: two no fail it"},
        {8, 6, 0, true, "7 of 8: six yes pass it"},
        {8, 5, 2, false, "7 of 8: two no fail it"},
    };
    for (const Row& row : rows) {
        why.clear();
        const bool ok = gloot_vote_case(row.n, row.yes, row.no, row.passes, &why);
        CHECK(ok, (std::string(row.what) + (ok ? "" : ": " + why)).c_str());
    }
}

AOC_REGISTER_TEST(test_group_loot_vote_pass_and_fail);

static void test_group_loot_vote_alone_counts_at_once() {
    std::printf("alone in the group the leader's change counts at once, and the leader reads the result\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 2), "two players enter the world");
    if (!w[0].s || !w[1].s) return;
    CHECK(party_invite(w, 0, "p2"), "p1 invites p2, who does not answer: p1 stands in a group of one");
    w.settle();
    gl_run(w, 4000);
    GcMarks marks(w);
    CHECK(gloot_propose(w, 0, gloot_ffa()), "p1 sends new rules");
    w.settle();
    std::string why;
    CHECK(gl_told_all(w, marks, {{0, "16 LootRulesChanged"}}, 2, &why), ("he reads the result and the invited player nothing: " + why).c_str());
    CHECK(!w[0].s->loot_vote_running() && gloot_last_frame(w[0].got, pc_cls).party == gloot_ffa() && gloot_requests_in(w[1].got, pc_cls, 0).empty(), "the rules are held, no vote ran and nobody was asked");
}

AOC_REGISTER_TEST(test_group_loot_vote_alone_counts_at_once);

static void test_group_loot_vote_answers() {
    std::printf("the vote: a wrong rule set in an answer, two answers from one member, an answer from a player who was not asked, a late answer\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
    if (!w[2].s) return;
    GcMarks marks(w);
    const Rules proposed = gloot_ffa();
    CHECK(gloot_propose(w, 0, proposed), "p1 proposes Free for All");
    w.settle();
    CHECK(gloot_answer(w, 1, true, gloot_master_rules()) && gloot_answer(w, 1, true, Rules{}), "p2 answers yes twice, with other rules than were asked");
    w.settle();
    CHECK(w[0].s->loot_vote_running() && gloot_last_frame(w[0].got, pc_cls).party == Rules{}, "neither counted: the vote runs and the rules are the old ones");
    CHECK(gloot_answer(w, 1, true, proposed) && gloot_answer(w, 1, true, proposed), "p2 answers yes with the proposed rules, and again");
    w.settle();
    CHECK(w[0].s->loot_vote_running(), "his answer counts once: 2 of 3 is not enough");
    CHECK(gloot_answer(w, 0, false, proposed), "the leader sends a no of his own");
    w.settle();
    CHECK(w[0].s->loot_vote_running(), "the leader is not asked: it changes nothing");
    CHECK(gloot_answer(w, 2, true, proposed), "p3 answers yes");
    w.settle();
    std::string why;
    CHECK(!w[0].s->loot_vote_running() && gl_told_all(w, marks, {{0, "16 LootRulesChanged"}, {1, "16 LootRulesChanged"}, {2, "16 LootRulesChanged"}}, 3, &why), ("3 of 3: it passed, and each read it once: " + why).c_str());
    const size_t before = w[0].got.size();
    const GcMarks late(w);
    CHECK(gloot_answer(w, 1, false, proposed), "p2's window, left open, answers no after the vote has ended");
    w.settle();
    gl_run(w, 2000);
    CHECK(w[0].got.size() == before && gloot_last_frame(w[0].got, pc_cls).party == proposed && gl_told(w, 1, late).empty() && gc_since(w, 1, late).empty(), "it is ignored without a line, and the rules stay");
}

AOC_REGISTER_TEST(test_group_loot_vote_answers);

static void test_group_loot_vote_joiner_has_no_vote() {
    std::printf("the vote: a player who joins while it runs has no vote and does not count\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 4), "four players enter the world");
    if (!w[3].s) return;
    CHECK(form_party(w, 3, pc_cls), "p1 leads a party of three");
    gl_run(w, 8000);
    const Rules proposed = gloot_ffa();
    CHECK(gloot_propose(w, 0, proposed), "p1 proposes Free for All");
    w.settle();
    CHECK(party_pair(w, 0, 3, pc_cls), "p4 joins");
    CHECK(gloot_requests_in(w[3].got, pc_cls, 0).empty(), "he is not asked");
    CHECK(gloot_answer(w, 3, true, proposed) && gloot_answer(w, 1, true, proposed), "he answers yes, and p2 yes");
    w.settle();
    CHECK(w[0].s->loot_vote_running(), "his yes counts for nothing: p3 is still waited for (3 of 3 asked at the start)");
    CHECK(gloot_answer(w, 2, true, proposed), "p3 answers yes");
    w.settle();
    CHECK(!w[0].s->loot_vote_running() && gloot_last_frame(w[3].got, pc_cls).party == proposed, "it passes on the three, and the one who joined holds the rules too");
}

AOC_REGISTER_TEST(test_group_loot_vote_joiner_has_no_vote);

static void test_group_loot_vote_a_leave_decides() {
    std::printf("the vote: a member who leaves is taken out and the count is made again\n");
    {
        PartyWorld w;
        const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
        CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
        if (!w[2].s) return;
        GcMarks marks(w);
        const Rules proposed = gloot_ffa();
        CHECK(gloot_propose(w, 0, proposed) && (w.settle(), gloot_answer(w, 1, true, proposed)), "p1 proposes, p2 answers yes");
        w.settle();
        CHECK(w[0].s->loot_vote_running(), "p3 is waited for");
        CHECK(party_leave(w, 2), "p3 leaves");
        w.settle();
        gl_run(w, 4000);
        CHECK(!w[0].s->loot_vote_running() && gloot_last_frame(w[0].got, pc_cls).party == proposed && gloot_last_frame(w[1].got, pc_cls).party == proposed, "two of two: it passed, on the leave");
        CHECK(gl_told(w, 0, marks) == "16 PlayerLeftParty(p3), 16 LootRulesChanged" && gl_told(w, 1, marks) == "16 PlayerLeftParty(p3), 16 LootRulesChanged" && gl_told(w, 2, marks) == "16 YouLeftParty",
              "the members read who left and then the result; the one who left reads only that he left");
    }
    {
        PartyWorld w;
        const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
        CHECK(gloot_group(w, 4, false, pc_cls), "a party of four");
        if (!w[3].s) return;
        const Rules proposed = gloot_ffa();
        CHECK(gloot_propose(w, 0, proposed) && (w.settle(), gloot_answer(w, 1, true, proposed)), "p1 proposes, p2 answers yes");
        w.settle();
        CHECK(party_leave(w, 1), "p2, who had said yes, leaves");
        w.settle();
        CHECK(w[0].s->loot_vote_running(), "three members now, all three must say yes, and one has (the leader)");
        CHECK(gloot_answer(w, 2, true, proposed), "p3 answers yes");
        w.settle();
        CHECK(w[0].s->loot_vote_running(), "p4 is waited for");
        CHECK(gloot_answer(w, 3, false, proposed), "p4 answers no");
        w.settle();
        CHECK(!w[0].s->loot_vote_running() && gloot_last_frame(w[0].got, pc_cls).party == Rules{}, "it failed: the rules are the old ones");
    }
    {
        PartyWorld w;
        const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
        CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
        if (!w[2].s) return;
        const Rules proposed = gloot_ffa();
        CHECK(gloot_propose(w, 0, proposed) && (w.settle(), gloot_answer(w, 1, false, proposed)), "p1 proposes, p2 says no");
        w.settle();
        CHECK(!w[0].s->loot_vote_running(), "it failed on the no");
        const size_t before = w[0].got.size();
        CHECK(party_leave(w, 1), "p2 leaves");
        w.settle();
        CHECK(gloot_last_frame(w[0].got, pc_cls).party == Rules{} && gloot_frames_in(w[0].got, pc_cls, before).size() == 1, "a failed vote does not pass because the member who said no is gone");
    }
}

AOC_REGISTER_TEST(test_group_loot_vote_a_leave_decides);

static void test_group_loot_vote_timeout() {
    std::printf("the vote: it fails 125 s after it started, and the clock does not touch a group that is gone\n");
    {
        PartyWorld w;
        const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
        CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
        if (!w[2].s) return;
        GcMarks marks(w);
        const Rules proposed = gloot_ffa();
        CHECK(gloot_propose(w, 0, proposed) && (w.settle(), gloot_answer(w, 1, true, proposed)), "p1 proposes, p2 answers yes, p3 does not answer");
        w.settle();
        w.t += std::chrono::seconds(124);
        w.step();
        CHECK(w[0].s->loot_vote_running(), "124 s on, it runs");
        w.t += std::chrono::seconds(2);
        w.step();
        std::string why;
        CHECK(!w[0].s->loot_vote_running() && gl_told_all(w, marks, {{0, "16 LootRulesDeclined"}, {1, "16 LootRulesDeclined"}, {2, "16 LootRulesDeclined"}}, 3, &why), ("126 s on, it has failed and each reads it once: " + why).c_str());
        CHECK(gloot_last_frame(w[0].got, pc_cls).party == Rules{}, "the rules are the old ones");
        for (size_t i = 0; i < 3; ++i) {   // a vote that runs out puts every settings window right too: the leader's still shows the rules he picked
            const auto updates = gloot_settings_in(w[i].got, pc_cls, marks.at[i]);
            CHECK(updates.size() == 1 && updates[0].party == Rules{} && updates[0].raid == Rules{}, ("p" + std::to_string(i + 1) + " is sent the group's settings again, with the old rules").c_str());
        }
        CHECK(gloot_answer(w, 2, true, proposed), "p3's window answers late");
        w.settle();
        CHECK(gloot_last_frame(w[2].got, pc_cls).party == Rules{}, "nothing happens");
    }
    {
        // the group goes (a disband) with a vote running: the clock finds no group and no vote
        PartyWorld w;
        const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
        CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
        if (!w[2].s) return;
        CHECK(gloot_propose(w, 0, gloot_ffa()), "p1 proposes");
        w.settle();
        CHECK(party_disband(w, 0), "p1 disbands the group");
        w.settle();
        GcMarks marks(w);
        w.t += std::chrono::seconds(300);
        w.step();
        w.step();
        gl_run(w, 4000);
        std::string why;
        CHECK(!w[0].s->in_party() && gl_told_all(w, marks, {}, 3, &why), ("300 s on, nobody reads anything: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_loot_vote_timeout);

static void test_group_loot_vote_ends_without_a_result() {
    std::printf("the vote: the leader changing, the party becoming a raid or back, a disband and the leader leaving end it with no result\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const Rules proposed = gloot_ffa();
    // each case: a party of three with a vote running and p2 having said yes; the event; p3's yes comes after it: nothing passes, nothing is read about a vote
    const auto run_case = [&](const char* what, const std::function<void(PartyWorld&)>& event, bool raid_group) {
        PartyWorld w;
        if (!gloot_group(w, 3, raid_group, pc_cls) || !w[2].s) {
            CHECK(false, (std::string(what) + ": the group did not form").c_str());
            return;
        }
        CHECK(gloot_propose(w, 0, proposed, raid_group) && (w.settle(), gloot_answer(w, 1, true, proposed)), (std::string(what) + ": p1 proposes, p2 answers yes").c_str());
        w.settle();
        const bool running = w[0].s->loot_vote_running();
        GcMarks marks(w);
        event(w);
        w.settle();
        gl_run(w, 4000);
        const size_t frames_before = gloot_frames_in(w[2].got, pc_cls, marks.at[2]).size();
        const bool asked_again = !gloot_requests_in(w[2].got, pc_cls, marks.at[2]).empty();
        gloot_answer(w, 2, true, proposed);
        w.settle();
        gl_run(w, 4000);
        bool any_result_line = false;
        for (size_t i = 0; i < 3; ++i) {
            const std::string told = w[i].s ? gl_told(w, i, marks) : std::string();
            any_result_line = any_result_line || told.find("LootRules") != std::string::npos;
        }
        const GlootFrame last = gloot_last_frame(w[2].got, pc_cls);
        const bool rules_unchanged = !(last.party == proposed) && !(last.raid == proposed);
        CHECK(running && !asked_again && !any_result_line && rules_unchanged && gloot_frames_in(w[2].got, pc_cls, marks.at[2]).size() == frames_before + 0,
              (std::string(what) + ": the vote ended with no result: nobody read a result, and p3's yes changed nothing").c_str());
        if (w[0].s && w[0].s->in_party()) CHECK(!w[0].s->loot_vote_running(), (std::string(what) + ": no vote is running").c_str());
    };
    run_case("a leader change", [&](PartyWorld& w) { party_promote(w, 0, "p2"); }, false);
    run_case("a conversion to a raid", [&](PartyWorld& w) { raid_convert(w, 0); }, false);
    run_case("a conversion back to a party", [&](PartyWorld& w) { raid_convert_back(w, 0); }, true);
    run_case("a disband", [&](PartyWorld& w) { party_disband(w, 0); }, false);
    run_case("the leader leaving", [&](PartyWorld& w) { party_leave(w, 0); }, false);
}

AOC_REGISTER_TEST(test_group_loot_vote_ends_without_a_result);

static void test_group_loot_vote_refusals() {
    std::printf("the vote: a member's change is one system line, rules the game does not know are refused, the same rules and a second vote\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
    if (!w[2].s) return;
    const Rules proposed = gloot_ffa();
    {   // a member is not the leader
        GcMarks marks(w);
        CHECK(gloot_propose(w, 1, proposed), "p2, who is not the leader, proposes");
        w.settle();
        std::string why;
        CHECK(gc_all_hear(w, {1}, {0, 2}, marks, gc_refusal("Only the party leader may change the loot rules."), &why), ("he reads the one line: " + why).c_str());
        const auto settings = gloot_settings_in(w[1].got, pc_cls, marks.at[1]);
        CHECK(settings.size() == 1 && settings[0].party == Rules{}, "and his window is sent what the group holds");
        CHECK(gloot_requests_in(w[0].got, pc_cls, marks.at[0]).empty() && gloot_requests_in(w[2].got, pc_cls, marks.at[2]).empty() && !w[0].s->loot_vote_running(), "nobody is asked, no vote runs");
    }
    {   // rules the game does not know
        gl_run(w, 3000);   // (the leader's budget is a burst of four calls and two more a second)
        const GcMarks marks(w);
        CHECK(gloot_propose_numbers(w, 0, {2, 0, 0, 0, 0, 0, 0, 0}) && gloot_propose_numbers(w, 0, {3, 0, 0, 0, 0, 0, 0, 0}) && gloot_propose_numbers(w, 0, {0, 0, 0, 0, 4, 0, 0, 0}) &&
                  gloot_propose_numbers(w, 0, {0, 0, 0, 0, 0, 0, 0, 7}),
              "p1 proposes a default rule of 2, a default rule of 3, a method of 4 and a method of 7 (the most the wire's bits carry)");
        w.settle();
        CHECK(!w[0].s->loot_vote_running() && gloot_requests_in(w[1].got, pc_cls, marks.at[1]).empty() && gloot_requests_in(w[2].got, pc_cls, marks.at[2]).empty(), "all refused: no vote, nobody asked");
        CHECK(gc_since(w, 1, marks).empty() && gc_since(w, 2, marks).empty(), "and nobody reads anything");
    }
    {   // the same rules as held
        gl_run(w, 3000);
        const GcMarks marks(w);
        CHECK(gloot_propose(w, 0, Rules{}), "p1 proposes the rules the group holds");
        w.settle();
        gl_run(w, 2000);
        CHECK(!w[0].s->loot_vote_running() && gloot_requests_in(w[1].got, pc_cls, marks.at[1]).empty() && gc_since(w, 0, marks).empty() && gl_told(w, 0, marks).empty(), "nothing happens: no vote, no line");
    }
    {   // a second change while one runs
        gl_run(w, 3000);
        CHECK(gloot_propose(w, 0, proposed), "p1 proposes Free for All");
        w.settle();
        const GcMarks marks(w);
        CHECK(gloot_propose(w, 0, gloot_master_rules()), "p1 proposes something else while the vote runs");
        w.settle();
        std::string why;
        CHECK(gc_all_hear(w, {0}, {1, 2}, marks, "124 Server: A loot rule change is already being voted on.", &why), ("he reads the one line: " + why).c_str());
        CHECK(gloot_requests_in(w[1].got, pc_cls, marks.at[1]).empty(), "nobody is asked again");
        CHECK(gloot_answer(w, 1, true, proposed) && gloot_answer(w, 2, true, proposed), "the first vote goes on and passes");
        w.settle();
        CHECK(gloot_last_frame(w[0].got, pc_cls).party == proposed, "with the first rules");
    }
    {   // a raid's call in a party and a party's call in a raid
        gl_run(w, 3000);
        const GcMarks marks(w);
        CHECK(gloot_propose(w, 0, gloot_master_rules(), /*raid=*/true), "p1 sends the raid's call in a party");
        w.settle();
        CHECK(!w[0].s->loot_vote_running() && gloot_requests_in(w[1].got, pc_cls, marks.at[1]).empty(), "ignored: no vote");
    }
    {   // the request budget: forty changes at once
        const GcMarks marks(w);
        for (int i = 0; i < 40; ++i) gloot_propose(w, 1, gloot_master_rules());
        w.settle();
        const auto lines = chat_lines_in(w[1].got, pc_cls, marks.at[1]);
        CHECK(lines.size() <= 6 && !lines.empty(), ("forty calls of a member at once: the budget lets a burst through and drops the rest (" + std::to_string(lines.size()) + " refusal lines)").c_str());
    }
}

AOC_REGISTER_TEST(test_group_loot_vote_refusals);

static void test_group_loot_raid_rules_and_conversions() {
    std::printf("a raid has its own rules and the box; a party that becomes a raid copies its rules with the box off; a raid that becomes a party has the party's rules again\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
    if (!w[2].s) return;
    const Rules party_rules = gloot_ffa(), raid_rules = gloot_master_rules();
    CHECK(gloot_propose(w, 0, party_rules) && (w.settle(), gloot_answer(w, 1, true, party_rules)) && (w.settle(), gloot_answer(w, 2, true, party_rules)), "the party votes Free for All in");
    w.settle();
    CHECK(raid_convert(w, 0), "p1 converts it to a raid");
    w.settle();
    GlootFrame frame = gloot_last_frame(w[1].got, pc_cls);
    CHECK(frame.group_type == 1 && frame.party == party_rules && frame.raid == party_rules && !frame.use_party, "the raid holds a copy of the party's rules, with the box off");
    CHECK(gloot_propose(w, 0, raid_rules, /*raid=*/true), "the raid leader proposes other rules with the raid's call");
    w.settle();
    CHECK(gloot_requests_in(w[1].got, pc_cls, 0).size() == 2 && gloot_requests_in(w[1].got, pc_cls, 0).back().rules == raid_rules, "the others are asked");
    CHECK(gloot_answer(w, 1, true, raid_rules) && gloot_answer(w, 2, true, raid_rules), "they say yes");
    w.settle();
    frame = gloot_last_frame(w[2].got, pc_cls);
    CHECK(frame.party == party_rules && frame.raid == raid_rules && !frame.use_party, "the raid's rules changed and the party's did not");
    {
        const GcMarks marks(w);
        CHECK(gloot_propose(w, 0, gloot_ffa(), /*raid=*/false), "the party's call in a raid");
        w.settle();
        CHECK(!w[0].s->loot_vote_running() && gloot_requests_in(w[1].got, pc_cls, marks.at[1]).empty(), "is ignored");
    }
    {
        const GcMarks marks(w);
        CHECK(gloot_set_use_party(w, 0, true), "the raid leader ticks \"Use Party Loot Rules\"");
        w.settle();
        for (size_t i = 0; i < 3; ++i) {
            const auto settings = gloot_settings_in(w[i].got, pc_cls, marks.at[i]);
            const GlootFrame f = gloot_last_frame(w[i].got, pc_cls);
            CHECK(settings.size() == 1 && settings[0].use_party && settings[0].party == party_rules && settings[0].raid == raid_rules && f.use_party && f.party == party_rules && f.raid == raid_rules,
                  ("p" + std::to_string(i + 1) + " is sent the box on, with both rule sets as they are").c_str());
        }
        CHECK(gloot_set_use_party(w, 0, true), "ticked again");
        w.settle();
        CHECK(gloot_settings_in(w[1].got, pc_cls, marks.at[1]).size() == 1, "nothing new is sent");
        const GcMarks again(w);
        CHECK(gloot_set_use_party(w, 1, false), "a member clears it");
        w.settle();
        std::string why;
        CHECK(gc_all_hear(w, {1}, {0, 2}, again, "124 Server: Only the raid leader may change the loot rules.", &why), ("he reads the one line: " + why).c_str());
        CHECK(gloot_last_frame(w[0].got, pc_cls).use_party, "the box stays on");
    }
    CHECK(raid_convert_back(w, 0), "the raid leader converts it back to a party");
    w.settle();
    frame = gloot_last_frame(w[1].got, pc_cls);
    CHECK(frame.group_type == 0 && frame.party == party_rules, "the party's rules are the party's again");
    {
        const GcMarks marks(w);
        CHECK(gloot_set_use_party(w, 0, false), "the box in a party");
        w.settle();
        CHECK(gloot_frames_in(w[0].got, pc_cls, marks.at[0]).empty(), "is ignored");
    }
    CHECK(raid_convert(w, 0), "and the party becomes a raid again");
    w.settle();
    frame = gloot_last_frame(w[1].got, pc_cls);
    CHECK(frame.group_type == 1 && frame.party == party_rules && frame.raid == party_rules && !frame.use_party, "the raid is a copy of the party's rules with the box off, whatever it held before");
}

AOC_REGISTER_TEST(test_group_loot_raid_rules_and_conversions);

// -------------------------------------------------------------------------------------------------------------------------------
//  the master looter
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_master_looter() {
    std::printf("the leader names the master looter by name: the frame carries him, every member is sent him, and everybody reads who he is\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gloot_group(w, 3, false, pc_cls), "a party of three");
    if (!w[2].s) return;
    CHECK(gloot_last_frame(w[0].got, pc_cls).master == w.guid_of(0), "the leader is the master looter when the party is made");
    {
        const GcMarks marks(w);
        CHECK(gloot_set_master(w, 0, "P2"), "p1 names \"P2\" (the name's case does not count)");
        w.settle();
        for (size_t i = 0; i < 3; ++i) {
            const auto updates = gloot_master_updates_in(w[i].got, pc_cls, marks.at[i]);
            CHECK(updates.size() == 1 && updates[0] == w.guid_of(1) && gloot_last_frame(w[i].got, pc_cls).master == w.guid_of(1), ("p" + std::to_string(i + 1) + " is sent p2 as the master looter, and the frame names him").c_str());
        }
        std::string why;
        CHECK(gl_told_all(w, marks, {{0, "16 NewMasterLooter(p2)"}, {1, "16 NewMasterLooter(p2)"}, {2, "16 NewMasterLooter(p2)"}}, 3, &why), ("everybody reads who he is: " + why).c_str());
    }
    {
        const GcMarks marks(w);
        CHECK(gloot_set_master(w, 0, "p2"), "p1 names him again");
        w.settle();
        gl_run(w, 2000);
        CHECK(gloot_master_updates_in(w[1].got, pc_cls, marks.at[1]).empty() && gl_told(w, 1, marks).empty(), "nothing new is sent or read");
    }
    {
        const GcMarks marks(w);
        CHECK(gloot_set_master(w, 0, "Nobody"), "p1 names a player who is not in the group");
        w.settle();
        std::string why;
        CHECK(gc_all_hear(w, {0}, {1, 2}, marks, "124 Server: Nobody is not in your group.", &why), ("he reads the one line: " + why).c_str());
        CHECK(gloot_master_updates_in(w[1].got, pc_cls, marks.at[1]).empty() && gloot_last_frame(w[0].got, pc_cls).master == w.guid_of(1), "the master looter is still p2");
    }
    {
        const GcMarks marks(w);
        CHECK(gloot_set_master(w, 2, "p3"), "p3, who is not the leader, names himself");
        w.settle();
        std::string why;
        CHECK(gc_all_hear(w, {2}, {0, 1}, marks, "124 Server: Only the party leader may change the loot rules.", &why), ("he reads the one line: " + why).c_str());
        CHECK(gloot_last_frame(w[0].got, pc_cls).master == w.guid_of(1), "the master looter is still p2");
    }
    {   // a master looter who leaves: the leader again
        CHECK(party_leave(w, 1), "p2, the master looter, leaves");
        w.settle();
        CHECK(gloot_last_frame(w[0].got, pc_cls).master == w.guid_of(0) && gloot_last_frame(w[2].got, pc_cls).master == w.guid_of(0), "the leader is the master looter again");
    }
}

AOC_REGISTER_TEST(test_group_loot_master_looter);

static void test_group_loot_raid_master_looter_line() {
    std::printf("in a raid the master looter's line is a raid's (category 20)\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gloot_group(w, 3, true, pc_cls), "a raid of three");
    if (!w[2].s) return;
    const GcMarks marks(w);
    CHECK(gloot_set_master(w, 0, "p3"), "p1 names p3");
    w.settle();
    std::string why;
    CHECK(gl_told_all(w, marks, {{0, "20 NewMasterLooter(p3)"}, {1, "20 NewMasterLooter(p3)"}, {2, "20 NewMasterLooter(p3)"}}, 3, &why), ("everybody reads it as a raid line: " + why).c_str());
    const GcMarks later(w);
    CHECK(gloot_propose(w, 0, gloot_ffa(), true) && (w.settle(), gloot_answer(w, 1, true, gloot_ffa())) && (w.settle(), gloot_answer(w, 2, true, gloot_ffa())), "the raid votes in new rules");
    w.settle();
    CHECK(gl_told_all(w, later, {{0, "20 LootRulesChanged"}, {1, "20 LootRulesChanged"}, {2, "20 LootRulesChanged"}}, 3, &why), ("and reads the result as a raid line: " + why).c_str());
    const GcMarks last(w);
    CHECK(gloot_propose(w, 0, gloot_master_rules(), true) && (w.settle(), gloot_answer(w, 1, false, gloot_master_rules())), "the raid votes on other rules and p2 says no");
    w.settle();
    CHECK(gl_told_all(w, last, {{0, "20 LootRulesDeclined"}, {1, "20 LootRulesDeclined"}, {2, "20 LootRulesDeclined"}}, 3, &why), ("the decline is a raid line: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_loot_raid_master_looter_line);

// -------------------------------------------------------------------------------------------------------------------------------
//  a group key that names no group
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_a_group_key_that_names_no_group_is_a_player_alone() {
    std::printf("whose kill it is: a port's group key that is none of the groups there are (the combat rig's port gives its own id) is a player in no group, and nothing is read through it\n");
    const auto fighter = [](uint64_t pawn, uint64_t key, double damage, bool blow) {
        combat::LootFighter f;
        f.pawn = pawn;
        f.group = key;
        f.damage = damage;
        f.killing_blow = blow;
        return f;
    };
    combat::LootDeath death;
    death.npc = 77;
    death.at = 100.0;
    death.x = 0.0;
    death.y = 0.0;
    death.fighters = {fighter(11, 11, 5.0, true)};
    CHECK(!PlayerSession::share_loot(death).has_value(), "one fighter whose key names no group: as before, nothing to decide");
    death.fighters = {fighter(11, 11, 40.0, false), fighter(12, 12, 90.0, true)};
    auto side = PlayerSession::share_loot(death);
    CHECK(side.has_value() && side->winners == std::vector<uint64_t>({12}) && side->takers.empty() && !side->allot, "two fighters, each with an id of his own as the key: two players alone, the one with 90 damage gets the corpse");
    death.fighters = {fighter(11, 0xdead0000u, 90.0, false), fighter(12, 0xdead0000u, 40.0, true)};
    side = PlayerSession::share_loot(death);
    CHECK(side.has_value() && side->winners == std::vector<uint64_t>({11}) && side->takers.empty() && !side->allot,
          "two fighters with the same key that names no group are not one side: the one with 90 damage gets the corpse, the other does not share it");
    death.fighters = {fighter(11, 0xdead0000u, 0.0, false), fighter(12, 0xbeef0000u, 0.0, false)};
    CHECK(!PlayerSession::share_loot(death).has_value(), "nobody did damage and nobody struck the blow: nobody wins, every fighter keeps his right");
    death.fighters.clear();
    CHECK(!PlayerSession::share_loot(death).has_value(), "no fighter: nothing");
}

AOC_REGISTER_TEST(test_group_loot_a_group_key_that_names_no_group_is_a_player_alone);
