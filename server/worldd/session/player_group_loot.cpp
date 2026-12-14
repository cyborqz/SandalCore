// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_group_loot.cpp  (social: how a group shares the loot of a kill)
//
//  The session's side of the loot rules (world/group_loot.h), the vote (world/loot_vote.h) and the claims on a corpse's stacks (world/loot_claim.h).
//
//  Who gets a corpse.  When a creature dies the aftermath asks share_loot() once, before it rolls the loot.  The players who fought it are sides: a group as it stands at the
//  death, or a player without one; the side with the most damage gets the corpse (pick_side).  A player alone, or a group of one, keeps what the game always gave: the corpse is his,
//  with no rules.  A group of two or more shares it by its rules: every member who fought, and every member in the world within 300 m of the corpse (x and y), may open it, and the
//  stacks are held by the turn, the master looter or no one (decide()); the group's turn moves on by one for a corpse that has a stack that goes by turn.  The corpse keeps the
//  members' character GUIDs and the times, not the group: it outlives the group, its sessions and the member whose turn it was.  A creature killed by more than one side gives the
//  corpse to the winning side alone: the others keep their experience and quest credit and have no prompt and no window.  A game master's kill, a huntable creature, a pile and a fish
//  never come here.
//
//  The window and the take.  The game's loot window lists only the stacks the player may take (a slot whose check is on and whose list does not name him is left out) and closes itself when
//  it lists none; so a window is open only while something in it is the player's.  He opens a corpse when a stack of it is his (loot_slots_listed): the payload then carries every stack, with
//  his GUID on the ones he may take and the holder's on the others, which the client hides; when none is his, nothing is sent, the server holds no window of his and he reads one system
//  line.  A take of a stack that is not the taker's is skipped like any bad event, and when nothing is left of the request he reads one system line.  A stack one player takes leaves the
//  open windows of the other players at the corpse; a window with nothing left in what its client lists is closed, as the last take closes them all (the corpse stays unless it is emptied; what the
//  client lists is what the last payload listed, loot_window_lists); the windows are found from a list of the sessions that opened each corpse, not by looking at every session.
//
//  The calls.  The leader's change of the party's or the raid's loot rules (992, 993) starts a vote; the others are asked (ClientRequestGroupLootAllocationMethodsApproval) and answer
//  with 406 or 768; 80% of the members make it pass.  The leader's "Use Party Loot Rules" box (892) and his choice of the master looter (871) take effect at once.  The result of a vote and
//  a new master looter are info lines of the group (session/player_group_lines.cpp).  The vote lives in the group and is ticked by the sessions of its members: when the group goes the
//  vote goes with it.  Nothing here is saved.
// ============================================================================
#include "session/player_session.h"

#include "protocol/repl/rpc_fields.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
namespace gl = group_loot;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

/// 300 m: the players of a group within this distance (x and y) of a corpse may open it, whether or not they hit the creature.
constexpr double kShareRangeCm = 30000.0;

/// The words of a name for the log: control characters out, at most 40 characters.
std::string shown(const std::string& text) {
    std::string out = text.substr(0, 40);
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
    }
    return out;
}

char fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool same_name(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return fold(x) == fold(y); });
}

/// The character GUID of a session as the loot code reads it.
gl::Guid guid_words(const std::array<uint32_t, 4>& g) { return gl::Guid{g[0], g[1], g[2], g[3]}; }

/// The eight numbers of the Methods parameter of a client call (the default rule, then Common to Artifact); nullopt when the call does not decode.
std::optional<std::array<uint64_t, 8>> read_methods(const repl::ClientRpc& rpc) {
    if (!rpc.call.decoded) return std::nullopt;
    static const char* const kNames[8] = {"Methods.DefaultLootAllocationMethod",   "Methods.CommonLootAllocationMethod",    "Methods.UncommonLootAllocationMethod",
                                          "Methods.RareLootAllocationMethod",      "Methods.HeroicLootAllocationMethod",    "Methods.EpicLootAllocationMethod",
                                          "Methods.LegendaryLootAllocationMethod", "Methods.ArtifactLootAllocationMethod"};
    std::array<uint64_t, 8> out{};
    for (size_t i = 0; i < out.size(); ++i) {
        const auto v = repl::rpcf::uint_or(repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, kNames[i]), 0);
        if (!v) return std::nullopt;
        out[i] = *v;
    }
    return out;
}

/// The rules the eight numbers make, and whether the game knows every one of them (a number that does not fit a byte is none it knows).
gl::Rules rules_of(const std::array<uint64_t, 8>& m, bool& known) {
    gl::Rules r;
    known = true;
    for (const uint64_t v : m) known = known && v <= 255;
    r.default_rule = static_cast<uint8_t>(m[0] & 0xff);
    for (size_t i = 0; i < gl::kRarities; ++i) r.by_rarity[i] = static_cast<uint8_t>(m[1 + i] & 0xff);
    known = known && gl::valid(r);
    return r;
}

/// The sessions that have opened the loot of each corpse and not closed it: (the world, the corpse's actor id) to the players.  A session is found here only to be asked
/// whether its window is still that corpse's; a session that is gone has taken itself out (forget_group_loot).
std::map<std::pair<const void*, uint64_t>, std::vector<PlayerSession*>>& watchers() {
    static std::map<std::pair<const void*, uint64_t>, std::vector<PlayerSession*>> list;
    return list;
}

/// The words of a side for the death line.
std::string side_words(const gl::Side& side, const combat::LootDeath& death) {
    if (side.group == 0) return "player " + std::to_string(death.fighters[side.fighters.front()].pawn);
    return "a group of " + std::to_string(side.fighters.size()) + " fighter(s)";
}

}  // namespace

// ---- the settings and the vote ----------------------------------------------------------------------------------------------------

double PlayerSession::loot_vote_seconds(Clock::time_point now) { return std::chrono::duration<double>(now.time_since_epoch()).count(); }

void PlayerSession::refuse_loot_change(const char* text) {
    send_party_line(*this, text);
    if (party_group_) send_party_settings(*this, *party_group_);   // (his window has changed: it goes back to what the group holds; nobody else is told)
}

void PlayerSession::send_loot_settings(PartyGroup& group, const char* what) {
    send_party_frame(group, what);
    send_party_settings(group);
}

void PlayerSession::end_loot_vote(PartyGroup& group) { group.loot_vote.reset(); }

void PlayerSession::finish_loot_vote(PartyGroup& group, gl::Vote::Outcome outcome) {
    if (!group.loot_vote) return;
    const gl::Rules proposed = group.loot_vote->proposed();
    const bool raid = group.loot_vote_raid;
    group.loot_vote.reset();   // (before anything is sent: the vote is over whatever the sends find)
    const std::vector<PlayerSession*> members = group.members;
    if (outcome == gl::Vote::Outcome::Passed) {
        (raid ? group.loot_raid : group.loot_party) = proposed;
        send_loot_settings(group, "the loot rules changed");
        announce_all(members, raid ? group_info::Line::RaidLootRulesChanged : group_info::Line::PartyLootRulesChanged);
        spdlog::info("[party] the {}'s loot rules were changed by a vote of {} member(s)", raid ? "raid" : "party", members.size());
    } else {
        send_party_settings(group);   // (the leader's open settings window still shows the rules he picked: it goes back to what the group holds, as an accepted vote's goes to the new rules)
        announce_all(members, raid ? group_info::Line::RaidLootRulesDeclined : group_info::Line::PartyLootRulesDeclined);
        spdlog::info("[party] the vote on the {}'s loot rules failed ({} member(s))", raid ? "raid" : "party", members.size());
    }
}

void PlayerSession::loot_vote_member_left(PartyGroup& group, const std::array<uint32_t, 4>& who) {
    if (!group.loot_vote) return;
    if (group.loot_vote->leader() == guid_words(who)) {   // the leader is gone: the leader changed, and a vote of the old leader's ends with him
        end_loot_vote(group);
        return;
    }
    const gl::Vote::Outcome outcome = group.loot_vote->member_left(guid_words(who));
    if (outcome != gl::Vote::Outcome::Running) finish_loot_vote(group, outcome);
}

void PlayerSession::run_group_loot(Connection& conn, Clock::time_point now) {
    run_loot_rolls(conn, now);   // (the group's rolls and this player's loot window: session/player_loot_roll.cpp)
    if (!party_group_ || !party_group_->loot_vote) return;
    const gl::Vote::Outcome outcome = party_group_->loot_vote->tick(loot_vote_seconds(now));
    if (outcome != gl::Vote::Outcome::Running) finish_loot_vote(*party_group_, outcome);
}

void PlayerSession::on_loot_rules_proposed(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now, bool raid_call) {
    (void)conn;
    if (!within_budget(group_loot_setting_budget_, "a loot rules change", now)) return;
    const auto methods = read_methods(rpc);
    if (!methods) {
        if (++party_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[party] {}: a loot rules change does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    PartyGroup* group = party_group_;
    if (!group) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: a loot rules change while it is in no group is ignored", name());
        return;
    }
    if (group->raid != raid_call) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: the {}'s loot rules change while the group is a {} is ignored", name(), raid_call ? "raid" : "party", group->raid ? "raid" : "party");
        return;
    }
    const auto& mine = pb_.setup().character_guid;
    if (group->leader_guid != std::array<uint32_t, 4>{mine[0], mine[1], mine[2], mine[3]}) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: a loot rules change while it is not the leader is refused", name());
        refuse_loot_change(raid_call ? "Only the raid leader may change the loot rules." : "Only the party leader may change the loot rules.");
        return;
    }
    bool known = false;
    const gl::Rules proposed = rules_of(*methods, known);
    if (!known) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: loot rules the game does not know (default {}, rarities {} {} {} {} {} {} {}) are refused", name(), (*methods)[0], (*methods)[1],
                    (*methods)[2], (*methods)[3], (*methods)[4], (*methods)[5], (*methods)[6], (*methods)[7]);
        send_party_settings(*this, *group);
        return;
    }
    if (proposed == (raid_call ? group->loot_raid : group->loot_party)) return;   // (the same rules as held: nothing happens)
    if (group->loot_vote) {
        send_party_line(*this, "A loot rule change is already being voted on.");
        return;
    }
    std::vector<gl::Guid> asked;
    std::vector<PlayerSession*> others;
    for (PlayerSession* member : group->members) {
        if (!member || member == this) continue;
        asked.push_back(guid_words(member->pb_.setup().character_guid));
        others.push_back(member);
    }
    group->loot_vote.emplace(proposed, guid_words(mine), std::move(asked), loot_vote_seconds(now));
    group->loot_vote_raid = raid_call;
    spdlog::log(level_for(party_logged_, 20), "[party] {}: proposes new loot rules for the {} ({} other member(s) asked)", name(), raid_call ? "raid" : "party", others.size());
    if (group->loot_vote->outcome() != gl::Vote::Outcome::Running) {   // alone in the group: it counts at once
        finish_loot_vote(*group, group->loot_vote->outcome());
        return;
    }
    const std::string leader_name = name();
    for (PlayerSession* member : others) {
        Connection* c = member->chat_entry_.connection;
        if (!c || member->finished_ || member->failed_) continue;
        member->queue("ClientRequestGroupLootAllocationMethodsApproval",
                      [leader_name, proposed](bootstrap::PlayerBootstrap& pb) { return pb.loot_vote_request(leader_name, proposed); }, *c);
    }
}

void PlayerSession::on_loot_vote_answer(const repl::ClientRpc& rpc, Clock::time_point now, bool yes) {
    if (!within_budget(group_loot_vote_budget_, "a loot vote answer", now)) return;
    const auto methods = read_methods(rpc);
    if (!methods) {
        if (++party_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[party] {}: a loot vote answer does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    if (!party_group_ || !party_group_->loot_vote) return;   // (a window left open after the vote ended still answers: nothing is said)
    bool known = false;
    const gl::Rules rules = rules_of(*methods, known);
    if (!known) return;   // (rules the game does not know cannot be the ones asked)
    const gl::Vote::Answered answered = party_group_->loot_vote->answer(guid_words(pb_.setup().character_guid), yes, rules);
    if (!answered.counted) return;
    spdlog::log(level_for(party_logged_, 20), "[party] {}: answers {} to the loot rules vote", name(), yes ? "yes" : "no");
    if (answered.outcome != gl::Vote::Outcome::Running) finish_loot_vote(*party_group_, answered.outcome);
}

void PlayerSession::on_loot_use_party_rules(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    if (!within_budget(group_loot_setting_budget_, "a loot rules box", now)) return;
    std::optional<bool> on;
    if (rpc.call.decoded) on = repl::rpcf::bool_or(repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "bOverridePartyLootSettings"), false);
    if (!on) {
        if (++party_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[party] {}: a ServerSetOverridePartyLootSettings does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    PartyGroup* group = party_group_;
    if (!group || !group->raid) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: the use-party-rules box outside a raid is ignored", name());
        return;
    }
    const auto& mine = pb_.setup().character_guid;
    if (group->leader_guid != std::array<uint32_t, 4>{mine[0], mine[1], mine[2], mine[3]}) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: the use-party-rules box while it is not the raid leader is refused", name());
        refuse_loot_change("Only the raid leader may change the loot rules.");
        return;
    }
    if (group->loot_use_party == *on) return;
    group->loot_use_party = *on;
    send_loot_settings(*group, "the raid's use of the party's loot rules changed");
    spdlog::log(level_for(party_logged_, 20), "[party] {}: {} the raid's use of the party's loot rules", name(), *on ? "sets" : "clears");
}

void PlayerSession::on_loot_master(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)conn;
    if (!within_budget(group_loot_setting_budget_, "a master looter choice", now)) return;
    std::optional<std::string> sent;
    if (rpc.call.decoded) {
        const repl::Value* value = repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "MasterLooterName");
        const std::string* text = value ? value->get_if<std::string>() : nullptr;
        sent = text ? *text : std::string();
    }
    if (!sent) {
        if (++party_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[party] {}: a ServerSetGroupMasterLooter does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    PartyGroup* group = party_group_;
    if (!group) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: a master looter choice while it is in no group is ignored", name());
        return;
    }
    const auto& mine = pb_.setup().character_guid;
    if (group->leader_guid != std::array<uint32_t, 4>{mine[0], mine[1], mine[2], mine[3]}) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: a master looter choice while it is not the leader is refused", name());
        refuse_loot_change(group->raid ? "Only the raid leader may change the loot rules." : "Only the party leader may change the loot rules.");
        return;
    }
    PlayerSession* target = nullptr;
    for (PlayerSession* member : group->members) {
        if (member && same_name(member->name(), *sent)) target = member;
    }
    if (!target) {
        spdlog::log(level_for(party_refused_logged_), "[party] {}: the master looter {}, who is not in the group, is refused", name(), shown(*sent));
        send_party_line(*this, shown(*sent) + " is not in your group.");
        Connection* c = chat_entry_.connection;
        if (c && !finished_ && !failed_) {
            const std::array<uint32_t, 4> master = group->master_looter_guid;
            queue("ClientUpdatePartyMasterLooter", [master](bootstrap::PlayerBootstrap& pb) { return pb.master_looter_update(master); }, *c);   // (his list goes back to the master looter it was)
        }
        return;
    }
    const std::array<uint32_t, 4> chosen = target->pb_.setup().character_guid;
    if (group->master_looter_guid == chosen) return;
    group->master_looter_guid = chosen;
    send_party_frame(*group, "the master looter changed");
    for (PlayerSession* member : group->members) {
        Connection* c = member ? member->chat_entry_.connection : nullptr;
        if (!c || member->finished_ || member->failed_) continue;
        member->queue("ClientUpdatePartyMasterLooter", [chosen](bootstrap::PlayerBootstrap& pb) { return pb.master_looter_update(chosen); }, *c);
    }
    announce_all(group->members, group->raid ? group_info::Line::NewRaidMasterLooter : group_info::Line::NewPartyMasterLooter, target->name());
    spdlog::log(level_for(party_logged_, 20), "[party] {}: makes {} the master looter", name(), target->name());
}

void PlayerSession::register_group_loot_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerTrySetPartyLootAllocationMethods", [](PlayerSession& s, const RpcContext& c) { s.on_loot_rules_proposed(c.conn, c.rpc, c.now, false); });
    t.add(RpcScope::PlayerController, "ServerTrySetRaidLootAllocationMethods", [](PlayerSession& s, const RpcContext& c) { s.on_loot_rules_proposed(c.conn, c.rpc, c.now, true); });
    t.add(RpcScope::PlayerController, "ServerApproveGroupLootAllocationMethods", [](PlayerSession& s, const RpcContext& c) { s.on_loot_vote_answer(c.rpc, c.now, true); });
    t.add(RpcScope::PlayerController, "ServerRejectGroupLootAllocationMethods", [](PlayerSession& s, const RpcContext& c) { s.on_loot_vote_answer(c.rpc, c.now, false); });
    t.add(RpcScope::PlayerController, "ServerSetOverridePartyLootSettings", [](PlayerSession& s, const RpcContext& c) { s.on_loot_use_party_rules(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerSetGroupMasterLooter", [](PlayerSession& s, const RpcContext& c) { s.on_loot_master(c.conn, c.rpc, c.now); });
}

// ---- who gets a corpse ------------------------------------------------------------------------------------------------------------

std::optional<combat::LootSide> share_group_loot(const combat::LootDeath& death) { return PlayerSession::share_loot(death); }

std::optional<combat::LootSide> PlayerSession::share_loot(const combat::LootDeath& death) {
    std::vector<gl::Fighter> fighters;
    fighters.reserve(death.fighters.size());
    for (const combat::LootFighter& f : death.fighters) {
        // a key that names no group of this world (a port that gives its own id, a group that is gone) is a player in none: his own side
        fighters.push_back({f.pawn, party_group_by_key(f.group) != nullptr ? f.group : 0, f.damage, f.killing_blow});
    }
    const gl::SideResult picked = gl::pick_side(fighters);   // (whose kill it is: the one place the rule lives)
    if (picked.sides.empty()) return std::nullopt;
    std::string note;
    if (picked.sides.size() > 1) {
        note = ", " + std::to_string(picked.sides.size()) + " sides fought it:";
        for (size_t i = 0; i < picked.sides.size(); ++i) {
            char damage[32];
            std::snprintf(damage, sizeof damage, "%.0f", picked.sides[i].damage);
            note += (i == 0 ? " " : ", ") + side_words(picked.sides[i], death) + " " + damage + " damage";
        }
        note += picked.winner ? std::string("; ") + side_words(picked.sides[*picked.winner], death) + " gets the corpse (" + gl::basis_text(picked.basis) + ")"
                              : std::string("; none gets it (") + gl::basis_text(picked.basis) + "), every fighter may take from it";
    }
    if (!picked.winner) return std::nullopt;   // (nobody did damage and no blow killed it: every fighter keeps his right)
    const gl::Side& side = picked.sides[*picked.winner];
    PartyGroup* group = party_group_by_key(side.group);   // (a side's key is a known group's or 0)
    const bool shared = group != nullptr && group->members.size() >= 2;
    if (picked.sides.size() == 1 && !shared) return std::nullopt;   // a player alone, or a group of one: as before
    combat::LootSide out;
    out.note = note;
    for (const size_t i : side.fighters) out.winners.push_back(death.fighters[i].pawn);
    if (!shared) return out;   // the winner is one player (or a group of one): the corpse is his alone, with no rules
    // the group's members who share it: the ones who fought, and the ones in the world within 300 m of the corpse
    std::vector<gl::Member> members;
    for (PlayerSession* member : group->members) {
        if (!member) {
            members.push_back({});
            continue;
        }
        const uint64_t pawn = member->pb_.setup().guids.pawn.ObjectId;
        const gl::Guid guid = guid_words(member->pb_.setup().character_guid);
        bool fought = std::find(out.winners.begin(), out.winners.end(), pawn) != out.winners.end();
        bool near_enough = false;
        if (!fought && member->in_world_for_chat()) {   // (one still loading is not in the world; a dead member is, and stands where he fell)
            const GoodPosition at = member->checker_.good();
            near_enough = std::hypot(at.x - death.x, at.y - death.y) <= kShareRangeCm;
        }
        if (near_enough) out.takers.push_back({pawn, member->pb_.setup().character_guid});
        members.push_back({guid, fought || near_enough});
    }
    const gl::Rules rules = group->loot_rules();
    const gl::Guid master = guid_words(group->master_looter_guid);
    const size_t turn = group->loot_turn;
    const double at = death.at;
    std::vector<std::array<uint32_t, 4>> sharers;   // the members who share it, by character GUID: the corpse keeps them for its rolls, whatever the group does later
    for (const gl::Member& m : members) {
        if (m.shares) sharers.push_back(m.guid);
    }
    out.allot = [group, members, rules, master, turn, at, sharers](const std::vector<combat::LootStackFacts>& stacks) {
        std::vector<gl::StackFacts> facts;
        facts.reserve(stacks.size());
        for (const combat::LootStackFacts& s : stacks) facts.push_back({s.rarity, s.glint});
        const gl::Decision decided = gl::decide(rules, members, turn, master, facts, at);
        if (decided.used_turn) group->loot_turn = decided.next_turn;   // (the group is the one the fighters stood in a moment ago: this runs inside the same death)
        combat::LootAllotment a;
        a.claims = decided.claims;
        a.first = decided.holder;
        a.rolls = decided.rolls;
        a.rules[0] = rules.default_rule;
        for (size_t i = 0; i < gl::kRarities; ++i) a.rules[1 + i] = rules.by_rarity[i];
        a.sharers = sharers;
        return a;
    };
    return out;
}

// ---- the window and the take ------------------------------------------------------------------------------------------------------

bool PlayerSession::loot_holder_in_world(const std::array<uint32_t, 4>& who) const {
    const ChatEntry* e = ChatEntry::joined(world_, who);
    return e && e->self && e->self->in_world_for_chat();
}

bool PlayerSession::loot_may_take(const combat::LootStack& stack) const {
    if (stack.claim.free()) return true;
    const double now = npc_world_ ? npc_world_->world_clock() : 0.0;
    return loot::may_take(stack.claim, guid_words(pb_.setup().character_guid), now, [this](const loot::Guid& who) { return loot_holder_in_world(who); });
}

repl::GuidValue PlayerSession::loot_permission_of(const combat::LootStack& stack, const repl::GuidValue& me) const {
    if (loot_may_take(stack)) return me;
    const loot::Guid& h = stack.claim.holder;
    return repl::GuidValue{h[0], h[1], h[2], h[3]};
}

bool PlayerSession::loot_slot_is_listed(const combat::Corpse& corpse, size_t slot) const {
    const double clock = npc_world_ ? npc_world_->world_clock() : 0.0;
    return mode_is_listed(loot_mode(corpse, slot, clock));
}

size_t PlayerSession::loot_slots_listed(const combat::Corpse& corpse) const {
    size_t n = 0;
    for (size_t i = 0; i < corpse.loot.size(); ++i) n += loot_slot_is_listed(corpse, i) ? 1 : 0;
    return n;
}

void PlayerSession::say_loot_not_yours() { send_party_line(*this, "That loot belongs to another member of your group."); }

void PlayerSession::note_loot_window(uint64_t npc) {
    auto& all = watchers();
    const combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    for (auto it = all.begin(); it != all.end();) {   // (the corpses that closed take their lists with them)
        const bool mine = it->first.first == static_cast<const void*>(npc_world_);
        if (mine && after && !after->corpse_of(it->first.second)) it = all.erase(it);
        else ++it;
    }
    std::vector<PlayerSession*>& list = all[{static_cast<const void*>(npc_world_), npc}];
    if (std::find(list.begin(), list.end(), this) == list.end()) list.push_back(this);
}

size_t PlayerSession::loot_watchers_of(uint64_t npc) const {
    const auto it = watchers().find({static_cast<const void*>(npc_world_), npc});
    if (it == watchers().end()) return 0;
    size_t n = 0;
    for (const PlayerSession* s : it->second) n += s->loot_actor_ == npc ? 1 : 0;
    return n;
}

void PlayerSession::loot_taken_here(const combat::Corpse& corpse, const world::WorldActor& actor, const std::vector<bootstrap::LootRemoval>& removed) {
    auto& all = watchers();
    const auto found = all.find({static_cast<const void*>(npc_world_), corpse.npc});
    if (found == all.end() || !corpse.parts) return;
    const bool emptied = corpse.remaining() == 0;
    const FIntrepidNetworkGUID container = corpse.parts->container_guid;
    const FIntrepidNetworkGUID loot_actor_guid = actor.actor.guid;
    std::vector<PlayerSession*>& list = found->second;
    list.erase(std::remove_if(list.begin(), list.end(), [&](PlayerSession* s) { return s != this && s->loot_actor_ != corpse.npc; }), list.end());   // (a window that moved on or closed)
    for (PlayerSession* other : list) {
        if (other == this) continue;
        Connection* conn = other->chat_entry_.connection;
        // the window closes when the corpse is emptied, and when nothing is left in what this player's client lists (the game's window closes itself when it lists none; the client's list is what
        // his last payload listed, which loot_window_lists keeps): the removal, then the close
        const bool closes = emptied || other->loot_window_lists(corpse) == 0;
        if (!conn || !other->chat_entry_.reachable()) {   // (still loading, ended or going away: no window of his is left to keep right)
            if (closes) other->loot_actor_ = 0;
            continue;
        }
        if (!other->room_for(closes ? 2 : 1)) {   // (a full queue of one player does not stop the others; the window he still sees stays held, and a take of it finds the stacks gone)
            spdlog::debug("[session] {}: the loot window of {} is not updated: the reply queue is full", other->name(), corpse.name);
            continue;
        }
        other->queue("ClientReceiveStorageEvent (loot)", [container, removed](bootstrap::PlayerBootstrap& pb) { return pb.loot_removed(container, removed); }, *conn, /*must_build=*/true);
        if (closes) {
            other->queue("ClientRemoveListenerFromStorage", [loot_actor_guid](bootstrap::PlayerBootstrap& pb) { return pb.loot_listener_removed(loot_actor_guid); }, *conn, /*must_build=*/true);
            other->loot_actor_ = 0;   // (forgotten only now that the close is queued: whatever the window shows, a take of it is refused from now on)
        }
    }
    if (emptied) all.erase(std::make_pair(static_cast<const void*>(npc_world_), corpse.npc));
}

void PlayerSession::forget_group_loot() {
    auto& all = watchers();
    for (auto it = all.begin(); it != all.end();) {
        it->second.erase(std::remove(it->second.begin(), it->second.end(), this), it->second.end());
        if (it->second.empty()) it = all.erase(it);
        else ++it;
    }
}

}}  // namespace aoc::worldd
