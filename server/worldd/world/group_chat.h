// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/group_chat.h  (social: party, raid and squad chat)
//
//  Who reads a line a player types for his group, or why nobody does.  The routing knows no session: it is given the client's chat category, where
//  the sender stands in his group and what the group allows, and it answers with who reads the line (the whole group, or his own squad) or with the one
//  sentence the sender is told.  The session (session/player_group_chat.cpp) looks the readers up and sends.
//
//  What the client sends: 18 party, 22 raid, 25 squad, and the shouts 19 party, 23 raid, 26 squad.  It never sends a leader's category (17, 21, 24), and
//  its chat window has no tab, prefix or colour for those: a server never makes one.
//    18, 25   the party; in a raid the sender's own squad (a raid member who is in no squad reads his own line only)
//    22       the whole raid
//    19, 26   as 18, when he may shout: in a party the leader always and a member while the party's member shouts are on; in a raid the raid leader and
//             the leader of his squad always and a member while his squad's member shouts are on
//    23       as 22, when he may shout: the raid's privilege 0 lets everybody, 1 the squad leaders and the raid leader, 2 the raid leader only; a number the
//             game does not know counts as 2
//  The info lines (16, 20) and the roll lines (122) are the server's: a client that sends one is refused, so that no player can fake a line of the group's own.
//  Any other category is none of this module's.
// ============================================================================
#pragma once

#include <cstdint>

namespace aoc::worldd::group_chat {

/// The client's chat categories (EChatCategory) this module names.
inline constexpr uint64_t kGroupInfo = 16, kGroupLeaderSay = 17, kGroupSay = 18, kGroupShout = 19;
inline constexpr uint64_t kRaidInfo = 20, kRaidLeaderSay = 21, kRaidSay = 22, kRaidShout = 23;
inline constexpr uint64_t kSquadLeaderSay = 24, kSquadSay = 25, kSquadShout = 26;
inline constexpr uint64_t kLootRoll = 122;

/// ERaidShoutPrivilege: who may shout to the whole raid.
inline constexpr uint64_t kShoutEverybody = 0, kShoutSquadLeaders = 1, kShoutRaidLeaderOnly = 2;

/// Where the sender stands and what his group allows: the facts the routing reads, filled in by the session from the group as it is when the line is handled.
struct Place {
    enum class Group : uint8_t { None, Party, Raid };
    Group    group = Group::None;
    bool     leader = false;               // the party leader, or the raid leader
    bool     in_squad = false;             // a raid member who stands in one of the raid's squads
    bool     squad_leader = false;         // ... and leads it
    bool     party_member_shouts = true;   // the party's "Enable Party Member Shouts"
    bool     squad_member_shouts = true;   // the sender's own squad's member shouts
    uint64_t raid_shout_privilege = kShoutRaidLeaderOnly;
};

/// Who reads a delivered line (the sender always reads his own, once).
enum class Reach : uint8_t {
    WholeGroup,   // every member of the sender's party or raid
    OwnSquad,     // the members of the sender's own squad of a raid (a sender in no squad: himself alone)
};

struct Routing {
    enum class Verdict : uint8_t {
        NotGroup,   // not a category of this module: the session handles it as before
        Deliver,    // `reach` reads it
        Refuse,     // nobody reads it; the sender is told `refusal` and nothing else
        Forged,     // a category only the server sends (an info, leader or roll line): nobody reads it, the sender neither; the session logs it
    };
    Verdict     verdict = Verdict::NotGroup;
    Reach       reach = Reach::WholeGroup;   // Deliver
    const char* refusal = "";                // Refuse: the text of the one system line the sender is told
};

/// True for a category a client sends to its group, a shout included (18, 19, 22, 23, 25, 26).
bool is_group_line(uint64_t category);
/// True for a category only the server sends to a group (16, 17, 20, 21, 24, 122).
bool is_server_only(uint64_t category);

/// The routing of one line.
Routing route(uint64_t category, const Place& sender);

}  // namespace aoc::worldd::group_chat
