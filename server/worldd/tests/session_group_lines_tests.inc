// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/session_group_lines_tests.inc
//
//  Registered tests of test_worldd_session: the group's info lines (social, group chat and group loot).  A party and a raid read who joined, who left,
//  who leads now, that the party became a raid (and back) and that the group was disbanded.  The lines are callouts of the PlayerController (type 4, point size
//  32, every string empty, the words in TextMessage as an FText) that the client files under category 16 for a party and 20 for a raid; a name in a line is the
//  one text argument of an ordered format.  Each test names the lines every player read, in order, and that nobody else read one.  The client shows one callout of
//  this kind at a time and drops one that comes within 0.75 s of the last, so a player's lines go out one at a time, the next not before 1.0 s after the last callout
//  of that kind he was sent (the economy's interruption callout is one too): the tests move the clock and say when each line arrived.  The helpers of the party and
//  raid tests and of session_group_chat_tests.inc are reused.
// ============================================================================

namespace {

/// One callout of the PlayerController's CalloutQueueReplication as the client reads it.
struct GlLine {
    repl::TextValue text;
    std::string     title, message, from, formatted, table, key;
    uint64_t        category = 0, type = 0, node_level = 0;
    int64_t         point_size = 0;
};

/// The key and the English text of every line the group is told (an independent copy of the contract's table).
struct GlRow {
    const char* key;
    const char* text;
};
constexpr GlRow kGlRows[] = {
    {"CreateParty", "You've created a party!"},
    {"PlayerJoinedParty", "{0} has joined the party!"},
    {"YouJoinedParty", "You have joined the party."},
    {"PlayerJoinedRaid", "{0} has joined the raid!"},
    {"YouJoinedRaid", "You have joined the raid."},
    {"PlayerLeftParty", "{0} has left the party."},
    {"PlayerLeftRaid", "{0} has left the raid."},
    {"YouLeftParty", "You have left the party."},
    {"YouLeftRaid", "You have left the raid."},
    {"YouWereKickedParty", "You have been removed from the party."},
    {"YouWereKickedRaid", "You have been removed from the raid."},
    {"NewPartyLeader", "{0} is now the party leader."},
    {"NewRaidLeader", "{0} is now the raid leader."},
    {"PartyToRaid", "Your party has been converted to a raid."},
    {"RaidToParty", "Your raid has been converted to a party."},
    {"PartyDisbanded", "Your party has been disbanded."},
    {"RaidDisbanded", "Your raid has been disbanded."},
    {"NewMasterLooter", "{0} is now the master looter."},
    {"LootRulesChanged", "The loot rules have been changed."},
    {"LootRulesDeclined", "The loot rule change was declined."},
};

/// The callouts player `who` was given from chain `from` on, in order: every item an update of the array added.
static std::vector<GlLine> gl_lines_in(const fake::Delivered* chains, size_t count, uint32_t pc_ch, size_t from) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const auto layout = repl::fast_array_layout(pc, "CalloutQueueReplication");
    std::vector<GlLine> out;
    for (size_t i = from; layout && i < count; ++i) {
        const fake::Delivered& d = chains[i];
        if (d.channel != pc_ch || d.open || d.close) continue;
        const auto blocks = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            const auto fields = repl::read_fast_array_fields(pc, d.content.data(), b.payload_pos + b.payload_bits, pos);
            if (!fields) continue;
            for (const repl::FastArrayField& f : *fields) {
                if (f.field != layout->field) continue;
                for (const auto& item : f.delta.changed) {
                    const repl::ElementState& e = item.values;
                    GlLine line;
                    const auto str = [&](uint16_t handle) {
                        const auto* s = repl::rpcf::as<std::string>(repl::rpcf::element_value(e, handle));
                        return s ? *s : std::string("?");
                    };
                    if (const repl::Value* v = repl::rpcf::element_value(e, 3)) {
                        if (const auto* t = v->get_if<repl::TextValue>()) line.text = *t;
                    }
                    line.title = str(1);
                    line.message = str(2);
                    line.formatted = str(5);
                    line.from = str(6);
                    if (const repl::Value* v = repl::rpcf::element_value(e, 4)) {
                        if (const auto* l = v->get_if<repl::LocalizedMessage>()) {
                            line.table = l->string_table_id;
                            line.key = l->key;
                        }
                    }
                    if (const auto v = repl::rpcf::int_or(repl::rpcf::element_value(e, 7), -1)) line.point_size = *v;
                    if (const auto v = repl::rpcf::uint_or(repl::rpcf::element_value(e, 8), 99)) line.type = *v;
                    if (const auto v = repl::rpcf::uint_or(repl::rpcf::element_value(e, 9), 99)) line.category = *v;
                    if (const auto v = repl::rpcf::uint_or(repl::rpcf::element_value(e, 10), 99)) line.node_level = *v;
                    out.push_back(std::move(line));
                }
            }
        }
    }
    return out;
}

/// "<category> <key>" or "<category> <key>(<name>)" of a line, when it has the game's shape; "<category> ?" and what is wrong with it otherwise.
static std::string gl_describe(const GlLine& l) {
    if (l.table == "Economy") return "economy " + l.key;   // the interruption callout of the foliage, the gathering and the items: type 4 too
    std::string out = std::to_string(l.category) + " ";
    const auto row_of = [](const repl::TextValue& t) -> const GlRow* {
        for (const GlRow& row : kGlRows) {
            if (t.key == row.key) return &row;
        }
        return nullptr;
    };
    std::string name;
    bool text_ok = false;
    if (l.text.history == 0 && l.text.flags == 8 && l.text.ns == "UI" && l.text.parts.empty()) {
        const GlRow* row = row_of(l.text);
        text_ok = row && l.text.source == row->text && l.text.source.find("{0}") == std::string::npos;
        out += l.text.key;
    } else if (l.text.history == 2 && l.text.flags == 1 && l.text.parts.size() == 2) {
        const repl::TextValue& format = l.text.parts[0];
        const repl::TextValue& arg = l.text.parts[1];
        const GlRow* row = row_of(format);
        text_ok = row && format.history == 0 && format.flags == 8 && format.ns == "UI" && format.source == row->text && format.source.find("{0}") != std::string::npos &&
                  arg.history == 0xFF && arg.flags == 2 && arg.has_string && arg.parts.empty();
        out += format.key + "(" + arg.source + ")";
    } else {
        return out + "? (the text is not a table entry or an ordered format)";
    }
    if (!text_ok) out += " (the text is not the table's)";
    const bool shape = l.type == 4 && l.point_size == 32 && l.title.empty() && l.message.empty() && l.formatted.empty() && l.from.empty() && l.table.empty() && l.key.empty() && l.node_level == 0;
    if (!shape) out += " (not the callout shape: type 4, point size 32, every string empty, node level 0)";
    return out;
}

/// What player `who` was told since `marks`: the lines' descriptions in order, joined by ", " (empty: no line).
static std::string gl_told(PartyWorld& w, size_t who, const GcMarks& marks) {
    PartyWorld::Player& pl = w[who];
    if (!pl.s) return "(no session)";
    std::string out;
    for (const GlLine& l : gl_lines_in(pl.got.data(), pl.got.size(), pl.s->channel_of(bs::Role::PlayerController), marks.at[who])) {
        if (!out.empty()) out += ", ";
        out += gl_describe(l);
    }
    return out;
}

/// The world runs `ms` milliseconds in steps of 20.
static void gl_run(PartyWorld& w, int ms) {
    for (int elapsed = 0; elapsed < ms; elapsed += 20) w.step();
}

/// True when each player named read exactly what is said, and everybody not named read no line.  The lines of one event go out a second apart, so the world first runs 4 s
/// (the most one event makes is three lines to a player), and every line is read by then.
static bool gl_told_all(PartyWorld& w, const GcMarks& marks, const std::vector<std::pair<size_t, std::string>>& expected, size_t players, std::string* why) {
    gl_run(w, 4000);
    for (size_t i = 0; i < players; ++i) {
        std::string want;
        for (const auto& [who, text] : expected) {
            if (who == i) want = text;
        }
        const std::string got = gl_told(w, i, marks);
        if (got != want) {
            *why = "p" + std::to_string(i + 1) + " read \"" + got + "\", not \"" + want + "\"";
            return false;
        }
    }
    return true;
}

/// `joiner` is invited by `leader` and accepts (the group of the invitation is the leader's).
static bool gl_join(PartyWorld& w, size_t leader, size_t joiner, const schema::ClassSchema& pc_cls) { return party_pair(w, leader, joiner, pc_cls); }

/// A party of `count` (p1 leads), or a raid of them when `raid`.  The lines of forming it go out a second apart and are gone from the screen after 3 s: the world runs 8 s
/// on, so that a test starts from a quiet group.
static bool gl_group(PartyWorld& w, size_t count, bool raid, const schema::ClassSchema& pc_cls) {
    if (!form_party(w, count, pc_cls)) return false;
    if (raid) {
        if (!raid_convert(w, 0)) return false;
        w.settle();
        if (last_raid_frame(w[0].got, pc_cls).group_type != 1) return false;
    }
    gl_run(w, 8000);
    return true;
}

/// When, in milliseconds after `since`, each callout of the players `who` arrived, and what it was (as gl_describe says), in order: the world is stepped for `run_ms`,
/// 20 ms at a time, from the chain each player had at `marks`.
struct GlStamp {
    int64_t     ms = 0;
    std::string what;
};
static std::vector<std::vector<GlStamp>> gl_timelines(PartyWorld& w, const std::vector<size_t>& who, const GcMarks& marks, Clock::time_point since, int run_ms) {
    std::vector<std::vector<GlStamp>> out(who.size());
    std::vector<size_t> seen;
    for (const size_t i : who) seen.push_back(marks.at[i]);
    for (int elapsed = 0; elapsed < run_ms; elapsed += 20) {
        w.step();
        for (size_t k = 0; k < who.size(); ++k) {
            PartyWorld::Player& pl = w[who[k]];
            const auto lines = gl_lines_in(pl.got.data(), pl.got.size(), pl.s->channel_of(bs::Role::PlayerController), seen[k]);
            seen[k] = pl.got.size();
            for (const GlLine& l : lines) out[k].push_back({std::chrono::duration_cast<std::chrono::milliseconds>(w.t - since).count(), gl_describe(l)});
        }
    }
    return out;
}

/// True when the stamps are exactly the lines `expected`, in order, the first arriving `first_ms` after the event (within one step or two) and each next not before a
/// second after the one before it was sent, and no later than the step that follows that second.
static bool gl_spaced(const std::vector<GlStamp>& got, const std::vector<std::string>& expected, int64_t first_ms, std::string* why) {
    std::string seen;
    for (const GlStamp& s : got) seen += (seen.empty() ? "" : ", ") + std::to_string(s.ms) + " ms: " + s.what;
    if (got.size() != expected.size()) {
        *why = "got " + std::to_string(got.size()) + " line(s) (" + seen + "), not " + std::to_string(expected.size());
        return false;
    }
    for (size_t k = 0; k < got.size(); ++k) {
        const int64_t earliest = first_ms + static_cast<int64_t>(k) * 1000;
        if (got[k].what != expected[k]) {
            *why = "line " + std::to_string(k + 1) + " is \"" + got[k].what + "\", not \"" + expected[k] + "\" (" + seen + ")";
            return false;
        }
        if (got[k].ms < earliest || got[k].ms > earliest + 40) {
            *why = "line " + std::to_string(k + 1) + " (" + got[k].what + ") arrived " + std::to_string(got[k].ms) + " ms after the event, not in " + std::to_string(earliest) + " to " +
                   std::to_string(earliest + 40) + " (" + seen + ")";
            return false;
        }
    }
    return true;
}

constexpr const char* kLP = "16 ";   // a party's category
constexpr const char* kLR = "20 ";   // a raid's

}  // namespace

// -------------------------------------------------------------------------------------------------------------------------------
//  joining, converting
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_lines_first_accept() {
    std::printf("the first invited player accepts: the leader reads the party was created and who joined, the one who joined reads he did; nobody else a line\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3), "three players enter the world");
    if (!w[0].s || !w[2].s) return;
    GcMarks marks(w);
    const size_t before_member = w[1].got.size();
    CHECK(party_invite(w, 0, "p2"), "p1 invites p2");
    w.settle();
    std::string why;
    CHECK(gl_told_all(w, marks, {}, 3, &why), ("the invitation itself brings no line: " + why).c_str());
    const auto requests = party_requests_in(w[1].got, pc_cls, before_member);
    CHECK(requests.size() == 1 && party_accept(w, 1, requests[0].group_guid, requests[0].inviter), "p2 accepts");
    w.settle();
    gl_run(w, 1200);
    CHECK(w[0].s->bootstrap().callouts() == 2 && w[1].s->bootstrap().callouts() == 1, "the two lines of the leader are two callouts (two keys) a second apart, the member's one");
    CHECK(gl_told_all(w, marks, {{0, "16 CreateParty, 16 PlayerJoinedParty(p2)"}, {1, "16 YouJoinedParty"}}, 3, &why), ("the accept: " + why).c_str());
    CHECK(w[0].s->bootstrap().callouts() == 0 && w[1].s->bootstrap().callouts() == 0, "the callouts are taken off 3 s after each was sent, as the others are");
}

AOC_REGISTER_TEST(test_group_lines_first_accept);

static void test_group_lines_later_joins_and_converts() {
    std::printf("a third player joins; the party becomes a raid, a fourth joins the raid, and the raid becomes a party again\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 5), "five players enter the world");
    if (!w[0].s || !w[4].s) return;
    CHECK(gl_group(w, 2, false, pc_cls), "p1 and p2 form a party");
    std::string why;
    GcMarks marks(w);
    CHECK(gl_join(w, 0, 2, pc_cls), "p3 joins");
    CHECK(gl_told_all(w, marks, {{0, "16 PlayerJoinedParty(p3)"}, {1, "16 PlayerJoinedParty(p3)"}, {2, "16 YouJoinedParty"}}, 5, &why), ("p3 joins the party: " + why).c_str());
    marks = GcMarks(w);
    CHECK(raid_convert(w, 0), "p1 converts the party to a raid");
    w.settle();
    CHECK(gl_told_all(w, marks, {{0, "20 PartyToRaid"}, {1, "20 PartyToRaid"}, {2, "20 PartyToRaid"}}, 5, &why), ("every member reads that the party became a raid, in category 20: " + why).c_str());
    marks = GcMarks(w);
    CHECK(gl_join(w, 0, 3, pc_cls), "p4 joins the raid");
    CHECK(gl_told_all(w, marks, {{0, "20 PlayerJoinedRaid(p4)"}, {1, "20 PlayerJoinedRaid(p4)"}, {2, "20 PlayerJoinedRaid(p4)"}, {3, "20 YouJoinedRaid"}}, 5, &why),
          ("p4 joins the raid: " + why).c_str());
    marks = GcMarks(w);
    CHECK(raid_convert_back(w, 0), "p1 converts the raid back to a party");
    w.settle();
    CHECK(gl_told_all(w, marks, {{0, "16 RaidToParty"}, {1, "16 RaidToParty"}, {2, "16 RaidToParty"}, {3, "16 RaidToParty"}}, 5, &why), ("every member reads it, in category 16: " + why).c_str());
    marks = GcMarks(w);
    CHECK(raid_convert(w, 1), "p2, a member, presses the convert button");
    w.settle();
    CHECK(gl_told_all(w, marks, {}, 5, &why), ("a refused convert brings no info line (only the refusal's chat line): " + why).c_str());
}

AOC_REGISTER_TEST(test_group_lines_later_joins_and_converts);

// -------------------------------------------------------------------------------------------------------------------------------
//  leaving, being kicked, logging out, a new leader
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_lines_leave() {
    std::printf("a member leaves: the rest read who left, he reads he left\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {false, true}) {
        PartyWorld w;
        const std::string kind = raid ? "raid" : "party";
        CHECK(party_enter(w, 4) && gl_group(w, 3, raid, pc_cls), ("p1 leads a " + kind + " of three; p4 is in no group").c_str());
        if (!w[0].s || !w[3].s) return;
        GcMarks marks(w);
        CHECK(party_leave(w, 2), "p3 leaves");
        w.settle();
        std::string why;
        const std::string left = raid ? "20 PlayerLeftRaid(p3)" : "16 PlayerLeftParty(p3)";
        const std::string me = raid ? "20 YouLeftRaid" : "16 YouLeftParty";
        CHECK(gl_told_all(w, marks, {{0, left}, {1, left}, {2, me}}, 4, &why), ("in a " + kind + ": " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_lines_leave);

static void test_group_lines_leader_leaves() {
    std::printf("the leader leaves: the rest read who left and then who leads now\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {false, true}) {
        PartyWorld w;
        const std::string kind = raid ? "raid" : "party";
        CHECK(party_enter(w, 4) && gl_group(w, 3, raid, pc_cls), ("p1 leads a " + kind + " of three; p4 is in no group").c_str());
        if (!w[0].s || !w[3].s) return;
        GcMarks marks(w);
        CHECK(party_leave(w, 0), "p1 leaves");
        w.settle();
        std::string why;
        const std::string rest = raid ? "20 PlayerLeftRaid(p1), 20 NewRaidLeader(p2)" : "16 PlayerLeftParty(p1), 16 NewPartyLeader(p2)";
        const std::string me = raid ? "20 YouLeftRaid" : "16 YouLeftParty";
        CHECK(gl_told_all(w, marks, {{0, me}, {1, rest}, {2, rest}}, 4, &why), ("in a " + kind + ": " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_lines_leader_leaves);

static void test_group_lines_kick() {
    std::printf("a member is kicked: the rest read who left, he reads he was removed\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {false, true}) {
        PartyWorld w;
        const std::string kind = raid ? "raid" : "party";
        CHECK(party_enter(w, 4) && gl_group(w, 3, raid, pc_cls), ("p1 leads a " + kind + " of three; p4 is in no group").c_str());
        if (!w[0].s || !w[3].s) return;
        GcMarks marks(w);
        CHECK(party_kick(w, 0, "p3"), "p1 kicks p3");
        w.settle();
        std::string why;
        const std::string left = raid ? "20 PlayerLeftRaid(p3)" : "16 PlayerLeftParty(p3)";
        const std::string me = raid ? "20 YouWereKickedRaid" : "16 YouWereKickedParty";
        CHECK(gl_told_all(w, marks, {{0, left}, {1, left}, {2, me}}, 4, &why), ("in a " + kind + ": " + why).c_str());
        marks = GcMarks(w);
        CHECK(party_kick(w, 1, "p1"), "p2, a member, tries to kick p1");
        w.settle();
        CHECK(gl_told_all(w, marks, {}, 4, &why), ("a refused kick brings no line: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_lines_kick);

static void test_group_lines_logout() {
    std::printf("a member logs out: the rest read who left (and who leads now), the one who logged out is sent nothing\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {false, true}) {
        PartyWorld w;
        const std::string kind = raid ? "raid" : "party";
        CHECK(party_enter(w, 4) && gl_group(w, 4, raid, pc_cls), ("p1 leads a " + kind + " of four").c_str());
        if (!w[0].s || !w[3].s) return;
        GcMarks marks(w);
        const size_t got_before = w[3].got.size();
        w[3].s->finish("the player logged out");
        w.settle();
        std::string why;
        const std::string left = raid ? "20 PlayerLeftRaid(p4)" : "16 PlayerLeftParty(p4)";
        CHECK(gl_told_all(w, marks, {{0, left}, {1, left}, {2, left}}, 3, &why), ("p4 logs out of the " + kind + ": " + why).c_str());
        CHECK(w[3].got.size() == got_before, "and p4 is sent nothing");
        marks = GcMarks(w);
        w[0].s->finish("the leader logged out");
        w.settle();
        const std::string rest = raid ? "20 PlayerLeftRaid(p1), 20 NewRaidLeader(p2)" : "16 PlayerLeftParty(p1), 16 NewPartyLeader(p2)";
        CHECK(gl_told_all(w, marks, {{1, rest}, {2, rest}}, 3, &why), ("the leader logs out: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_lines_logout);

static void test_group_lines_leader_change() {
    std::printf("the leader gives the lead away: every member, the new leader too, reads who leads now\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {false, true}) {
        PartyWorld w;
        const std::string kind = raid ? "raid" : "party";
        CHECK(party_enter(w, 4) && gl_group(w, 3, raid, pc_cls), ("p1 leads a " + kind + " of three; p4 is in no group").c_str());
        if (!w[0].s || !w[3].s) return;
        GcMarks marks(w);
        CHECK(party_promote(w, 0, "p2"), "p1 makes p2 the leader");
        w.settle();
        std::string why;
        const std::string line = raid ? "20 NewRaidLeader(p2)" : "16 NewPartyLeader(p2)";
        CHECK(gl_told_all(w, marks, {{0, line}, {1, line}, {2, line}}, 4, &why), ("in a " + kind + ": " + why).c_str());
        marks = GcMarks(w);
        CHECK(party_promote(w, 0, "p3"), "p1, no longer the leader, tries again");
        w.settle();
        CHECK(gl_told_all(w, marks, {}, 4, &why), ("a refused change brings no line: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_lines_leader_change);

// -------------------------------------------------------------------------------------------------------------------------------
//  disbanding, and a group that drops to one
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_lines_disband() {
    std::printf("the leader disbands: every member reads it, and nobody else\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {false, true}) {
        PartyWorld w;
        const std::string kind = raid ? "raid" : "party";
        CHECK(party_enter(w, 4) && gl_group(w, 3, raid, pc_cls), ("p1 leads a " + kind + " of three; p4 is in no group").c_str());
        if (!w[0].s || !w[3].s) return;
        GcMarks marks(w);
        CHECK(party_disband(w, 1), "p2, a member, tries to disband");
        w.settle();
        std::string why;
        CHECK(gl_told_all(w, marks, {}, 4, &why), ("a member's disband brings no line: " + why).c_str());
        CHECK(party_disband(w, 0), "p1 disbands");
        w.settle();
        const std::string line = raid ? "20 RaidDisbanded" : "16 PartyDisbanded";
        CHECK(gl_told_all(w, marks, {{0, line}, {1, line}, {2, line}}, 4, &why), ("the " + kind + " is disbanded: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_lines_disband);

static void test_group_lines_drop_to_one() {
    std::printf("a group that drops to one member reads who left and that it was disbanded, and never also a new leader\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {false, true}) {
        const std::string kind = raid ? "raid" : "party";
        const std::string left_of = raid ? "20 PlayerLeftRaid(" : "16 PlayerLeftParty(";
        const std::string disbanded = raid ? "20 RaidDisbanded" : "16 PartyDisbanded";
        std::string why;
        {   // the member leaves
            PartyWorld w;
            CHECK(party_enter(w, 3) && gl_group(w, 2, raid, pc_cls), ("p1 leads a " + kind + " of two").c_str());
            if (!w[0].s || !w[2].s) return;
            GcMarks marks(w);
            CHECK(party_leave(w, 1), "p2 leaves");
            w.settle();
            CHECK(gl_told_all(w, marks, {{0, left_of + "p2), " + disbanded}, {1, raid ? "20 YouLeftRaid" : "16 YouLeftParty"}}, 3, &why), ("a " + kind + " of two, the member leaves: " + why).c_str());
        }
        {   // the leader leaves: the one who stays is the leader of nothing, no new leader is announced
            PartyWorld w;
            CHECK(party_enter(w, 3) && gl_group(w, 2, raid, pc_cls), ("p1 leads a " + kind + " of two").c_str());
            if (!w[0].s || !w[2].s) return;
            GcMarks marks(w);
            CHECK(party_leave(w, 0), "p1, the leader, leaves");
            w.settle();
            CHECK(gl_told_all(w, marks, {{0, raid ? "20 YouLeftRaid" : "16 YouLeftParty"}, {1, left_of + "p1), " + disbanded}}, 3, &why), ("a " + kind + " of two, the leader leaves: " + why).c_str());
        }
        {   // the member is kicked
            PartyWorld w;
            CHECK(party_enter(w, 3) && gl_group(w, 2, raid, pc_cls), ("p1 leads a " + kind + " of two").c_str());
            if (!w[0].s || !w[2].s) return;
            GcMarks marks(w);
            CHECK(party_kick(w, 0, "p2"), "p1 kicks p2");
            w.settle();
            CHECK(gl_told_all(w, marks, {{0, left_of + "p2), " + disbanded}, {1, raid ? "20 YouWereKickedRaid" : "16 YouWereKickedParty"}}, 3, &why), ("a " + kind + " of two, the member is kicked: " + why).c_str());
        }
        {   // the member logs out
            PartyWorld w;
            CHECK(party_enter(w, 3) && gl_group(w, 2, raid, pc_cls), ("p1 leads a " + kind + " of two").c_str());
            if (!w[0].s || !w[2].s) return;
            GcMarks marks(w);
            w[1].s->finish("the player logged out");
            w.settle();
            CHECK(gl_told_all(w, marks, {{0, left_of + "p2), " + disbanded}}, 3, &why), ("a " + kind + " of two, the member logs out: " + why).c_str());
        }
    }
}

AOC_REGISTER_TEST(test_group_lines_drop_to_one);

static void test_group_lines_lone_leader_is_told_nothing() {
    std::printf("a lone leader whose invitation ends was never told of a party, so he is told nothing\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 4), "four players enter the world");
    if (!w[0].s || !w[3].s) return;
    std::string why;
    // declined
    GcMarks marks(w);
    size_t before = w[1].got.size();
    CHECK(party_invite(w, 0, "p2"), "p1 invites p2");
    w.settle();
    const auto requests = party_requests_in(w[1].got, pc_cls, before);
    CHECK(requests.size() == 1 && party_decline(w, 1, requests[0].group_guid, requests[0].inviter), "p2 declines");
    w.settle();
    CHECK(gl_told_all(w, marks, {}, 4, &why), ("a declined invitation: " + why).c_str());
    // the invited player logs out
    CHECK(party_invite(w, 0, "p3"), "p1 invites p3");
    w.settle();
    w[2].s->finish("the invited player logged out");
    w.settle();
    CHECK(gl_told_all(w, marks, {}, 4, &why), ("the invited player logs out: " + why).c_str());
    // five minutes pass
    CHECK(party_invite(w, 0, "p4"), "p1 invites p4");
    w.settle();
    w.t += kPartyInviteLifetime + std::chrono::seconds(1);
    w.settle();
    CHECK(gl_told_all(w, marks, {}, 4, &why), ("the invitation ends after five minutes: " + why).c_str());
    CHECK(!w[0].s->in_party(), "and the lone leader's group is gone");
}

AOC_REGISTER_TEST(test_group_lines_lone_leader_is_told_nothing);

// -------------------------------------------------------------------------------------------------------------------------------
//  lifetimes: sessions that end while the lines go out
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_lines_logouts_in_one_tick() {
    std::printf("two members log out in the same tick: the leader reads both and the disbanding, a second apart and in order, and nothing crashes\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && gl_group(w, 3, false, pc_cls), "p1 leads a party of three");
    if (!w[0].s || !w[2].s) return;
    GcMarks marks(w);
    const Clock::time_point event = w.t;
    w[1].s->finish("the player logged out");
    w[2].s->finish("the player logged out");
    const auto stamps = gl_timelines(w, {0}, marks, event, 3400);
    std::string why;
    CHECK(gl_spaced(stamps[0], {"16 PlayerLeftParty(p2)", "16 PlayerLeftParty(p3)", "16 PartyDisbanded"}, 0, &why), ("the leader's lines: " + why).c_str());
    CHECK(!w[0].s->in_party(), "the leader is in no group, and the last line still came");
}

AOC_REGISTER_TEST(test_group_lines_logouts_in_one_tick);

static void test_group_lines_a_destroyed_session_tells_nobody() {
    std::printf("a session destroyed without finish() is taken out of the group in silence, as before: no line, no crash\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && gl_group(w, 3, true, pc_cls), "p1 leads a raid of three");
    if (!w[0].s || !w[2].s) return;
    GcMarks marks(w);
    w[2].s.reset();
    w.settle();
    std::string why;
    CHECK(gl_told_all(w, marks, {}, 2, &why), ("the other two read no line: " + why).c_str());
    CHECK(party_leave(w, 1), "p2 leaves the raid, which is a raid of two now");
    w.settle();
    CHECK(gl_told_all(w, marks, {{0, "20 PlayerLeftRaid(p2), 20 RaidDisbanded"}, {1, "20 YouLeftRaid"}}, 2, &why), ("and the lines go as usual: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_lines_a_destroyed_session_tells_nobody);

static void test_group_lines_a_full_queue_stops_nobody_else() {
    std::printf("a member whose reply queue is full does not hold the line of the others: it waits first in his own queue and goes when there is room\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && gl_group(w, 3, false, pc_cls), "p1 leads a party of three");
    if (!w[0].s || !w[2].s) return;
    const uint32_t p2_ch = w[1].s->channel_of(bs::Role::PlayerController);
    for (int i = 0; i < 240; ++i) {
        w.client_sends(w[1], {w[1].client.actor(p2_ch, chat_call(pc_cls, "to myself " + std::to_string(i), 45, "p2"), true)});
    }
    CHECK(w[1].s->replies_pending() >= 60, ("p2's reply queue is full: " + std::to_string(w[1].s->replies_pending()) + " steps wait").c_str());
    GcMarks marks(w);
    CHECK(party_disband(w, 0), "p1 disbands");
    CHECK(w[0].s->group_lines_waiting() == 0 && w[2].s->group_lines_waiting() == 0 && w[0].s->bootstrap().callouts() == 1 && w[2].s->bootstrap().callouts() == 1,
          "p1 and p3 were sent the line at once");
    CHECK(w[1].s->group_lines_waiting() == 1 && w[1].s->bootstrap().callouts() == 0, "p2 had no room: his line waits, first in his queue");
    std::string why;
    CHECK(gl_told_all(w, marks, {{0, "16 PartyDisbanded"}, {1, "16 PartyDisbanded"}, {2, "16 PartyDisbanded"}}, 3, &why), ("and p2 reads it when his queue has drained: " + why).c_str());
    CHECK(w[1].s->group_lines_waiting() == 0 && w[1].s->group_lines_skipped() == 0, "nothing of his was dropped");
}

AOC_REGISTER_TEST(test_group_lines_a_full_queue_stops_nobody_else);

// -------------------------------------------------------------------------------------------------------------------------------
//  the lines go out one at a time
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_lines_the_leader_leaves_a_party_of_three() {
    std::printf("the leader leaves a party of three: the two who stay read who left at once and who leads now a second later, and not before\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && gl_group(w, 3, false, pc_cls), "p1 leads a party of three");
    if (!w[0].s || !w[2].s) return;
    gl_run(w, 4000);
    GcMarks marks(w);
    const Clock::time_point event = w.t;
    CHECK(party_leave(w, 0), "p1 leaves");
    const auto stamps = gl_timelines(w, {0, 1, 2}, marks, event, 2400);
    std::string why;
    CHECK(gl_spaced(stamps[0], {"16 YouLeftParty"}, 0, &why), ("p1: " + why).c_str());
    CHECK(gl_spaced(stamps[1], {"16 PlayerLeftParty(p1)", "16 NewPartyLeader(p2)"}, 0, &why), ("p2: " + why).c_str());
    CHECK(gl_spaced(stamps[2], {"16 PlayerLeftParty(p1)", "16 NewPartyLeader(p2)"}, 0, &why), ("p3: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_lines_the_leader_leaves_a_party_of_three);

static void test_group_lines_a_raid_of_two_loses_one() {
    std::printf("a raid of two where one leaves: who left, then a second later that the raid was disbanded; a party of two the same\n");
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    for (const bool raid : {true, false}) {
        PartyWorld w;
        CHECK(party_enter(w, 2) && gl_group(w, 2, raid, pc_cls), raid ? "p1 leads a raid of two" : "p1 leads a party of two");
        if (!w[0].s || !w[1].s) return;
        gl_run(w, 4000);
        GcMarks marks(w);
        const Clock::time_point event = w.t;
        CHECK(party_leave(w, 1), "p2 leaves");
        const auto stamps = gl_timelines(w, {0, 1}, marks, event, 2200);
        std::string why;
        CHECK(gl_spaced(stamps[0], {raid ? "20 PlayerLeftRaid(p2)" : "16 PlayerLeftParty(p2)", raid ? "20 RaidDisbanded" : "16 PartyDisbanded"}, 0, &why), ("p1: " + why).c_str());
        CHECK(gl_spaced(stamps[1], {raid ? "20 YouLeftRaid" : "16 YouLeftParty"}, 0, &why), ("p2: " + why).c_str());
    }
}

AOC_REGISTER_TEST(test_group_lines_a_raid_of_two_loses_one);

static void test_group_lines_the_first_accepted_invitation_is_spaced() {
    std::printf("the first accepted invitation: the leader reads that the party was created, and a second later who joined; the one who joined reads his line at once\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 2), "two players enter the world");
    if (!w[0].s || !w[1].s) return;
    const size_t before = w[1].got.size();
    CHECK(party_invite(w, 0, "p2"), "p1 invites p2");
    w.settle();
    const auto requests = party_requests_in(w[1].got, pc_cls, before);
    CHECK(requests.size() == 1, "p2 is asked");
    if (requests.size() != 1) return;
    GcMarks marks(w);
    const Clock::time_point event = w.t;
    CHECK(party_accept(w, 1, requests[0].group_guid, requests[0].inviter), "p2 accepts");
    const auto stamps = gl_timelines(w, {0, 1}, marks, event, 1400);
    std::string why;
    CHECK(gl_spaced(stamps[0], {"16 CreateParty", "16 PlayerJoinedParty(p2)"}, 0, &why), ("the leader: " + why).c_str());
    CHECK(gl_spaced(stamps[1], {"16 YouJoinedParty"}, 0, &why), ("the one who joined: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_lines_the_first_accepted_invitation_is_spaced);

static void test_group_lines_an_interrupt_callout_comes_first() {
    std::printf("an interruption callout (type 4 too) sent just before a group line: the line waits a second for it, and the callout itself is not delayed\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 2) && gl_group(w, 2, false, pc_cls), "p1 leads a party of two");
    if (!w[0].s || !w[1].s) return;
    gl_run(w, 4000);
    GcMarks marks(w);
    const Clock::time_point event = w.t;
    w[0].s->economy_callout_for_test(w[0].conn, "GatheringInterruption_Movement", w.t);
    CHECK(party_leave(w, 1), "p2 leaves in the same tick");
    const auto stamps = gl_timelines(w, {0, 1}, marks, event, 3400);
    std::string why;
    CHECK(stamps[0].size() == 3 && stamps[0][0].what == "economy GatheringInterruption_Movement" && stamps[0][0].ms <= 40,
          ("the interruption callout arrives at once: " + (stamps[0].empty() ? std::string("nothing") : stamps[0][0].what + " at " + std::to_string(stamps[0][0].ms) + " ms")).c_str());
    CHECK(gl_spaced(std::vector<GlStamp>(stamps[0].begin() + (stamps[0].empty() ? 0 : 1), stamps[0].end()), {"16 PlayerLeftParty(p2)", "16 PartyDisbanded"}, 1000, &why),
          ("p1's group lines wait for it, a second, and are a second apart: " + why).c_str());
    CHECK(gl_spaced(stamps[1], {"16 YouLeftParty"}, 0, &why), ("p2 is not held up by it: " + why).c_str());
}

AOC_REGISTER_TEST(test_group_lines_an_interrupt_callout_comes_first);

static void test_group_lines_the_queue_holds_twenty() {
    std::printf("a player's queue holds 20 lines: the next is dropped and counted, the rest go out in order a second apart\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && gl_group(w, 3, false, pc_cls), "p1 leads a party of three");
    if (!w[0].s || !w[2].s) return;
    gl_run(w, 4000);
    GcMarks marks(w);
    const Clock::time_point event = w.t;
    // 25 changes of the lead in one tick: every member is told of each
    for (int i = 0; i < 25; ++i) CHECK(party_promote(w, i % 2 == 0 ? 0 : 1, i % 2 == 0 ? "p2" : "p1"), ("the lead changes (" + std::to_string(i + 1) + ")").c_str());
    CHECK(w[2].s->group_lines_waiting() == 20 && w[2].s->group_lines_skipped() == 4, ("p3 holds 20 lines and dropped 4: " + std::to_string(w[2].s->group_lines_waiting()) + " waiting, " +
          std::to_string(w[2].s->group_lines_skipped()) + " dropped").c_str());
    std::vector<std::string> expected;
    for (int i = 0; i < 21; ++i) expected.push_back(i % 2 == 0 ? "16 NewPartyLeader(p2)" : "16 NewPartyLeader(p1)");
    const auto stamps = gl_timelines(w, {2}, marks, event, 21400);
    std::string why;
    CHECK(gl_spaced(stamps[0], expected, 0, &why), ("p3 reads the first 21 lines, in order, a second apart: " + why).c_str());
    CHECK(w[2].s->group_lines_waiting() == 0, "and his queue is empty again");
}

AOC_REGISTER_TEST(test_group_lines_the_queue_holds_twenty);

static void test_group_lines_a_logout_with_lines_waiting() {
    std::printf("a player who logs out with lines waiting drops them, counted; nothing else is sent to him and nothing crashes\n");
    PartyWorld w;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(party_enter(w, 3) && gl_group(w, 3, false, pc_cls), "p1 leads a party of three");
    if (!w[0].s || !w[2].s) return;
    gl_run(w, 4000);
    GcMarks marks(w);
    w[1].s->finish("the player logged out");
    w[2].s->finish("the player logged out");
    w.step();
    CHECK(w[0].s->group_lines_waiting() == 2, ("p1 was told of p2 and holds the two lines that follow: " + std::to_string(w[0].s->group_lines_waiting()) + " waiting").c_str());
    w[0].s->finish("the leader logged out");
    CHECK(w[0].s->group_lines_waiting() == 0 && w[0].s->group_lines_skipped() == 2, "p1 logs out: his two waiting lines are dropped and counted");
    gl_run(w, 3400);
    const auto lines = gl_lines_in(w[0].got.data(), w[0].got.size(), w[0].s->channel_of(bs::Role::PlayerController), marks.at[0]);
    CHECK(lines.size() == 1 && gl_describe(lines[0]) == "16 PlayerLeftParty(p2)", "he read the one line that had gone out, and no other came");
}

AOC_REGISTER_TEST(test_group_lines_a_logout_with_lines_waiting);
