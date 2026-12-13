// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_group_chat.cpp  (social: party, raid and squad chat)
//
//  The two small units the group's chat is made of, with no session in them.
//
//    the routing   world/group_chat.h: from the client's category, where the sender stands and what his group allows, who reads the line or the one
//                  sentence the sender is told.  Every row of the table: 18 and 25 (a party, a raid's own squad, a raid member in no squad, no group),
//                  22 (a raid only), the shouts 19 and 26 (the leader, a member with the party's or his squad's shouts on and off, a squad leader), 23 under
//                  each of the raid's three privileges and under a number the game does not know; the categories only the server sends (16, 17, 20, 21, 24,
//                  122) are forged, and every other category is none of its business
//    the lines     world/group_info.h: the table of the info lines, their category and their FText, and what is recorded and what is our own wording
// ============================================================================
#include "world/group_chat.h"
#include "world/group_info.h"

#include <cstdio>
#include <cstdint>
#include <set>
#include <string>

using namespace aoc::worldd;
using group_chat::Place;
using group_chat::Reach;
using group_chat::Routing;
using Verdict = Routing::Verdict;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

namespace {

constexpr uint64_t kPartySay = 18, kPartyShout = 19, kRaidSay = 22, kRaidShout = 23, kSquadSay = 25, kSquadShout = 26;

Place none() { return Place{}; }

Place party(bool leader, bool member_shouts = true) {
    Place p;
    p.group = Place::Group::Party;
    p.leader = leader;
    p.party_member_shouts = member_shouts;
    return p;
}

/// A raid member: `in_squad` is whether he stands in one of its squads.
Place raid(bool leader, bool squad_leader, bool squad_shouts = true, uint64_t privilege = 2, bool in_squad = true) {
    Place p;
    p.group = Place::Group::Raid;
    p.leader = leader;
    p.in_squad = in_squad;
    p.squad_leader = squad_leader;
    p.squad_member_shouts = squad_shouts;
    p.raid_shout_privilege = privilege;
    return p;
}

bool delivers(const Routing& r, Reach reach) { return r.verdict == Verdict::Deliver && r.reach == reach; }
bool refuses(const Routing& r, const char* text) { return r.verdict == Verdict::Refuse && std::string(r.refusal) == text; }

void test_party_and_squad_say() {
    std::printf("18 and 25: the party; in a raid the sender's own squad\n");
    for (const uint64_t category : {kPartySay, kSquadSay}) {
        const std::string c = std::to_string(category);
        CHECK(delivers(group_chat::route(category, party(false)), Reach::WholeGroup), ("a party member's " + c + " reaches the whole party").c_str());
        CHECK(delivers(group_chat::route(category, party(true)), Reach::WholeGroup), ("the party leader's " + c + " reaches the whole party").c_str());
        CHECK(delivers(group_chat::route(category, party(false, false)), Reach::WholeGroup), ("a party member's " + c + " is no shout: the party's shout setting does not matter").c_str());
        CHECK(delivers(group_chat::route(category, raid(false, false)), Reach::OwnSquad), ("a raid member's " + c + " reaches his own squad only").c_str());
        CHECK(delivers(group_chat::route(category, raid(true, false)), Reach::OwnSquad), ("the raid leader's " + c + " reaches his own squad, not the raid").c_str());
        CHECK(delivers(group_chat::route(category, raid(false, false, true, 2, /*in_squad=*/false)), Reach::OwnSquad),
              ("a raid member who is in no squad is routed to his squad, which holds only him (" + c + ")").c_str());
        CHECK(refuses(group_chat::route(category, none()), "You are not in a party."), ("with no group, " + c + " is refused: You are not in a party.").c_str());
    }
}

void test_raid_say() {
    std::printf("22: the whole raid\n");
    CHECK(delivers(group_chat::route(kRaidSay, raid(false, false)), Reach::WholeGroup), "a raid member's 22 reaches the whole raid");
    CHECK(delivers(group_chat::route(kRaidSay, raid(true, false)), Reach::WholeGroup), "the raid leader's 22 reaches the whole raid");
    CHECK(delivers(group_chat::route(kRaidSay, raid(false, false, false, 2)), Reach::WholeGroup), "the shout settings do not matter to a say");
    CHECK(refuses(group_chat::route(kRaidSay, none()), "You are not in a raid."), "with no group, 22 is refused: You are not in a raid.");
    CHECK(refuses(group_chat::route(kRaidSay, party(true)), "You are not in a raid."), "in a party, 22 is refused: You are not in a raid.");
}

void test_party_and_squad_shout() {
    std::printf("19 and 26: as 18, when he may shout\n");
    for (const uint64_t category : {kPartyShout, kSquadShout}) {
        const std::string c = std::to_string(category);
        CHECK(delivers(group_chat::route(category, party(true, true)), Reach::WholeGroup), ("the party leader shouts (" + c + ") with the member shouts on").c_str());
        CHECK(delivers(group_chat::route(category, party(true, false)), Reach::WholeGroup), ("the party leader shouts (" + c + ") with the member shouts off").c_str());
        CHECK(delivers(group_chat::route(category, party(false, true)), Reach::WholeGroup), ("a party member shouts (" + c + ") while the party's member shouts are on").c_str());
        CHECK(refuses(group_chat::route(category, party(false, false)), "Only the party leader may shout in this party."),
              ("a party member's " + c + " is refused while the party's member shouts are off").c_str());
        CHECK(delivers(group_chat::route(category, raid(false, false, true)), Reach::OwnSquad), ("a raid member shouts (" + c + ") to his squad while his squad's member shouts are on").c_str());
        CHECK(refuses(group_chat::route(category, raid(false, false, false)), "Only the squad leader may shout in this squad."),
              ("a raid member's " + c + " is refused while his squad's member shouts are off").c_str());
        CHECK(delivers(group_chat::route(category, raid(false, true, false)), Reach::OwnSquad), ("a squad leader shouts (" + c + ") whatever his squad's setting").c_str());
        CHECK(delivers(group_chat::route(category, raid(true, false, false)), Reach::OwnSquad), ("the raid leader shouts (" + c + ") whatever his squad's setting").c_str());
        CHECK(refuses(group_chat::route(category, raid(false, false, true, 2, /*in_squad=*/false)), "Only the squad leader may shout in this squad."),
              ("a raid member in no squad has no squad shouts to use (" + c + ")").c_str());
        CHECK(refuses(group_chat::route(category, none()), "You are not in a party."), ("with no group, " + c + " is refused: You are not in a party.").c_str());
    }
}

void test_raid_shout() {
    std::printf("23: the whole raid, by the raid's shout privilege\n");
    CHECK(delivers(group_chat::route(kRaidShout, raid(false, false, false, group_chat::kShoutEverybody)), Reach::WholeGroup), "privilege 0: any raid member shouts to the whole raid");
    CHECK(delivers(group_chat::route(kRaidShout, raid(true, false, true, 1)), Reach::WholeGroup), "privilege 1: the raid leader shouts");
    CHECK(delivers(group_chat::route(kRaidShout, raid(false, true, true, 1)), Reach::WholeGroup), "privilege 1: a squad leader shouts");
    CHECK(refuses(group_chat::route(kRaidShout, raid(false, false, true, 1)), "Only the raid leader and the squad leaders may shout in this raid."),
          "privilege 1: a plain member is refused with the raid leader and squad leaders sentence");
    CHECK(delivers(group_chat::route(kRaidShout, raid(true, false, true, 2)), Reach::WholeGroup), "privilege 2: the raid leader shouts");
    CHECK(refuses(group_chat::route(kRaidShout, raid(false, true, true, 2)), "Only the raid leader may shout in this raid."), "privilege 2: a squad leader is refused: only the raid leader");
    CHECK(refuses(group_chat::route(kRaidShout, raid(false, false, true, 2)), "Only the raid leader may shout in this raid."), "privilege 2: a plain member is refused: only the raid leader");
    CHECK(refuses(group_chat::route(kRaidShout, raid(false, true, true, 3)), "Only the raid leader may shout in this raid."), "a privilege the game does not know (3) counts as 2: a squad leader is refused");
    CHECK(delivers(group_chat::route(kRaidShout, raid(true, false, true, 3)), Reach::WholeGroup), "a privilege the game does not know (3) counts as 2: the raid leader shouts");
    CHECK(refuses(group_chat::route(kRaidShout, raid(false, false, true, 0xFFFFFFFFull)), "Only the raid leader may shout in this raid."), "a far out of range privilege counts as 2 too");
    CHECK(refuses(group_chat::route(kRaidShout, none()), "You are not in a raid."), "with no group, 23 is refused: You are not in a raid.");
    CHECK(refuses(group_chat::route(kRaidShout, party(true)), "You are not in a raid."), "in a party, 23 is refused: You are not in a raid.");
}

void test_forged_and_other_categories() {
    std::printf("the server's own categories are forged when a client sends them; every other category is none of the routing's\n");
    const uint64_t forged[] = {16, 17, 20, 21, 24, 122};
    for (const uint64_t category : forged) {
        const std::string c = std::to_string(category);
        CHECK(group_chat::route(category, party(true)).verdict == Verdict::Forged, ("category " + c + " from a party leader is forged").c_str());
        CHECK(group_chat::route(category, raid(true, true)).verdict == Verdict::Forged, ("category " + c + " from a raid leader is forged").c_str());
        CHECK(group_chat::route(category, none()).verdict == Verdict::Forged, ("category " + c + " from a player with no group is forged").c_str());
        CHECK(group_chat::is_server_only(category) && !group_chat::is_group_line(category), ("category " + c + " is server only and no group line").c_str());
    }
    const uint64_t others[] = {0, 1, 9, 10, 15, 27, 31, 45, 49, 50, 54, 55, 121, 123, 124, 255};
    bool all_untouched = true;
    for (const uint64_t category : others) {
        const Routing r = group_chat::route(category, party(true));
        all_untouched = all_untouched && r.verdict == Verdict::NotGroup && !group_chat::is_group_line(category) && !group_chat::is_server_only(category);
    }
    CHECK(all_untouched, "say, tell, guild, the sysbroadcast line and every other category not named are NotGroup");
    std::set<uint64_t> lines;
    for (uint64_t category = 0; category < 256; ++category) {
        if (group_chat::is_group_line(category)) lines.insert(category);
    }
    CHECK(lines == (std::set<uint64_t>{18, 19, 22, 23, 25, 26}), "exactly 18, 19, 22, 23, 25 and 26 are group lines");
}

// ---- the info lines -------------------------------------------------------------------------------------------------------------------------------------------

using group_info::Line;

struct Expect {
    Line        line;
    const char* key;
    const char* text;
    uint8_t     category;
    bool        recorded;
    bool        named;
};

void test_info_table() {
    std::printf("the info lines: key, text, category and what is recorded\n");
    const Expect rows[] = {
        {Line::CreateParty,        "CreateParty",        "You've created a party!",                  16, true,  false},
        {Line::PlayerJoinedParty,  "PlayerJoinedParty",  "{0} has joined the party!",                16, true,  true},
        {Line::YouJoinedParty,     "YouJoinedParty",     "You have joined the party.",               16, false, false},
        {Line::PlayerJoinedRaid,   "PlayerJoinedRaid",   "{0} has joined the raid!",                 20, false, true},
        {Line::YouJoinedRaid,      "YouJoinedRaid",      "You have joined the raid.",                20, false, false},
        {Line::PlayerLeftParty,    "PlayerLeftParty",    "{0} has left the party.",                  16, false, true},
        {Line::PlayerLeftRaid,     "PlayerLeftRaid",     "{0} has left the raid.",                   20, true,  true},
        {Line::YouLeftParty,       "YouLeftParty",       "You have left the party.",                 16, true,  false},
        {Line::YouLeftRaid,        "YouLeftRaid",        "You have left the raid.",                  20, false, false},
        {Line::YouWereKickedParty, "YouWereKickedParty", "You have been removed from the party.",    16, false, false},
        {Line::YouWereKickedRaid,  "YouWereKickedRaid",  "You have been removed from the raid.",     20, false, false},
        {Line::NewPartyLeader,     "NewPartyLeader",     "{0} is now the party leader.",             16, true,  true},
        {Line::NewRaidLeader,      "NewRaidLeader",      "{0} is now the raid leader.",              20, false, true},
        {Line::PartyToRaid,        "PartyToRaid",        "Your party has been converted to a raid.", 20, true,  false},
        {Line::RaidToParty,        "RaidToParty",        "Your raid has been converted to a party.", 16, false, false},
        {Line::PartyDisbanded,     "PartyDisbanded",     "Your party has been disbanded.",           16, false, false},
        {Line::RaidDisbanded,      "RaidDisbanded",      "Your raid has been disbanded.",            20, true,  false},
    };
    bool table_ok = true;
    std::set<std::string> keys;
    size_t recorded = 0;
    for (const Expect& e : rows) {
        const group_info::Info& row = group_info::info(e.line);
        const bool same = std::string(row.key) == e.key && std::string(row.text) == e.text && row.category == e.category && row.recorded == e.recorded && row.has_name == e.named;
        if (!same) std::printf("    row %s differs from the table\n", e.key);
        table_ok = table_ok && same;
        keys.insert(e.key);
        if (e.recorded) ++recorded;
    }
    CHECK(table_ok, "every row has the key, the English text, the category (16 party, 20 raid) and the recorded flag the contract names");
    CHECK(keys.size() == 17 && recorded == 7, "17 distinct keys, 7 of them recorded (the 7 the game was seen to send)");
}

void test_info_text() {
    std::printf("the info lines' FText: a plain table entry, or an ordered format with the name as its one text argument\n");
    namespace repl = aoc::protocol::repl;
    const repl::TextValue plain = group_info::text_of(Line::YouLeftParty);
    CHECK(plain.history == repl::kTextHistoryBase && plain.flags == 8 && plain.ns == "UI" && plain.key == "YouLeftParty" && plain.source == "You have left the party." &&
              plain.parts.empty(),
          "a line with no name is a plain text: flags 8, history 0, namespace UI, the key, the English text");
    const repl::TextValue named = group_info::text_of(Line::PlayerLeftRaid, "Tavin");
    CHECK(named.history == repl::kTextHistoryOrderedFormat && named.flags == 1 && named.parts.size() == 2, "a line with a name is an ordered format: flags 1, history 2, the format and one argument");
    if (named.parts.size() == 2) {
        const repl::TextValue& format = named.parts[0];
        const repl::TextValue& argument = named.parts[1];
        CHECK(format.history == repl::kTextHistoryBase && format.flags == 8 && format.ns == "UI" && format.key == "PlayerLeftRaid" && format.source == "{0} has left the raid.",
              "the format is the plain table entry with {0}");
        CHECK(argument.history == repl::kTextHistoryNone && argument.flags == 2 && argument.has_string && argument.source == "Tavin" && argument.parts.empty(),
              "the argument is the name: flags 2, history None, a string");
    }
    const repl::TextValue no_name_given = group_info::text_of(Line::NewPartyLeader);
    CHECK(no_name_given.history == repl::kTextHistoryOrderedFormat && no_name_given.parts.size() == 2 && no_name_given.parts[1].source.empty(),
          "a line that wants a name and is given none still has its one argument (empty)");
    const repl::TextValue ignored_name = group_info::text_of(Line::CreateParty, "Tavin");
    CHECK(ignored_name == group_info::text_of(Line::CreateParty), "a name given to a line that has none changes nothing");
}

}  // namespace

int main() {
    test_party_and_squad_say();
    test_raid_say();
    test_party_and_squad_shout();
    test_raid_shout();
    test_forged_and_other_categories();
    test_info_table();
    test_info_text();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
