// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/group_info.h  (social: what the group reads when its members come and go)
//
//  The info lines of a party and a raid: who joined, who left, who leads now, that the party became a raid, that the group was disbanded.  They are not
//  chat lines: the game shows them as callouts (items of the PlayerController's CalloutQueueReplication, callout type 4) whose words are the item's
//  TextMessage, and the client files them in its chat window under the item's ChatCategory: 16 for a party, 20 for a raid.
//
//  A text is the game's string table "UI" entry, so a line has a key and an English text.  The ones with a player's name in them are an ordered format,
//  "{0} has joined the party!" with the name as its one text argument (repl::TextValue, history 2).
//
//  Recorded: the lines the game was seen to send.  The others are our own wording in the game's style, because no recording shows that event: the
//  `recorded` flag of each row says which is which, and the key of such a line is our own.
// ============================================================================
#pragma once

#include "protocol/repl/value.h"

#include <cstdint>
#include <string>

namespace aoc::worldd::group_info {

enum class Line : uint8_t {
    CreateParty,          // recorded: the leader, when the first invited player accepts
    PlayerJoinedParty,    // recorded
    YouJoinedParty,       // our wording
    PlayerJoinedRaid,     // our wording
    YouJoinedRaid,        // our wording
    PlayerLeftParty,      // our wording (a party member leaves, logs out or is kicked)
    PlayerLeftRaid,       // recorded
    YouLeftParty,         // recorded
    YouLeftRaid,          // our wording
    YouWereKickedParty,   // our wording
    YouWereKickedRaid,    // our wording
    NewPartyLeader,       // recorded
    NewRaidLeader,        // our wording
    PartyToRaid,          // recorded
    RaidToParty,          // our wording
    PartyDisbanded,       // our wording
    RaidDisbanded,        // recorded
    NewPartyMasterLooter,       // our wording
    NewRaidMasterLooter,        // our wording
    PartyLootRulesChanged,      // our wording
    RaidLootRulesChanged,       // our wording
    PartyLootRulesDeclined,     // our wording
    RaidLootRulesDeclined,      // our wording
};

/// One row of the table: the string table key, the English text ("{0}" where the player's name goes), the chat category the client files it under, whether the
/// game was seen to send exactly this line, and whether it carries a name.
struct Info {
    const char* key;
    const char* text;
    uint8_t     category;   // 16 party, 20 raid
    bool        recorded;
    bool        has_name;
};

/// The row of `line`.
const Info& info(Line line);

/// The FText of `line`: a plain text of the "UI" table, or for a line with a name an ordered format whose one argument is `name`.
protocol::repl::TextValue text_of(Line line, const std::string& name = std::string());

}  // namespace aoc::worldd::group_info
