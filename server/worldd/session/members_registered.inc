// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members_registered.inc: the member fragments of the features added after the split
//  A new feature of PlayerSession puts its declarations (public accessors, private functions, data members) into a file of its own, session/members/<feature>.inc, and adds ONE
//  line here at the END: #include "session/members/<feature>.inc".  The file is included at the end of the class, so its members come after all the older ones; it sets its
//  own `public:` and `private:` and ends with `private:`.  Two branches that add a line at the same time both keep it (the merge=union rule of .gitattributes), so this list does
//  not conflict.  The order of the lines does not matter.
// ============================================================================
#include "session/members/gather.inc"
#include "session/members/craft.inc"
#include "session/members/move_ack.inc"
#include "session/members/pets.inc"
#include "session/members/based_move.inc"
#include "session/members/view_phases.inc"
#include "session/members/presence.inc"
#include "session/members/chests.inc"
// Node citizenship: contributed by MrJambix in #19.
#include "session/members/citizenship.inc"
#include "session/members/node_taxes.inc"
#include "session/members/surface_move.inc"
#include "session/members/chat.inc"
#include "session/members/ignore.inc"
#include "session/members/emotes.inc"
// Node citizenship: contributed by MrJambix in #19.
#include "session/members/node_inventory.inc"
#include "session/members/buy_orders.inc"
#include "session/members/reputation.inc"
#include "session/members/node_xp.inc"
#include "session/members/node_boons.inc"
#include "session/members/node_buildings.inc"
#include "session/members/party.inc"
#include "session/members/friends.inc"
#include "session/members/gm_admin.inc"
#include "session/members/shown.inc"
#include "session/members/fishing.inc"
#include "session/members/certification.inc"
#include "session/members/saga.inc"
#include "session/members/party_stats.inc"
#include "session/members/sites.inc"
#include "session/members/resurrect.inc"
#include "session/members/stance.inc"
#include "session/members/pvp.inc"   // #23 (MrJambix)
#include "session/members/duels.inc"   // #23 (MrJambix)
#include "session/members/guild.inc"
#include "session/members/raid.inc"
#include "session/members/mail.inc"
#include "session/members/market.inc"
#include "session/members/trade.inc"
#include "session/members/destiny.inc"
#include "session/members/commissions.inc"
#include "session/members/mayoral.inc"
#include "session/members/quest_events.inc"
#include "session/members/destiny_events.inc"
#include "session/members/vendor_window.inc"
#include "session/members/gm_tools.inc"
#include "session/members/crates.inc"
#include "session/members/crate_sell.inc"
#include "session/members/sport.inc"
#include "session/members/group_loot.inc"
#include "session/members/loot_roll.inc"
#include "session/members/xp_luck.inc"
