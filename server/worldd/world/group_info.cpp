// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/group_info.cpp: the info lines' table and their FText (see world/group_info.h)
// ============================================================================
#include "world/group_info.h"

#include <array>

namespace aoc::worldd::group_info {

namespace repl = ::aoc::protocol::repl;

namespace {

constexpr uint8_t kParty = 16, kRaid = 20;   // the chat category of a party's info line and of a raid's

// In the order of `Line`.  `recorded` is true where the game was seen to send exactly this key and text; a row with false is our own wording in the
// game's style (no recording shows that event), and its key is our own.
constexpr std::array<Info, 23> kLines = {{
    {"CreateParty",        "You've created a party!",                   kParty, true,  false},
    {"PlayerJoinedParty",  "{0} has joined the party!",                 kParty, true,  true},
    {"YouJoinedParty",     "You have joined the party.",                kParty, false, false},   // our wording
    {"PlayerJoinedRaid",   "{0} has joined the raid!",                  kRaid,  false, true},    // our wording
    {"YouJoinedRaid",      "You have joined the raid.",                 kRaid,  false, false},   // our wording
    {"PlayerLeftParty",    "{0} has left the party.",                   kParty, false, true},    // our wording
    {"PlayerLeftRaid",     "{0} has left the raid.",                    kRaid,  true,  true},
    {"YouLeftParty",       "You have left the party.",                  kParty, true,  false},
    {"YouLeftRaid",        "You have left the raid.",                   kRaid,  false, false},   // our wording
    {"YouWereKickedParty", "You have been removed from the party.",     kParty, false, false},   // our wording
    {"YouWereKickedRaid",  "You have been removed from the raid.",      kRaid,  false, false},   // our wording
    {"NewPartyLeader",     "{0} is now the party leader.",              kParty, true,  true},
    {"NewRaidLeader",      "{0} is now the raid leader.",               kRaid,  false, true},    // our wording
    {"PartyToRaid",        "Your party has been converted to a raid.",  kRaid,  true,  false},
    {"RaidToParty",        "Your raid has been converted to a party.",  kParty, false, false},   // our wording
    {"PartyDisbanded",     "Your party has been disbanded.",            kParty, false, false},   // our wording
    {"RaidDisbanded",      "Your raid has been disbanded.",             kRaid,  true,  false},
    {"NewMasterLooter",    "{0} is now the master looter.",             kParty, false, true},    // our wording
    {"NewMasterLooter",    "{0} is now the master looter.",             kRaid,  false, true},    // our wording
    {"LootRulesChanged",   "The loot rules have been changed.",         kParty, false, false},   // our wording
    {"LootRulesChanged",   "The loot rules have been changed.",         kRaid,  false, false},   // our wording
    {"LootRulesDeclined",  "The loot rule change was declined.",        kParty, false, false},   // our wording
    {"LootRulesDeclined",  "The loot rule change was declined.",        kRaid,  false, false},   // our wording
}};

/// The game's flags of the three texts: the table entry (Immutable), the composed text (Transient) and a name put into it (CultureInvariant).
constexpr uint32_t kTableEntryFlags = 8, kComposedFlags = 1, kNameFlags = 2;

repl::TextValue table_entry(const Info& row) {
    repl::TextValue t;
    t.flags = kTableEntryFlags;
    t.history = repl::kTextHistoryBase;
    t.ns = "UI";
    t.key = row.key;
    t.source = row.text;
    return t;
}

}  // namespace

const Info& info(Line line) { return kLines[static_cast<size_t>(line)]; }

repl::TextValue text_of(Line line, const std::string& name) {
    const Info& row = info(line);
    repl::TextValue source = table_entry(row);
    if (!row.has_name) return source;
    repl::TextValue argument;
    argument.flags = kNameFlags;
    argument.history = repl::kTextHistoryNone;
    argument.has_string = true;
    argument.source = name;
    repl::TextValue composed;
    composed.flags = kComposedFlags;
    composed.history = repl::kTextHistoryOrderedFormat;
    composed.parts.push_back(std::move(source));
    composed.parts.push_back(std::move(argument));
    return composed;
}

}  // namespace aoc::worldd::group_info
