// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/group_chat.cpp: the routing of a party, raid or squad line (see world/group_chat.h)
// ============================================================================
#include "world/group_chat.h"

namespace aoc::worldd::group_chat {

namespace {

Routing deliver(Reach reach) {
    Routing r;
    r.verdict = Routing::Verdict::Deliver;
    r.reach = reach;
    return r;
}

Routing refuse(const char* text) {
    Routing r;
    r.verdict = Routing::Verdict::Refuse;
    r.refusal = text;
    return r;
}

constexpr const char* kNoParty = "You are not in a party.";
constexpr const char* kNoRaid = "You are not in a raid.";

/// 18 and 25: the party; in a raid, the sender's own squad.
Routing say(const Place& p) {
    if (p.group == Place::Group::None) return refuse(kNoParty);
    return deliver(p.group == Place::Group::Raid ? Reach::OwnSquad : Reach::WholeGroup);
}

/// 19 and 26: as `say`, when he may shout.
Routing party_or_squad_shout(const Place& p) {
    if (p.group == Place::Group::None) return refuse(kNoParty);
    if (p.group == Place::Group::Party) {
        if (p.leader || p.party_member_shouts) return deliver(Reach::WholeGroup);
        return refuse("Only the party leader may shout in this party.");
    }
    if (p.leader || p.squad_leader || (p.in_squad && p.squad_member_shouts)) return deliver(Reach::OwnSquad);
    return refuse("Only the squad leader may shout in this squad.");
}

/// 23: the whole raid, by the raid's shout privilege.
Routing raid_shout(const Place& p) {
    if (p.group != Place::Group::Raid) return refuse(kNoRaid);
    if (p.raid_shout_privilege == kShoutEverybody) return deliver(Reach::WholeGroup);
    if (p.raid_shout_privilege == kShoutSquadLeaders) {
        if (p.leader || p.squad_leader) return deliver(Reach::WholeGroup);
        return refuse("Only the raid leader and the squad leaders may shout in this raid.");
    }
    if (p.leader) return deliver(Reach::WholeGroup);   // the raid leader only: 2, and any number the game does not know
    return refuse("Only the raid leader may shout in this raid.");
}

}  // namespace

bool is_group_line(uint64_t category) {
    return category == kGroupSay || category == kGroupShout || category == kRaidSay || category == kRaidShout || category == kSquadSay || category == kSquadShout;
}

bool is_server_only(uint64_t category) {
    return category == kGroupInfo || category == kGroupLeaderSay || category == kRaidInfo || category == kRaidLeaderSay || category == kSquadLeaderSay ||
           category == kLootRoll;
}

Routing route(uint64_t category, const Place& sender) {
    switch (category) {
        case kGroupSay:
        case kSquadSay: return say(sender);
        case kGroupShout:
        case kSquadShout: return party_or_squad_shout(sender);
        case kRaidSay:
            if (sender.group != Place::Group::Raid) return refuse(kNoRaid);
            return deliver(Reach::WholeGroup);
        case kRaidShout: return raid_shout(sender);
        default: break;
    }
    Routing r;
    if (is_server_only(category)) r.verdict = Routing::Verdict::Forged;
    return r;
}

}  // namespace aoc::worldd::group_chat
