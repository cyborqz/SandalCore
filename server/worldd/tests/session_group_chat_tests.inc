// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/session_group_chat_tests.inc
//
//  Registered tests of test_worldd_session: party, raid and squad chat (social, group chat and group loot).  What a player types for his group is read by
//  the people it is meant for: the party for 18 and 25, a raid member's own squad for 18 and 25, the whole raid for 22; the shouts (19, 26, 23) reach the same
//  people when the group's settings let the sender shout, and a refused line is one system line to the sender and nothing else.  The party's shout setting
//  (ServerSetPartyEnableMemberShouts) is held in the group and every member is sent the group's real settings.  A client cannot send a line only the server
//  sends (the info, the leader and the roll categories).  The helpers of the party and raid tests (session_party_tests.inc, session_raid_tests.inc) are reused.
// ============================================================================

namespace {

/// What a player was given from chain `from` on: "<category> <from>: <text>" of each chat line, in order, joined by "; " (empty: no chat line).
static std::string gc_heard(PartyWorld& w, size_t who, size_t from) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    std::string out;
    for (const ChatLine& line : chat_lines_in(w[who].got, pc_cls, from)) {
        if (!out.empty()) out += "; ";
        out += std::to_string(line.category) + " " + line.from + ": " + line.message;
        if (!line.decoration.empty() || line.gm || line.has_item) out += " (decorated)";
    }
    return out;
}

/// The chains of every player of the world so far: the marks to read "what came after" from.
struct GcMarks {
    std::vector<size_t> at;
    explicit GcMarks(const PartyWorld& w) {
        for (const auto& pl : w.p) at.push_back(pl.got.size());
    }
};

/// What player `who` was given since `marks`.
static std::string gc_since(PartyWorld& w, size_t who, const GcMarks& marks) { return gc_heard(w, who, marks.at[who]); }

/// Player `who` types `text` in chat `category` and the world settles.
static void gc_say(PartyWorld& w, size_t who, const std::string& text, uint64_t category) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    w.client_sends(w[who], {w[who].client.actor(w[who].s->channel_of(bs::Role::PlayerController), chat_call(pc_cls, text, category), true)});
    w.settle();
}

/// ServerSetPartyEnableMemberShouts from player `who`.
static bool gc_set_party_shouts(PartyWorld& w, size_t who, bool on, bool settle = true) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerSetPartyEnableMemberShouts");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "bEnableMemberShouts", repl::Value::boolean(on))) return false;
    const bool sent = party_send(w, who, "ServerSetPartyEnableMemberShouts", params);
    if (settle) w.settle();
    return sent;
}

/// What a refusal says to the sender, as the one line it is.
static std::string gc_refusal(const std::string& text) { return "124 Server: " + text; }

/// The settings updates and the frames a player was given since `marks`: how many of each, and what the last said about the party's member shouts.
struct GcSettingsSeen {
    size_t updates = 0, frames = 0;
    bool   update_party_shouts = true, frame_party_shouts = true;
    uint64_t update_privilege = 99, frame_privilege = 99;
    bool   update_squad_shouts = true;
};
static GcSettingsSeen gc_settings_since(PartyWorld& w, size_t who, const GcMarks& marks) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    GcSettingsSeen seen;
    for (const PartySettingsFrame& s : party_settings_in(w[who].got, pc_cls, marks.at[who])) {
        ++seen.updates;
        seen.update_party_shouts = s.party_member_shouts;
        seen.update_privilege = s.raid_shout_privilege;
        seen.update_squad_shouts = s.squad_member_shouts;
    }
    for (const RaidFrame& f : raid_frames_in(w[who].got, pc_cls, marks.at[who])) {
        ++seen.frames;
        seen.frame_party_shouts = f.party_member_shouts;
        seen.frame_privilege = f.shout_privilege;
    }
    return seen;
}

/// The test names the text it expects; false (with the sentence in *why) when the players named read something else.
static bool gc_all_hear(PartyWorld& w, const std::vector<size_t>& readers, const std::vector<size_t>& silent, const GcMarks& marks, const std::string& expected, std::string* why) {
    for (const size_t i : readers) {
        const std::string got = gc_since(w, i, marks);
        if (got != expected) {
            *why = "p" + std::to_string(i + 1) + " read \"" + got + "\", not \"" + expected + "\"";
            return false;
        }
    }
    for (const size_t i : silent) {
        const std::string got = gc_since(w, i, marks);
        if (!got.empty()) {
            *why = "p" + std::to_string(i + 1) + " read \"" + got + "\", and should have read nothing";
            return false;
        }
    }
    return true;
}

}  // namespace

// -------------------------------------------------------------------------------------------------------------------------------
//  party lines
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_chat_party_line_reaches_the_party() {
    std::printf("a party member's line is read by the whole party, once by the sender, and by nobody standing beside them\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 4), "four players enter the world, all at the same place");
    if (!w[0].s || !w[3].s) return;
    CHECK(party_three(w, 0, 1, 2, pc_cls), "p1 leads a party of p1, p2 and p3; p4 stands beside them in no party");
    std::string why;
    GcMarks marks(w);
    gc_say(w, 2, "hello party", 18);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "18 p3: hello party", &why), ("the third member's line (18): " + why).c_str());
    {   // the line the others read is the recorded shape: category 18, From the sender, an empty Decoration, no GM mark, no item
        const auto lines = chat_lines_in(w[0].got, pc_cls, marks.at[0]);
        CHECK(lines.size() == 1 && line_is(lines[0], "hello party", "p3", 18, &why), ("the leader's copy has the sender's name, category 18 and nothing else set: " + why).c_str());
    }
    marks = GcMarks(w);
    gc_say(w, 0, "from the leader", 18);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "18 p1: from the leader", &why), ("the leader's line stays category 18, not a leader's category: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 1, "squad say in a party", 25);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "25 p2: squad say in a party", &why), ("category 25 in a party reaches the party and keeps its number: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 3, "the outsider", 18);
    CHECK(gc_all_hear(w, {3}, {0, 1, 2}, marks, "124 Server: You are not in a party.", &why), ("the player beside the party has no party to say it to: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_chat_party_line_reaches_the_party);

static void test_group_chat_party_line_keeps_item_links() {
    std::printf("an item link in a party line goes through unparsed, as in a /say\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 2) && party_pair(w, 0, 1, pc_cls), "p1 and p2 form a party");
    if (!w[0].s || !w[1].s) return;
    const std::string link =
        "<a id=\"Item\" style=\"Item_Epic\" metaType=\"ItemLink\" metaGUID=\"6064633023086460928\" metaItemQuality=\"51\" "
        "metaEnchantLevel=\"6\" metaTemperingPercent=\"0\" metaDurability=\"22\">[Dustbound Ring +6]</> ";
    GcMarks marks(w);
    gc_say(w, 0, link, 18);
    const auto lines = chat_lines_in(w[1].got, pc_cls, marks.at[1]);
    CHECK(lines.size() == 1 && lines[0].message == link && lines[0].category == 18 && lines[0].from == "p1", "p2 reads the linked line as it was typed, category 18, from p1");
    CHECK(chat_lines_in(w[0].got, pc_cls, marks.at[0]).size() == 1, "and p1 reads it once");
}

AOC_REGISTER_TEST(test_group_chat_party_line_keeps_item_links);

// -------------------------------------------------------------------------------------------------------------------------------
//  raid and squad lines
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_chat_raid_squads() {
    std::printf("in a raid of two squads /p stays in the squad and /raid reaches both\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 5), "five players enter the world");
    if (!w[0].s || !w[4].s) return;
    CHECK(form_raid(w, 4, pc_cls), "p1 leads a raid of p1 to p4 in squad 1; p5 stands beside them in no group");
    CHECK(raid_move(w, 0, "p3", 2), "p1 moves p3 to squad 2");
    w.settle();
    CHECK(raid_move(w, 0, "p4", 2), "and p4");
    w.settle();
    std::string why;
    GcMarks marks(w);
    gc_say(w, 1, "party channel, squad 1", 18);
    CHECK(gc_all_hear(w, {0, 1}, {2, 3, 4}, marks, "18 p2: party channel, squad 1", &why), ("p2's /p reaches his squad 1 and nobody else: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 2, "squad say, squad 2", 25);
    CHECK(gc_all_hear(w, {2, 3}, {0, 1, 4}, marks, "25 p3: squad say, squad 2", &why), ("p3's /sq reaches squad 2 and nobody else: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 1, "to the raid", 22);
    CHECK(gc_all_hear(w, {0, 1, 2, 3}, {4}, marks, "22 p2: to the raid", &why), ("p2's /raid reaches both squads, and not the player outside: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 0, "from the raid leader", 18);
    CHECK(gc_all_hear(w, {0, 1}, {2, 3, 4}, marks, "18 p1: from the raid leader", &why), ("the raid leader's /p is his own squad's too: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 3, "from the other squad", 18);
    CHECK(gc_all_hear(w, {2, 3}, {0, 1, 4}, marks, "18 p4: from the other squad", &why), ("p4's /p reaches squad 2 only: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 4, "outside the raid", 22);
    CHECK(gc_all_hear(w, {4}, {0, 1, 2, 3}, marks, "124 Server: You are not in a raid.", &why), ("a player outside the raid cannot /raid: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_chat_raid_squads);

static void test_group_chat_raid_line_in_a_party_is_refused() {
    std::printf("22 and 23 in a party, with no group at all, and 18, 19, 25 and 26 with no group: one system line each, no echo, nobody else reads anything\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3), "three players enter the world");
    if (!w[0].s || !w[2].s) return;
    CHECK(party_pair(w, 0, 1, pc_cls), "p1 and p2 form a party; p3 is in none");
    std::string why;
    for (const uint64_t category : {22, 23}) {
        GcMarks marks(w);
        gc_say(w, 1, "raid line", category);
        CHECK(gc_all_hear(w, {1}, {0, 2}, marks, gc_refusal("You are not in a raid."), &why), ("category " + std::to_string(category) + " in a party: " + why).c_str());
        marks = GcMarks(w);
        gc_say(w, 2, "raid line", category);
        CHECK(gc_all_hear(w, {2}, {0, 1}, marks, gc_refusal("You are not in a raid."), &why), ("category " + std::to_string(category) + " with no group: " + why).c_str());
    }
    for (const uint64_t category : {18, 19, 25, 26}) {
        GcMarks marks(w);
        gc_say(w, 2, "party line", category);
        CHECK(gc_all_hear(w, {2}, {0, 1}, marks, gc_refusal("You are not in a party."), &why), ("category " + std::to_string(category) + " with no group: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_chat_raid_line_in_a_party_is_refused);

// -------------------------------------------------------------------------------------------------------------------------------
//  the server's own categories
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_chat_faked_categories_are_refused() {
    std::printf("a client that sends an info, a leader or a roll category is refused and logged: nobody reads it, the sender neither\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 4), "four players enter the world");
    if (!w[0].s || !w[3].s) return;
    CHECK(party_three(w, 0, 1, 2, pc_cls), "p1 leads a party of three; p4 is in no group");
    std::string why;
    for (const uint64_t category : {16, 17, 20, 21, 24, 122}) {
        GcMarks marks(w);
        gc_say(w, 0, "faked " + std::to_string(category), category);
        CHECK(gc_all_hear(w, {}, {0, 1, 2, 3}, marks, "", &why), ("the party leader's line in category " + std::to_string(category) + " reaches nobody, himself included: " + why).c_str());
        marks = GcMarks(w);
        gc_say(w, 3, "faked " + std::to_string(category), category);
        CHECK(gc_all_hear(w, {}, {0, 1, 2, 3}, marks, "", &why), ("a groupless player's line in category " + std::to_string(category) + " reaches nobody either: " + why).c_str());
    }
    spdlog::default_logger()->flush();
    CHECK(g_log.str().find("only the server sends") != std::string::npos, "the refusals are logged");
    GcMarks marks(w);
    gc_say(w, 0, "still works", 18);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "18 p1: still works", &why), ("and the party's own line still works after them: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_chat_faked_categories_are_refused);

static void test_group_chat_existing_rules_stay() {
    std::printf("512 characters, no blank line and /surrenderwar first: a group line obeys the rules of every other line\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && party_pair(w, 0, 1, pc_cls), "p1 and p2 form a party; p3 stands beside them");
    if (!w[0].s || !w[2].s) return;
    std::string why;
    GcMarks marks(w);
    gc_say(w, 0, "", 18);
    gc_say(w, 0, "   \t ", 18);
    gc_say(w, 0, std::string(513, 'x'), 18);
    CHECK(gc_all_hear(w, {}, {0, 1, 2}, marks, "", &why), ("an empty line, a blank line and a line of 513 characters reach nobody: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 0, std::string(512, 'x'), 18);
    CHECK(chat_lines_in(w[1].got, pc_cls, marks.at[1]).size() == 1 && chat_lines_in(w[0].got, pc_cls, marks.at[0]).size() == 1 && chat_lines_in(w[2].got, pc_cls, marks.at[2]).empty(),
          "a line of 512 characters (the limit) reaches the party");
    marks = GcMarks(w);
    gc_say(w, 0, "/surrenderwar", 18);
    const auto own = chat_lines_in(w[0].got, pc_cls, marks.at[0]);
    CHECK(own.size() == 1 && own[0].category == 124 && own[0].from == "Server", "/surrenderwar typed in party chat is the war command's, which answers its sender with a system line");
    CHECK(gc_since(w, 1, marks).empty() && gc_since(w, 2, marks).empty(), "and the party does not read the command");
}

AOC_REGISTER_TEST(test_group_chat_existing_rules_stay);

// -------------------------------------------------------------------------------------------------------------------------------
//  the shouts and their settings
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_chat_party_shout_setting() {
    std::printf("the party's member shouts: on for a new party, the leader's to change, held by the group, reaching every member, and kept at a leader change\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 4), "four players enter the world");
    if (!w[0].s || !w[3].s) return;
    GcMarks first(w);
    CHECK(party_pair(w, 0, 1, pc_cls), "p1 and p2 form a party");
    {
        const GcSettingsSeen seen = gc_settings_since(w, 1, first);
        CHECK(seen.updates == 1 && seen.update_party_shouts && seen.frames >= 1 && seen.frame_party_shouts, "a new party starts with the member shouts on, in the settings update and in the frame");
    }
    {
        const size_t before = w[2].got.size();
        CHECK(party_invite(w, 0, "p3"), "p1 invites p3");
        w.settle();
        const auto requests = party_requests_in(w[2].got, pc_cls, before);
        CHECK(requests.size() == 1 && party_accept(w, 2, requests[0].group_guid, requests[0].inviter), "p3 accepts");
        w.settle();
    }
    std::string why;
    GcMarks marks(w);
    gc_say(w, 1, "member shout, on", 19);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "19 p2: member shout, on", &why), ("a member shouts to the party while the setting is on: " + why).c_str());
    marks = GcMarks(w);
    CHECK(gc_set_party_shouts(w, 1, false), "p2, a member, tries to turn the member shouts off");
    {
        const GcSettingsSeen asker = gc_settings_since(w, 1, marks);
        CHECK(asker.updates == 1 && asker.update_party_shouts && asker.update_squad_shouts && asker.frames == 0 && gc_since(w, 1, marks).empty(),
              "the asker is sent the group's real settings again (member shouts still on), so that his box flips back, and no frame");
        for (const size_t i : {size_t{0}, size_t{2}, size_t{3}}) {
            const GcSettingsSeen seen = gc_settings_since(w, i, marks);
            CHECK(seen.updates == 0 && seen.frames == 0 && gc_since(w, i, marks).empty(), ("nothing changes and p" + std::to_string(i + 1) + " is told nothing: only the leader may").c_str());
        }
    }
    gc_say(w, 1, "still on", 26);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "26 p2: still on", &why), ("and the member's shout still reaches the party: " + why).c_str());
    spdlog::default_logger()->flush();
    CHECK(g_log.str().find("a party shout setting while it is not the leader is refused") != std::string::npos, "the refusal is logged");

    marks = GcMarks(w);
    CHECK(gc_set_party_shouts(w, 0, false), "p1, the leader, turns the member shouts off");
    for (const size_t i : {size_t{0}, size_t{1}, size_t{2}}) {
        const GcSettingsSeen seen = gc_settings_since(w, i, marks);
        CHECK(seen.updates == 1 && !seen.update_party_shouts && seen.update_privilege == 2, ("p" + std::to_string(i + 1) + " is sent one settings update with the member shouts off and the raid privilege the group holds").c_str());
        CHECK(seen.frames == 1 && !seen.frame_party_shouts, ("p" + std::to_string(i + 1) + " is sent one frame that says the same").c_str());
        const auto party_frames = party_frames_in(w[i].got, pc_cls, marks.at[i]);
        CHECK(!seen.update_squad_shouts && party_frames.size() == 1 && !party_frames[0].member_shouts,
              ("in a party the squad's member shouts say what the party's setting says, in the update and in the frame: p" + std::to_string(i + 1)).c_str());
    }
    CHECK(gc_settings_since(w, 3, marks).updates == 0 && gc_since(w, 3, marks).empty(), "the player in no party is told nothing");
    marks = GcMarks(w);
    gc_say(w, 1, "refused", 19);
    CHECK(gc_all_hear(w, {1}, {0, 2, 3}, marks, gc_refusal("Only the party leader may shout in this party."), &why), ("a member's shout (19) is refused to him alone: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 2, "refused too", 26);
    CHECK(gc_all_hear(w, {2}, {0, 1, 3}, marks, gc_refusal("Only the party leader may shout in this party."), &why), ("and his squad shout (26): " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 1, "a plain line is no shout", 18);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "18 p2: a plain line is no shout", &why), ("a plain party line is no shout: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 0, "the leader shouts", 19);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "19 p1: the leader shouts", &why), ("the leader still shouts: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 0, "the leader squad-shouts", 26);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "26 p1: the leader squad-shouts", &why), ("and squad-shouts (26): " + why).c_str());

    // the setting is the group's: a leader change keeps it, and the new leader is sent the real value
    marks = GcMarks(w);
    CHECK(party_promote(w, 0, "p2"), "p1 makes p2 the leader");
    w.settle();
    for (const size_t i : {size_t{0}, size_t{1}, size_t{2}}) {
        const GcSettingsSeen seen = gc_settings_since(w, i, marks);
        CHECK(seen.updates == 1 && !seen.update_party_shouts && seen.frames == 1 && !seen.frame_party_shouts,
              ("p" + std::to_string(i + 1) + "'s settings update after the leader change still says the member shouts are off").c_str());
    }
    marks = GcMarks(w);
    gc_say(w, 0, "no longer the leader", 19);
    CHECK(gc_all_hear(w, {0}, {1, 2, 3}, marks, gc_refusal("Only the party leader may shout in this party."), &why), ("p1, now a member, is refused: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 1, "the new leader", 19);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "19 p2: the new leader", &why), ("p2, the new leader, shouts: " + why).c_str());
    marks = GcMarks(w);
    CHECK(gc_set_party_shouts(w, 0, true), "p1, no longer the leader, tries to turn them on");
    CHECK(gc_settings_since(w, 0, marks).updates == 1 && !gc_settings_since(w, 0, marks).update_party_shouts && gc_settings_since(w, 1, marks).updates == 0 &&
              gc_settings_since(w, 2, marks).updates == 0,
          "nothing changes: p1 is sent the real settings (still off) and nobody else anything");
    marks = GcMarks(w);
    CHECK(gc_set_party_shouts(w, 1, true), "p2, the new leader, turns them on");
    CHECK(gc_settings_since(w, 0, marks).updates == 1 && gc_settings_since(w, 0, marks).update_party_shouts && gc_settings_since(w, 0, marks).update_squad_shouts &&
              gc_settings_since(w, 2, marks).updates == 1,
          "every member is sent the new setting, the squad's with it");
    marks = GcMarks(w);
    gc_say(w, 2, "everybody shouts", 19);
    CHECK(gc_all_hear(w, {0, 1, 2}, {3}, marks, "19 p3: everybody shouts", &why), ("a member shouts again: " + why).c_str());
    marks = GcMarks(w);
    CHECK(gc_set_party_shouts(w, 3, false), "p4, in no party, sends the setting");
    CHECK(gc_since(w, 3, marks).empty() && gc_settings_since(w, 3, marks).updates == 0 && gc_settings_since(w, 0, marks).updates == 0, "and changes nothing for anybody, and gets nothing back");
}

AOC_REGISTER_TEST(test_group_chat_party_shout_setting);

static void test_group_chat_raid_shouts() {
    std::printf("raid shouts: the squads' member shouts, the raid's privilege 0, 1, 2 and one the game does not know, and the raid leader changing\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 5), "five players enter the world");
    if (!w[0].s || !w[4].s) return;
    CHECK(form_raid(w, 4, pc_cls), "p1 leads a raid of p1 to p4; p5 is in no group");
    CHECK(raid_move(w, 0, "p3", 2), "p3 moves to squad 2");
    w.settle();
    CHECK(raid_move(w, 0, "p4", 2), "and p4");
    w.settle();
    CHECK(raid_set_squad_leader(w, 0, "p3"), "p1 makes p3 the leader of squad 2");
    w.settle();
    std::string why;
    GcMarks marks(w);
    gc_say(w, 1, "squad shout, on", 26);
    CHECK(gc_all_hear(w, {0, 1}, {2, 3, 4}, marks, "26 p2: squad shout, on", &why), ("a squad member's shout (26) reaches his own squad while its member shouts are on: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 3, "party shout from squad 2", 19);
    CHECK(gc_all_hear(w, {2, 3}, {0, 1, 4}, marks, "19 p4: party shout from squad 2", &why), ("19 in a raid is the squad's too: " + why).c_str());
    marks = GcMarks(w);
    CHECK(raid_set_squad_shouts(w, 0, false), "p1, the raid leader, turns squad 1's member shouts off");
    w.settle();
    marks = GcMarks(w);
    gc_say(w, 1, "squad shout, off", 26);
    CHECK(gc_all_hear(w, {1}, {0, 2, 3, 4}, marks, gc_refusal("Only the squad leader may shout in this squad."), &why), ("a member of squad 1 is refused: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 0, "the raid leader squad-shouts", 26);
    CHECK(gc_all_hear(w, {0, 1}, {2, 3, 4}, marks, "26 p1: the raid leader squad-shouts", &why), ("the raid leader still shouts to his squad: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 3, "squad 2 is on", 26);
    CHECK(gc_all_hear(w, {2, 3}, {0, 1, 4}, marks, "26 p4: squad 2 is on", &why), ("squad 2's member shouts are its own setting: " + why).c_str());
    marks = GcMarks(w);
    CHECK(raid_set_squad_shouts(w, 2, false), "p3, the leader of squad 2, turns its member shouts off");
    w.settle();
    marks = GcMarks(w);
    gc_say(w, 3, "squad 2 is off", 19);
    CHECK(gc_all_hear(w, {3}, {0, 1, 2, 4}, marks, gc_refusal("Only the squad leader may shout in this squad."), &why), ("a member of squad 2 is refused: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 2, "the squad leader shouts", 19);
    CHECK(gc_all_hear(w, {2, 3}, {0, 1, 4}, marks, "19 p3: the squad leader shouts", &why), ("the squad leader shouts whatever the setting: " + why).c_str());

    // the raid's shout: privilege 2 is the default
    marks = GcMarks(w);
    gc_say(w, 0, "raid shout", 23);
    CHECK(gc_all_hear(w, {0, 1, 2, 3}, {4}, marks, "23 p1: raid shout", &why), ("privilege 2: the raid leader's 23 reaches the whole raid: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 2, "squad leader raid shout", 23);
    CHECK(gc_all_hear(w, {2}, {0, 1, 3, 4}, marks, gc_refusal("Only the raid leader may shout in this raid."), &why), ("privilege 2: a squad leader is refused: " + why).c_str());
    CHECK(raid_set_shout_privilege(w, 0, 1), "p1 sets the raid's privilege to 1 (squad leaders)");
    w.settle();
    marks = GcMarks(w);
    gc_say(w, 2, "squad leader raid shout", 23);
    CHECK(gc_all_hear(w, {0, 1, 2, 3}, {4}, marks, "23 p3: squad leader raid shout", &why), ("privilege 1: a squad leader's 23 reaches the whole raid: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 3, "member raid shout", 23);
    CHECK(gc_all_hear(w, {3}, {0, 1, 2, 4}, marks, gc_refusal("Only the raid leader and the squad leaders may shout in this raid."), &why), ("privilege 1: a member is refused: " + why).c_str());
    CHECK(raid_set_shout_privilege(w, 0, 0), "p1 sets the raid's privilege to 0 (everybody)");
    w.settle();
    marks = GcMarks(w);
    gc_say(w, 3, "member raid shout", 23);
    CHECK(gc_all_hear(w, {0, 1, 2, 3}, {4}, marks, "23 p4: member raid shout", &why), ("privilege 0: a member's 23 reaches the whole raid: " + why).c_str());
    CHECK(raid_set_shout_privilege(w, 0, 3), "p1 sets a privilege the game does not know (3)");
    w.settle();
    marks = GcMarks(w);
    gc_say(w, 2, "unknown privilege", 23);
    CHECK(gc_all_hear(w, {2}, {0, 1, 3, 4}, marks, gc_refusal("Only the raid leader may shout in this raid."), &why), ("an unknown privilege counts as 2: a squad leader is refused: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 0, "unknown privilege, leader", 23);
    CHECK(gc_all_hear(w, {0, 1, 2, 3}, {4}, marks, "23 p1: unknown privilege, leader", &why), ("and the raid leader shouts: " + why).c_str());
    CHECK(raid_set_shout_privilege(w, 0, 2), "p1 sets privilege 2 again");
    w.settle();
    marks = GcMarks(w);
    CHECK(party_promote(w, 0, "p2"), "p1 makes p2 the raid leader");
    w.settle();
    marks = GcMarks(w);
    gc_say(w, 0, "the old leader", 23);
    CHECK(gc_all_hear(w, {0}, {1, 2, 3, 4}, marks, gc_refusal("Only the raid leader may shout in this raid."), &why), ("after the change p1's 23 is refused: " + why).c_str());
    marks = GcMarks(w);
    gc_say(w, 1, "the new leader", 23);
    CHECK(gc_all_hear(w, {0, 1, 2, 3}, {4}, marks, "23 p2: the new leader", &why), ("and the new raid leader's reaches the whole raid: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_chat_raid_shouts);

static void test_group_chat_settings_carry_the_groups_values() {
    std::printf("ClientUpdateGroupSettings carries the group's raid privilege and each member's own squad's shouts, not fixed values\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 4), "four players enter the world");
    if (!w[0].s || !w[3].s) return;
    CHECK(form_raid(w, 4, pc_cls), "p1 leads a raid of p1 to p4");
    CHECK(raid_move(w, 0, "p3", 2) && (w.settle(), raid_move(w, 0, "p4", 2)), "p3 and p4 move to squad 2");
    w.settle();
    CHECK(raid_set_shout_privilege(w, 0, 1), "p1 sets the raid's privilege to 1");
    w.settle();
    CHECK(raid_set_squad_leader(w, 0, "p3"), "p1 makes p3 the leader of squad 2");
    w.settle();
    CHECK(raid_set_squad_shouts(w, 2, false), "p3 turns squad 2's member shouts off");
    w.settle();
    GcMarks marks(w);
    CHECK(gc_set_party_shouts(w, 0, false), "p1 turns the party's member shouts off while the group is a raid (the party's setting is the group's, kept for when it is a party again)");
    for (const size_t i : {size_t{0}, size_t{1}, size_t{2}, size_t{3}}) {
        const GcSettingsSeen seen = gc_settings_since(w, i, marks);
        const bool squad_two = i >= 2;
        CHECK(seen.updates == 1 && !seen.update_party_shouts && seen.update_privilege == 1 && seen.update_squad_shouts == !squad_two,
              ("p" + std::to_string(i + 1) + " is sent the party's shouts off, the raid's privilege 1 and his own squad's shouts " + (squad_two ? "off" : "on")).c_str());
        CHECK(seen.frames == 1 && !seen.frame_party_shouts && seen.frame_privilege == 1, ("and the frame he is sent says the same: p" + std::to_string(i + 1)).c_str());
    }
}

AOC_REGISTER_TEST(test_group_chat_settings_carry_the_groups_values);

static void test_group_chat_party_setting_survives_a_raid() {
    std::printf("a party made a raid and back keeps its member shouts setting; the raid's own settings are reset as before\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3), "three players enter the world");
    if (!w[0].s || !w[2].s) return;
    CHECK(party_three(w, 0, 1, 2, pc_cls), "p1 leads a party of three");
    CHECK(gc_set_party_shouts(w, 0, false), "p1 turns the party's member shouts off");
    std::string why;
    CHECK(raid_convert(w, 0), "p1 converts the party to a raid");
    w.settle();
    CHECK(last_raid_frame(w[0].got, pc_cls).shout_privilege == 2 && !last_raid_frame(w[0].got, pc_cls).party_member_shouts, "the raid's privilege is the reset 2, and the frame still says the party's shouts are off");
    GcMarks marks(w);
    gc_say(w, 1, "in the raid, squad shouts are on", 19);
    CHECK(gc_all_hear(w, {0, 1, 2}, {}, marks, "19 p2: in the raid, squad shouts are on", &why), ("in the raid the squad's setting decides, not the party's: " + why).c_str());
    CHECK(raid_set_shout_privilege(w, 0, 0), "p1 sets the raid's privilege to 0");
    w.settle();
    CHECK(raid_convert_back(w, 0), "p1 converts the raid back to a party");
    w.settle();
    CHECK(last_raid_frame(w[0].got, pc_cls).group_type == 0 && last_raid_frame(w[0].got, pc_cls).shout_privilege == 2, "the group is a party again and the raid's privilege is reset to 2");
    CHECK(!last_raid_frame(w[2].got, pc_cls).party_member_shouts, "the party's member shouts are still off");
    marks = GcMarks(w);
    gc_say(w, 1, "a party member again", 19);
    CHECK(gc_all_hear(w, {1}, {0, 2}, marks, gc_refusal("Only the party leader may shout in this party."), &why), ("and a member's shout is refused as before the raid: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_chat_party_setting_survives_a_raid);

// -------------------------------------------------------------------------------------------------------------------------------
//  a budget, a full queue, and a member who goes
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_chat_budget() {
    std::printf("group lines have a request budget: a fast typist never meets it, a flood is cut and the budget comes back with time\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 2) && party_pair(w, 0, 1, pc_cls), "p1 and p2 form a party");
    if (!w[0].s || !w[1].s) return;
    GcMarks marks(w);
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const uint32_t pc_ch = w[0].s->channel_of(bs::Role::PlayerController);
    // twelve lines in one tick: no step in between, so no budget is earned back
    for (int i = 0; i < 12; ++i) {
        w.client_sends(w[0], {w[0].client.actor(pc_ch, chat_call(pc, "line " + std::to_string(i + 1), 18), true)});
    }
    w.settle();
    const auto heard = chat_lines_in(w[1].got, pc_cls, marks.at[1]);
    CHECK(heard.size() == 10, ("the first ten of twelve lines at once reach p2, the other two are dropped: " + std::to_string(heard.size()) + " arrived").c_str());
    bool in_order = !heard.empty();
    for (size_t i = 0; i < heard.size(); ++i) in_order = in_order && heard[i].message == "line " + std::to_string(i + 1);
    CHECK(in_order, "and they arrive in the order typed");
    CHECK(chat_lines_in(w[0].got, pc_cls, marks.at[0]).size() == 10, "p1 reads his own ten once each");
    spdlog::default_logger()->flush();
    CHECK(g_log.str().find("comes faster than its budget allows") != std::string::npos, "the drop is logged");
    for (int i = 0; i < 20; ++i) w.step();   // 400 ms: one more line's worth of budget
    marks = GcMarks(w);
    gc_say(w, 0, "after a pause", 18);
    std::string why;
    CHECK(gc_all_hear(w, {0, 1}, {}, marks, "18 p1: after a pause", &why), ("a line after a pause is read again: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_chat_budget);

static void test_group_chat_a_full_queue_stops_nobody_else() {
    std::printf("a member whose reply queue is full misses the line and the others read it\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3), "three players enter the world");
    if (!w[0].s || !w[2].s) return;
    CHECK(party_three(w, 0, 1, 2, pc_cls), "p1 leads a party of p1, p2 and p3");
    // p2 tells himself more lines than his queue holds (two copies each), and his client acknowledges nothing in between
    const uint32_t p2_ch = w[1].s->channel_of(bs::Role::PlayerController);
    for (int i = 0; i < 240; ++i) {
        w.client_sends(w[1], {w[1].client.actor(p2_ch, chat_call(pc_cls, "to myself " + std::to_string(i), 45, "p2"), true)});
    }
    CHECK(w[1].s->replies_pending() >= 60, ("p2's reply queue is full: " + std::to_string(w[1].s->replies_pending()) + " steps wait").c_str());
    const size_t dropped_before = w[1].s->chat_lines_dropped();
    GcMarks marks(w);
    const uint32_t leader_ch = w[0].s->channel_of(bs::Role::PlayerController);
    w.client_sends(w[0], {w[0].client.actor(leader_ch, chat_call(pc_cls, "can you hear me", 18), true)});
    CHECK(w[1].s->chat_lines_dropped() == dropped_before + 1, "p2's session dropped the line and counted it");
    w.settle();
    CHECK(gc_since(w, 2, marks) == "18 p1: can you hear me", ("p3 reads the line whatever p2's queue holds: " + gc_since(w, 2, marks)).c_str());
    CHECK(gc_since(w, 0, marks) == "18 p1: can you hear me", "and so does p1");
    CHECK(gc_since(w, 1, marks).find("can you hear me") == std::string::npos, "p2 never read it");
}

AOC_REGISTER_TEST(test_group_chat_a_full_queue_stops_nobody_else);

static void test_group_chat_membership_is_read_when_the_line_is_handled() {
    std::printf("a member kicked, or logged out, in the same tick as the line does not read it, and nothing crashes\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 4), "four players enter the world");
    if (!w[0].s || !w[3].s) return;
    CHECK(party_three(w, 0, 1, 2, pc_cls), "p1 leads a party of p1, p2 and p3");
    std::string why;
    GcMarks marks(w);
    // the kick and the line arrive in one tick, the kick first
    CHECK(party_kick(w, 0, "p3"), "p1 kicks p3 ...");
    const uint32_t pc_ch = w[0].s->channel_of(bs::Role::PlayerController);
    w.client_sends(w[0], {w[0].client.actor(pc_ch, chat_call(pc_cls, "after the kick", 18), true)});
    w.settle();
    CHECK(gc_all_hear(w, {0, 1}, {3}, marks, "18 p1: after the kick", &why), ("... and types in the same tick: p3 is no longer read to: " + why).c_str());
    const std::string kicked_heard = gc_since(w, 2, marks);
    CHECK(kicked_heard.find("after the kick") == std::string::npos, "p3 did not read it");
    marks = GcMarks(w);
    gc_say(w, 2, "from the kicked", 18);
    CHECK(gc_all_hear(w, {2}, {0, 1, 3}, marks, gc_refusal("You are not in a party."), &why), ("the kicked player's own line finds no party: " + why).c_str());
    // a logout, then a line
    marks = GcMarks(w);
    w[1].s->finish("the player logged out");
    gc_say(w, 0, "alone now", 18);
    CHECK(w[1].s->in_party() == false && w[0].s->in_party() == false, "the party is gone: the last member is in no group");
    CHECK(gc_since(w, 0, marks) == gc_refusal("You are not in a party."), ("so the leader's line finds no party: " + gc_since(w, 0, marks)).c_str());
    // the sessions that end in the same tick as a raid line
    PartyWorld raid_world;
    CHECK(party_enter(raid_world, 4) && form_raid(raid_world, 4, pc_cls), "a raid of four forms");
    if (!raid_world[0].s || !raid_world[3].s) return;
    GcMarks raid_marks(raid_world);
    const uint32_t ch = raid_world[0].s->channel_of(bs::Role::PlayerController);
    raid_world[2].s->finish("the player logged out");
    raid_world[3].s->finish("the player logged out");
    raid_world.client_sends(raid_world[0], {raid_world[0].client.actor(ch, chat_call(pc_cls, "two went", 22), true)});
    raid_world.settle();
    CHECK(gc_all_hear(raid_world, {0, 1}, {}, raid_marks, "22 p1: two went", &why), ("the two who remain read the raid line: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_chat_membership_is_read_when_the_line_is_handled);

// -------------------------------------------------------------------------------------------------------------------------------
//  the party's shout setting has a budget
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_chat_party_shout_setting_budget() {
    std::printf("the party's shout setting has a request budget: four calls at once, then two a second; a member's refused calls are answered within it too\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && party_three(w, 0, 1, 2, pc_cls), "p1 leads a party of three");
    if (!w[0].s || !w[2].s) return;
    // the leader flips the setting five times in one tick: the first four count (off, on, off, on), the fifth is dropped without a word
    GcMarks marks(w);
    for (int i = 0; i < 5; ++i) CHECK(gc_set_party_shouts(w, 0, i % 2 == 1, /*settle=*/false), "p1 sends the setting");
    w.settle();
    const GcSettingsSeen member = gc_settings_since(w, 1, marks);
    CHECK(member.updates == 4 && member.frames == 4 && member.update_party_shouts && member.frame_party_shouts,
          ("p2 is sent the four that counted and ends with the member shouts on: " + std::to_string(member.updates) + " update(s), " + std::to_string(member.frames) + " frame(s)").c_str());
    spdlog::default_logger()->flush();
    CHECK(g_log.str().find("a party shout setting comes faster than its budget allows") != std::string::npos, "the drop is logged");
    // time brings the budget back
    for (int i = 0; i < 60; ++i) w.step();   // 1.2 s: two more calls
    marks = GcMarks(w);
    CHECK(gc_set_party_shouts(w, 0, false), "p1 turns them off after a pause");
    CHECK(gc_settings_since(w, 1, marks).updates == 1 && !gc_settings_since(w, 1, marks).update_party_shouts, "and it counts");
    // a member who is refused six times in one tick is answered four times, and nobody else is told a thing
    marks = GcMarks(w);
    for (int i = 0; i < 6; ++i) CHECK(gc_set_party_shouts(w, 2, true, /*settle=*/false), "p3, a member, sends the setting");
    w.settle();
    CHECK(gc_settings_since(w, 2, marks).updates == 4 && !gc_settings_since(w, 2, marks).update_party_shouts, "p3 is sent the real settings four times and the other two calls get no answer");
    CHECK(gc_settings_since(w, 0, marks).updates == 0 && gc_settings_since(w, 1, marks).updates == 0, "nobody else is sent anything");
}

AOC_REGISTER_TEST(test_group_chat_party_shout_setting_budget);

// -------------------------------------------------------------------------------------------------------------------------------
//  guild chat carries no other channel's line
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_chat_guild_chat_cannot_carry_a_fake() {
    std::printf("a guild message in the category of a party, a raid, a squad, an info or roll line or the server's own reaches nobody; the guild's own categories still do\n");
    TestGuildSink sink;
    PartyWorld w;
    w.fx.world->set_position_sink(&sink);
    const std::string guild_id = test_guild_id(61), guild_name = test_guild_name(18);
    svc::Character cyb = party_record("cyb", {0xfd11, 0, 0, 1});
    svc::Character dee = party_record("dee", {0xfd12, 0, 0, 2});
    cyb = guild_record("cyb", {0xfd11, 0, 0, 1}, guild_id, guild_name, 0, {{&cyb, 0}, {&dee, 2}});
    dee = guild_record("dee", {0xfd12, 0, 0, 2}, guild_id, guild_name, 2, {{&cyb, 0}, {&dee, 2}});
    CHECK(w.enter(0, cyb, identity()) && w.enter(1, dee, identity()), "a guild leader and a member enter the world");
    if (!w[0].s || !w[1].s) return;
    std::string why;
    for (const uint64_t category : {16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 122, 124}) {
        GcMarks marks(w);
        CHECK(test_guild_chat(w, 0, "fake " + std::to_string(category), category), ("the leader sends a guild message in category " + std::to_string(category)).c_str());
        w.settle();
        CHECK(gc_all_hear(w, {}, {0, 1}, marks, "", &why), ("category " + std::to_string(category) + " reaches nobody, the sender neither: " + why).c_str());
    }
    spdlog::default_logger()->flush();
    CHECK(g_log.str().find("cannot be another channel's") != std::string::npos, "the refusals are logged");
    for (const uint64_t category : {11, 31}) {
        GcMarks marks(w);
        CHECK(test_guild_chat(w, 0, "real " + std::to_string(category), category), ("the leader sends a guild message in category " + std::to_string(category)).c_str());
        w.settle();
        const std::string expected = std::to_string(category) + " cyb: real " + std::to_string(category);
        CHECK(gc_all_hear(w, {0, 1}, {}, marks, expected, &why), ("category " + std::to_string(category) + " still reaches the guild: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_chat_guild_chat_cannot_carry_a_fake);
