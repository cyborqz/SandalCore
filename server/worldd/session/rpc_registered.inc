// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/rpc_registered.inc: the features of PlayerSession that register client calls (see session/rpc_table.h)
//  One line per feature: AOC_RPC_FEATURE(<feature>) names the function PlayerSession::register_<feature>_rpcs(RpcTable&), which the feature defines in its own file.  A new
//  feature adds its line at the END. Two branches that add a line at the same time both keep it (the merge=union rule of .gitattributes), so this list does not conflict.  The
//  order of the lines does not matter.
// ============================================================================
AOC_RPC_FEATURE(core)
AOC_RPC_FEATURE(combat)
AOC_RPC_FEATURE(abilities)
AOC_RPC_FEATURE(mounts)
AOC_RPC_FEATURE(movement)
AOC_RPC_FEATURE(items)
AOC_RPC_FEATURE(talents)
AOC_RPC_FEATURE(requests)
AOC_RPC_FEATURE(interact)
AOC_RPC_FEATURE(vendors)
AOC_RPC_FEATURE(craft)
AOC_RPC_FEATURE(processing)
AOC_RPC_FEATURE(dialogue)
AOC_RPC_FEATURE(quests)
AOC_RPC_FEATURE(nodes)
// Node citizenship: contributed by MrJambix in #19.
AOC_RPC_FEATURE(citizenship)
AOC_RPC_FEATURE(citizenship_gm)
AOC_RPC_FEATURE(node_taxes)
AOC_RPC_FEATURE(warehouse)
AOC_RPC_FEATURE(respawn)
AOC_RPC_FEATURE(handin)
AOC_RPC_FEATURE(gather)
AOC_RPC_FEATURE(foliage)
AOC_RPC_FEATURE(pets)
AOC_RPC_FEATURE(chests)
AOC_RPC_FEATURE(chat)
AOC_RPC_FEATURE(ignore)
AOC_RPC_FEATURE(emotes)
// Node citizenship: contributed by MrJambix in #19.
AOC_RPC_FEATURE(node_inventory)
AOC_RPC_FEATURE(buy_orders)
AOC_RPC_FEATURE(reputation)
AOC_RPC_FEATURE(node_buildings)
AOC_RPC_FEATURE(party)
AOC_RPC_FEATURE(friends)
AOC_RPC_FEATURE(resurrect)
AOC_RPC_FEATURE(stance)
AOC_RPC_FEATURE(duels)   // #23 (MrJambix)
AOC_RPC_FEATURE(guild)   // social, step 9
AOC_RPC_FEATURE(raid)
AOC_RPC_FEATURE(mail)
AOC_RPC_FEATURE(market)
AOC_RPC_FEATURE(trade)
AOC_RPC_FEATURE(gmtools)   // the client's own GM console calls that keep a tester alive
AOC_RPC_FEATURE(commissions)   // the commission boards
AOC_RPC_FEATURE(crate_sell)    // construction and commodity crate selling
AOC_RPC_FEATURE(mayoral)   // the mayor's commissions
AOC_RPC_FEATURE(guild_wars)   // guild war history, stats and GM controls
AOC_RPC_FEATURE(group_loot)   // the loot rules of a group: the vote on a change, the box, the master looter
AOC_RPC_FEATURE(crates)   // personal storage crate fetch, pack and unpack
AOC_RPC_FEATURE(loot_roll)    // the group's loot rolls: the click that starts one, a member's answer
