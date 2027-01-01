// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/session_mayoral.cpp  (the quests lane, milestone "commission boards": the mayor's commissions)
//
//  PlayerSession's members for the mayor's commissions (the members are declared in session/members/mayoral.inc; the rules are world/mayoral_commissions.h):
//
//    the mayor        ServerRequestMayoralCommissionHand answers ClientReceiveMayoralCommissionHand (the hand, the commissions bought, the cooling records and the slot count).  A hand
//                     that was never drawn is drawn at the first request and kept.  ServerPurchaseMayoralCommission takes the price from the node's treasury and starts the commission,
//                     each is ONE change of the node (node_job), stored by the node state service before the answer.  The client has no reroll button: ServerRerollMayoralCommissions
//                     is refused with a log line, and the server draws a node's hand again by itself 24 hours after its last draw (the sweep), sending the new hand to a mayor whose menu
//                     asked for it this session.
//    the board        the Town Hall's mayoral board sends the node's running commissions (ClientReceiveMayoralCommissions) and nothing else: that call creates the Mayoral Commission Board
//                     window by itself, and the normal board's ClientOpenCommissionBoardDialog or CurrentCommissionBoard would open the normal window, which makes the list's listener
//                     find a window that is open already.  The window shows the list as of its opening: the client drops the call while the window is open, so a later push could only
//                     open the window again after the player closed it; a new click sends the current list.  A card's click is ServerActivateMayoralCommission, which starts the
//                     commission's twin quest like a normal card does.
//    the hand-in      the twin quest is handed in as any commission is (quest/session_quest_pay.cpp); when the node's mayor bought it, its mayor's reward is paid in the SAME call of the
//                     character service: node reputation to a citizen of the node, node currency, and the character counted among the commission's hand-ins.
//
//  Every refusal changes nothing and is logged; the clock the client reads (ExpirationTime, Expiration) is the synchronized one ClientSetTime gives.
// ============================================================================
#include "session/player_session.h"

#include "bootstrap/constants.h"
#include "combat/rewards.h"
#include "protocol/repl/codecs/commission_board_codec.h"
#include "protocol/repl/commission_rpc.h"
#include "protocol/repl/mayoral_rpc.h"
#include "quest/commission_boards.h"
#include "quest/commission_pay.h"
#include "spawns/captured_spawns.h"
#include "world/actor_registry.h"
#include "world/elections.h"
#include "world/mayoral_commissions.h"
#include "world/node_reputation.h"
#include "world/node_rewards.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
namespace mayoral = world::mayoral;

namespace {

repl::MayoralGuidWords words_of(const world::MayorGuid& g) { return {g.a, g.b, g.c, g.d}; }

world::MayorGuid mayor_guid_of(const repl::MayoralGuidWords& w) { return world::MayorGuid{w[0], w[1], w[2], w[3]}; }

/// A character id (32 hex digits) as the four words of an FGuid; zeros for an id that is none.
repl::MayoralGuidWords character_words(const std::string& id) {
    const std::optional<quest::Guid128> g = quest::Guid128::from_hex(id);
    return g ? repl::MayoralGuidWords{g->a, g->b, g->c, g->d} : repl::MayoralGuidWords{};
}

/// The records the mayor may be offered: the ones whose twin quest the world can start.
std::function<bool(const world::MayoralRecord&)> mayoral_usable(const quest::QuestBook* qb) {
    return [qb](const world::MayoralRecord& r) {
        const content::QuestRow* q = qb ? qb->quest(r.twin) : nullptr;
        return q && !q->disabled;
    };
}

/// The one line a commission that ended with all its hand-ins writes about the node buffs it starts: each modification of its record's reward (the effects it puts on, else the
/// modification's record) and when it ends, as the node's finished commissions give them with this one (`node_state` already holds it as ended).
void log_commission_buffs(const world::NodeRewards* book, const abilities::Catalog* catalog, int64_t node, const world::MayoralRecord& rec, const std::string& commission,
                          const world::NodeMayoral& node_state, const world::MayoralData& data, int64_t now_ms) {
    if (!book) {
        spdlog::info("[mayoral] node {}: the commission {} ended complete: the world reads no node rewards, so it starts no node buff", node, commission);
        return;
    }
    const std::vector<world::RewardMod>* mods = book->mods_of(rec.reward_id);
    const std::vector<world::RunningMod> running = world::running_commission_mods(node_state, data, *book, now_ms);
    std::string text;
    for (const world::RewardMod& m : mods ? *mods : std::vector<world::RewardMod>{}) {
        std::string label;
        for (const world::NodeBoon& b : book->boons_of(m.mod)) {
            const abilities::EffectDef* def = catalog ? catalog->effect(b.effect) : nullptr;
            if (!label.empty()) label += " + ";
            if (def && !def->row.display_name.empty()) label += def->row.display_name;
            else if (def) label += def->row.name;
            else label += "effect " + std::to_string(b.effect);
        }
        if (label.empty()) label = "modification " + std::to_string(m.mod);
        const auto end = std::find_if(running.begin(), running.end(), [&](const world::RunningMod& u) { return u.mod == m.mod; });
        if (!text.empty()) text += "; ";
        if (end == running.end()) {
            text += label + " (already over)";
        } else {
            char hours[32];
            std::snprintf(hours, sizeof hours, "%.1f", static_cast<double>(end->end_ms - now_ms) / 3600000.0);
            text += label + " until " + std::to_string(end->end_ms) + " ms Unix (in " + hours + " h)";
        }
    }
    spdlog::info("[mayoral] node {}: the commission {} ended complete: its node buffs: {}", node, commission, text.empty() ? std::string("none (its reward gives no modification)") : text);
}

}  // namespace

void PlayerSession::register_mayoral_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerRequestMayoralCommissionHand", [](PlayerSession& s, const RpcContext& c) { s.on_mayoral_hand_request(c.conn, c.now); });
    t.add(RpcScope::PlayerController, "ServerPurchaseMayoralCommission", [](PlayerSession& s, const RpcContext& c) { s.on_mayoral_purchase(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerRerollMayoralCommissions", [](PlayerSession& s, const RpcContext& c) { s.on_mayoral_reroll(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerActivateMayoralCommission", [](PlayerSession& s, const RpcContext& c) { s.on_mayoral_activate(c.conn, c.rpc, c.now); });
}

repl::RewardInstance PlayerSession::mayoral_box(const content::QuestRow& def, const quest::Guid128& seed) {
    if (mayoral_boxes_.size() > 512) mayoral_boxes_.clear();
    const std::string key = seed.hex() + "/" + std::to_string(def.guid);
    const auto at = mayoral_boxes_.find(key);
    if (at != mayoral_boxes_.end()) return at->second;
    const auto box = commission_reward_box(def, seed);
    return mayoral_boxes_.emplace(key, box ? *box : repl::RewardInstance{}).first->second;
}

int64_t PlayerSession::mayoral_node() const {
    const world::Elections* el = world_ ? world_->elections() : nullptr;
    return el ? el->mayor_node(account_id_) : 0;
}

int64_t PlayerSession::mayoral_sync_seconds(int64_t at_ms, Clock::time_point now) {
    return static_cast<int64_t>(std::llround(sync_now(now) + static_cast<double>(at_ms - wall_ms()) / 1000.0));
}

// ---- what the client is sent ------------------------------------------------------------------------------------------------------------------------------------

repl::MayoralHandReply PlayerSession::mayoral_hand_reply(int64_t node, Clock::time_point now) {
    repl::MayoralHandReply r;
    r.node = node;
    const world::Elections* el = world_ ? world_->elections() : nullptr;
    const world::MayoralData* data = world_ ? world_->mayoral().data() : nullptr;
    const world::NodeElection* e = el ? el->node(node) : nullptr;
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!e || !data) return r;
    r.slots = data->commission_slots;
    const auto box_of = [&](const world::MayoralRecord& rec, const quest::Guid128& seed) -> repl::RewardInstance {
        const content::QuestRow* def = qb ? qb->quest(rec.twin) : nullptr;
        return def ? mayoral_box(*def, seed) : repl::RewardInstance{};
    };
    const int64_t wall = wall_ms();
    for (const int64_t record : e->mayoral.hand) {
        const world::MayoralRecord* rec = data->find(record);
        if (!rec) continue;
        r.hand.push_back({rec->twin, box_of(*rec, quest::Guid128{})});   // (the client names a commission by its twin quest)
    }
    for (const world::MayoralCommission& c : e->mayoral.commissions) {
        const world::MayoralRecord* rec = data->find(c.commission);
        if (!rec) continue;   // (a record the data lost: the client could not resolve it)
        if (c.ended_ms == 0) {
            repl::MayoralActiveEntry a;
            a.guid = words_of(c.guid);
            a.record = rec->twin;
            a.expiration = mayoral_sync_seconds(c.expires_ms, now);
            a.target_node = 0;   // (the recorded hands' are all 0)
            for (const std::string& id : c.done) a.characters.push_back(character_words(id));
            a.completions = static_cast<int32_t>(c.done.size());
            a.supercharged = false;   // (no read found in the client and no data)
            a.reward = box_of(*rec, quest::Guid128{c.guid.a, c.guid.b, c.guid.c, c.guid.d});
            r.active.push_back(std::move(a));
        } else if (c.ended_ms + rec->cooldown_ms > wall) {
            r.cooling.push_back({rec->twin, mayoral_sync_seconds(c.ended_ms + rec->cooldown_ms, now), c.completed, false});
        }
    }
    return r;
}

void PlayerSession::send_mayoral_hand(Connection& conn, int64_t node, Clock::time_point now) {
    const repl::MayoralHandReply reply = mayoral_hand_reply(node, now);
    ++mayoral_hands_;
    const world::Elections* sent_from = world_ ? world_->elections() : nullptr;
    const world::NodeElection* held = sent_from ? sent_from->node(node) : nullptr;
    mayoral_hand_node_ = node;   // (the menu has asked for this hand: a refresh of the offer sends the new one)
    mayoral_hand_drawn_ms_ = held ? held->mayoral.last_reroll_ms : 0;
    spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: the hand of node {} is sent: {} to buy, {} running of {}, {} cooling", name(), node, reply.hand.size(), reply.active.size(), reply.slots,
                reply.cooling.size());
    send_citizenship_call(conn, "ClientReceiveMayoralCommissionHand", [reply](const protocol::schema::RpcSchema& r, repl::RpcParams& p) {
        const auto params = repl::mayoral_hand_params(r, reply);
        if (!params) return false;
        p = *params;
        return true;
    });
}

std::vector<repl::MayoralListEntry> PlayerSession::mayoral_list(int64_t node, Clock::time_point now) {
    std::vector<repl::MayoralListEntry> out;
    const world::Elections* el = world_ ? world_->elections() : nullptr;
    const world::MayoralData* data = world_ ? world_->mayoral().data() : nullptr;
    const world::NodeElection* e = el ? el->node(node) : nullptr;
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!e || !data) return out;
    const int64_t wall = wall_ms();
    for (const world::MayoralCommission& c : e->mayoral.commissions) {
        const world::MayoralRecord* rec = data->find(c.commission);
        if (!rec || c.ended_ms != 0 || c.expires_ms <= wall || static_cast<int64_t>(c.done.size()) >= rec->completion_count) continue;   // (running, in time and under its count)
        repl::MayoralListEntry m;
        m.record = rec->twin;
        m.guid = words_of(c.guid);
        m.supercharged = false;
        m.completions = static_cast<int32_t>(c.done.size());
        m.player_done = c.done.count(character_id_) != 0;
        m.expiration = mayoral_sync_seconds(c.expires_ms, now);
        if (const content::QuestRow* def = qb ? qb->quest(rec->twin) : nullptr) m.reward = mayoral_box(*def, quest::Guid128{c.guid.a, c.guid.b, c.guid.c, c.guid.d});   // (the roll the hand-in pays: seeded by the commission's guid)
        out.push_back(std::move(m));
    }
    return out;
}

void PlayerSession::send_mayoral_list(Connection& conn, int64_t node, Clock::time_point now) {
    std::vector<repl::MayoralListEntry> list = mayoral_list(node, now);
    ++mayoral_lists_;
    spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: the mayoral board of node {} lists {} commission(s)", name(), node, list.size());
    send_citizenship_call(conn, "ClientReceiveMayoralCommissions", [list, node](const protocol::schema::RpcSchema& r, repl::RpcParams& p) {
        const auto params = repl::mayoral_list_params(r, list, node);
        if (!params) return false;
        p = *params;
        return true;
    });
}

// ---- the board ------------------------------------------------------------------------------------------------------------------------------------------------

void PlayerSession::on_mayoral_board_interact(Connection& conn, const world::WorldActor& a, Clock::time_point now) {
    const auto ignore = [&](const std::string& why) {
        ++interact_ignored_;
        spdlog::log(level_for(board_logged_, 60), "[mayoral] {}: a click on the mayoral board is ignored: {}", name(), why);
    };
    const int64_t node = world_ ? world_->mayoral().node_of_board(a.id) : 0;
    if (node == 0) return ignore("the board is in no node");
    if (view_->state_of(a.id) != world::ClientState::Awake) return ignore("the client does not have that board open");
    const GoodPosition at = checker_.good();
    const double distance = std::hypot(a.x - at.x, a.y - at.y);
    if (distance > kBoardReachCm) return ignore("it is " + std::to_string(static_cast<int>(distance / 100.0)) + " m away");
    if (!within_budget(vendor_budget_, "the mayoral board", now) || !room_for(2)) return;
    break_stealth_for_action(conn, now);
    // the list is the whole open: ClientReceiveMayoralCommissions creates the Mayoral Commission Board window.  The normal board's two calls (CurrentCommissionBoard, then
    // ClientOpenCommissionBoardDialog) would make the normal window first, and the list's listener, which acts on a window that is not open yet, would never run.
    board_open_ = 0;   // (the normal boards' window follow is off: this window holds no board of theirs)
    ++board_opens_;
    spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: opens the mayoral board {} of node {}", name(), a.id, node);
    send_mayoral_list(conn, node, now);
}

void PlayerSession::on_mayoral_activate(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto refuse = [&](const std::string& why) {
        ++mayoral_refused_;
        spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: a mayoral commission is not taken: {}", name(), why);
    };
    const world::Elections* el = world_ ? world_->elections() : nullptr;
    const world::MayoralData* data = world_ ? world_->mayoral().data() : nullptr;
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const dialogue::Book* book = world_ ? world_->dialogue() : nullptr;
    if (dead_) return refuse("the player is dead");
    if (!el || !data || !qb || !book) return refuse("the world has no mayoral commissions");
    if (!quests_on_) return refuse("quests are off for this character");
    if (!within_budget(mayoral_budget_, "ServerActivateMayoralCommission", now)) return;
    const std::optional<repl::MayoralGuidWords> words = repl::parse_mayoral_activate(rpc.call);
    if (!words) return refuse("the call does not read");
    const world::MayorGuid guid = mayor_guid_of(*words);
    if (guid.zero()) return refuse("the guid is zero");
    // the player stands by a mayoral board, and the commission is one that board's own node holds (two nodes may hold one guid: the board in reach decides)
    const GoodPosition at = checker_.good();
    bool by_board = false;
    int64_t node = 0;
    for (const auto& [actor_id, board_node] : world_->mayoral().boards()) {
        const world::WorldActor* actor = registry_ ? registry_->find(actor_id) : nullptr;
        if (!actor || std::hypot(actor->x - at.x, actor->y - at.y) > kBoardReachCm) continue;
        by_board = true;
        const world::NodeElection* held = el->node(board_node);
        if (held && mayoral::find(held->mayoral, guid)) {
            node = board_node;
            break;
        }
    }
    if (!by_board) return refuse("the player is not by a mayoral board");
    if (node == 0) return refuse("the mayoral board in reach holds no commission " + mayoral::guid_hex(guid));
    const world::NodeElection* e = el->node(node);
    const world::mayoral::Take verdict = mayoral::can_take(e->mayoral, *data, guid, character_id_, wall_ms());
    if (verdict != world::mayoral::Take::Ok) return refuse(mayoral::take_name(verdict));
    const world::MayoralCommission* c = mayoral::find(e->mayoral, guid);
    const world::MayoralRecord* rec = c ? data->find(c->commission) : nullptr;
    const content::QuestRow* def = rec ? qb->quest(rec->twin) : nullptr;
    if (!def) return refuse("the quest of the commission is not in the data");
    if (quest_log_.find(def->guid)) return refuse("the player holds the quest " + def->name + " already");
    const auto facts = dialogue_facts(nullptr);
    dialogue::Evaluator ev(*book, *facts, [this](const std::string& what) {
        if (dialogue_told_.insert(what).second) spdlog::info("[session] {}: a condition of a quest could not be answered and does not hold: {} (told once)", name(), what);
    });
    if (const quest::Create create = quest_log_.can_start(def, ev, /*bypass_rules=*/false); create != quest::Create::Ok) {
        return refuse(std::string("the quest ") + def->name + " cannot be taken: " + quest::create_name(create));
    }
    start_quest(conn, *def, 0, "the player took a mayor's commission", now, quest::CommissionOrigin{quest::Guid128{guid.a, guid.b, guid.c, guid.d}, node});
    ++mayoral_taken_;
    spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: took the mayor's commission {} of node {} (commission {}, {} hand-in(s) so far)", name(), def->name, node, mayoral::guid_hex(guid), c->done.size());
}

// ---- the mayor ------------------------------------------------------------------------------------------------------------------------------------------------

void PlayerSession::on_mayoral_hand_request(Connection& conn, Clock::time_point now) {
    if (!within_budget(mayoral_budget_, "ServerRequestMayoralCommissionHand", now)) return;
    world::Elections* el = world_ ? world_->elections() : nullptr;
    const world::MayoralData* data = world_ ? world_->mayoral().data() : nullptr;
    if (!el || !data) {
        ++mayoral_refused_;
        spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: the hand is asked for and the world keeps no mayoral commissions", name());
        return;
    }
    const int64_t node = el->mayor_node(account_id_);
    if (node == 0) {
        ++mayoral_refused_;
        spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: the hand is asked for by a player who is no node's mayor: nothing is sent", name());
        return;
    }
    const world::NodeElection* e = el->node(node);
    if (e && e->mayoral.hand_drawn) return send_mayoral_hand(conn, node, now);
    // the first look: the hand is drawn from the node's region and kept
    const world::CityNodeInfo* info = world_->city_nodes() ? world_->city_nodes()->by_guid(node) : nullptr;
    const std::string region = info ? world::region_of_node(info->name) : std::string();
    const auto usable = mayoral_usable(world_->quests());
    const int64_t wall = wall_ms();
    world::MayoralWorld& mw = world_->mayoral();
    const NodeJob job = node_job(conn, now, node, [&](world::Elections& s) {
        return s.change_node(node, [&](world::NodeElection& ne) {
            mayoral::draw_hand(ne.mayoral, *data, region, wall, usable, mw.dice());
            return true;
        });
    }, [this, node, region, now](Connection& c) {
        const world::NodeElection* ne = world_->elections() ? world_->elections()->node(node) : nullptr;
        spdlog::info("[mayoral] {}: the hand of node {} is drawn for region {}: {} record(s)", name(), node, region.empty() ? "(none)" : region, ne ? ne->mayoral.hand.size() : 0);
        send_mayoral_hand(c, node, now);
    });
    if (job == NodeJob::Refused) {
        ++mayoral_refused_;
        spdlog::info("[mayoral] {}: the hand of node {} is not drawn", name(), node);
    }
}

void PlayerSession::on_mayoral_purchase(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    if (!within_budget(mayoral_budget_, "ServerPurchaseMayoralCommission", now)) return;
    const auto refuse = [&](const std::string& why, int64_t node) {
        ++mayoral_refused_;
        spdlog::info("[mayoral] {}: the purchase is refused: {}", name(), why);
        if (node != 0) send_mayoral_hand(conn, node, now);   // (what the window shows again: nothing changed)
    };
    world::Elections* el = world_ ? world_->elections() : nullptr;
    const world::MayoralData* data = world_ ? world_->mayoral().data() : nullptr;
    if (!el || !data) return refuse("the world keeps no mayoral commissions", 0);
    const std::optional<int64_t> twin = repl::parse_mayoral_purchase(rpc.call);
    if (!twin) return refuse("the call does not read", 0);
    const int64_t node = el->mayor_node(account_id_);
    if (node == 0) return refuse("the player is no node's mayor (quest " + std::to_string(*twin) + ")", 0);
    if (dead_) return refuse("the player is dead", node);
    // the client names the commission by its twin quest; the record is what the node keeps (a record's own id is no quest's: refused)
    const world::MayoralRecord* bought = data->find_by_twin(*twin);
    if (!bought) return refuse("the id " + std::to_string(*twin) + " is no mayoral commission's quest", node);
    if (node_records_off(conn, now)) return;
    struct Outcome {
        world::mayoral::Buy result = world::mayoral::Buy::NotInHand;
        world::MayorGuid    made;
        int64_t             before = 0, after = 0;
    };
    const auto out = std::make_shared<Outcome>();
    const int64_t wall = wall_ms();
    world::MayoralWorld& mw = world_->mayoral();
    const int64_t wanted = bought->guid;
    const int64_t wanted_twin = *twin;
    const NodeJob job = node_job(conn, now, node, [&](world::Elections& s) {
        return s.change_node(node, [&](world::NodeElection& ne) {
            out->before = ne.treasury;
            out->result = mayoral::buy(ne.mayoral, *data, wanted, ne.treasury, wall, mw.dice(), &out->made);
            out->after = ne.treasury;
            return out->result == world::mayoral::Buy::Ok;
        });
    }, [this, node, now, out, wanted, wanted_twin](Connection& c) {
        ++mayoral_bought_;
        const world::MayoralRecord* rec = world_->mayoral().data() ? world_->mayoral().data()->find(wanted) : nullptr;
        spdlog::info("[mayoral] {}: bought {} (quest {}) for node {}: {} copper from the treasury ({} before, {} after), commission {}", name(), rec ? rec->name : std::string("?"), wanted_twin, node,
                     out->before - out->after, out->before, out->after, mayoral::guid_hex(out->made));
        send_mayoral_hand(c, node, now);
        send_node_inventory(c, node);   // (the treasury, 50,000 lower)
    }, [this, node, now](Connection& c) { send_mayoral_hand(c, node, now); });
    if (job == NodeJob::Refused) refuse(std::string("quest ") + std::to_string(wanted_twin) + ": " + mayoral::buy_name(out->result), node);
}

void PlayerSession::on_mayoral_reroll(Connection&, const repl::ClientRpc& rpc, Clock::time_point now) {
    if (!within_budget(mayoral_budget_, "ServerRerollMayoralCommissions", now)) return;
    // the client's mayor menu has no reroll button (nothing was seen to send this call): it is read and refused, the offer refreshes by itself
    ++mayoral_rerolls_;
    ++mayoral_refused_;
    const std::optional<int64_t> asked = repl::parse_mayoral_reroll(rpc.call);
    spdlog::log(level_for(mayoral_logged_, 80), "[mayoral] {}: the reroll of node {} is refused: no reroll; the offer refreshes daily", name(), asked ? std::to_string(*asked) : std::string("(unread)"));
}

// ---- the clocks -----------------------------------------------------------------------------------------------------------------------------------------------

void PlayerSession::sweep_mayoral_commissions() {
    world::Elections* el = world_ ? world_->elections() : nullptr;
    world::MayoralWorld& mw = world_->mayoral();
    const world::MayoralData* data = mw.data();
    const int64_t now_ms = wall_ms();
    if (!el || !data || !mw.sweep_due(now_ms)) return;
    std::vector<int64_t> nodes;
    for (const auto& [node, e] : el->all()) {
        if (!e.mayoral.commissions.empty()) nodes.push_back(node);
    }
    size_t changed = 0;
    for (const int64_t node : nodes) {
        if (world_->node_leased(node)) continue;   // (a player's change of it is being stored: the next sweep)
        const world::NodeElection* e = el->node(node);
        if (!e) continue;
        if (mw.previous_sweep_ms() != 0) {   // a cool-down that ended since the last sweep is told once (a restart does not tell the old ones again)
            for (const world::MayoralCommission& c : e->mayoral.commissions) {
                const world::MayoralRecord* rec = data->find(c.commission);
                if (c.ended_ms == 0 || !rec) continue;
                const int64_t end = c.ended_ms + rec->cooldown_ms;
                if (end > mw.previous_sweep_ms() && end <= now_ms) spdlog::info("[mayoral] node {}: the cool-down of {} ended: it may be drawn into a hand again", node, rec->name);
            }
        }
        world::NodeMayoral probe = e->mayoral;
        size_t forgotten = 0;
        const std::vector<world::mayoral::Ended> ended = mayoral::sweep(probe, *data, now_ms, &forgotten);
        if (ended.empty() && forgotten == 0) continue;
        for (const world::mayoral::Ended& x : ended) {
            const world::MayoralRecord* rec = data->find(x.commission);
            spdlog::info("[mayoral] node {}: the commission {} ({}) ended: {}; its record cools for {} hour(s)", node, rec ? rec->name : std::to_string(x.commission), mayoral::guid_hex(x.guid),
                         x.completed ? "it has all its hand-ins" : "its time ran out", rec ? rec->cooldown_ms / 3600000 : 0);
            if (x.completed && rec) log_commission_buffs(world_->node_rewards(), world_->ability_catalog(), node, *rec, mayoral::guid_hex(x.guid), probe, *data, now_ms);
            if (x.completed) mw.note_finish();   // (the players in its zone and its citizens look at the node buffs at once)
        }
        // The goods of a commission that ended with all its hand-ins go into the node's stores in the SAME change of the node that marks the commission ended, so the one save that stores the end of the
        // commission (changed_parts: its commissions part) stores its goods too (the stores part): a restart, a repeated sweep, a node that is leased or a save that has to be made again never gives
        // them twice and never loses them.  A commission that ran out of time gives none.
        struct Goods {
            const world::MayoralRecord*        rec = nullptr;
            std::string                        commission;
            std::vector<world::GoodsGiven>     given;
        };
        std::vector<Goods> goods;
        std::vector<int64_t> unknown_commodities;
        el->change_node(node, [&](world::NodeElection& ne) {
            ne.mayoral = probe;
            const world::NodeRewards* book = world_->node_rewards();
            for (const world::mayoral::Ended& x : ended) {
                const world::MayoralRecord* rec = x.completed ? data->find(x.commission) : nullptr;
                if (!rec || !book) continue;
                goods.push_back({rec, mayoral::guid_hex(x.guid), world::give_commission_goods(*book, rec->reward_id, ne.stored, &unknown_commodities)});
            }
            return true;
        });
        for (const Goods& g : goods) {
            std::string text;
            for (const world::GoodsGiven& u : g.given) {
                const std::string label = world_->item_name(u.item);
                text += (text.empty() ? "" : ", ") + std::to_string(u.arrived) + " of " + (label.empty() ? "item " + std::to_string(u.item) : label);
            }
            spdlog::info("[mayoral] node {}: the commission {} ({}) ended complete: its goods in the node's stores: {}", node, g.rec->name, g.commission, text.empty() ? std::string("none (its reward gives no goods)") : text);
        }
        for (const int64_t commodity : unknown_commodities) {
            if (mw.tell_once("commodity " + std::to_string(commodity))) spdlog::info("[mayoral] the commodity {} of a commission's goods makes no item: it is skipped (told once)", commodity);
        }
        ++changed;
    }
    // the offer refreshes by itself: a node's hand is drawn again 24 hours after its last draw (L1's rules); the commissions bought stay
    std::vector<int64_t> due;
    for (const auto& [node, e] : el->all()) {
        if (mayoral::refresh_due(e.mayoral, now_ms)) due.push_back(node);
    }
    if (!due.empty()) {
        const world::CityNodes* city = world_->city_nodes();
        const auto usable = mayoral_usable(world_->quests());
        for (const int64_t node : due) {
            if (world_->node_leased(node)) continue;   // (a player's change of it is being stored: the next sweep)
            const world::NodeElection* e = el->node(node);
            if (!e) continue;
            const world::CityNodeInfo* info = city ? city->by_guid(node) : nullptr;
            const std::string region = info ? world::region_of_node(info->name) : std::string();
            world::NodeMayoral probe = e->mayoral;
            const int64_t drawn = probe.last_reroll_ms;
            if (!mayoral::refresh(probe, *data, region, now_ms, usable, mw.dice())) continue;
            spdlog::info("[mayoral] node {}: the offer refreshed (region {}): {} record(s) drawn, {} commission(s) running; the last draw was {}", node, region.empty() ? "(none)" : region,
                         probe.hand.size(), mayoral::running(probe), drawn == 0 ? std::string("not recorded") : std::to_string((now_ms - drawn) / 3600000) + " hour(s) ago");
            el->change_node(node, [&](world::NodeElection& ne) {
                ne.mayoral = probe;
                return true;
            });
            ++changed;
        }
    }
    if (changed != 0) world_->save_elections();   // (queues what the sweep changed for the writer's thread)
}

void PlayerSession::run_mayoral(Connection& conn, Clock::time_point now) {
    if (!world_) return;
    sweep_mayoral_commissions();
    if (!dead_) push_mayoral_hand(conn, now);
}

void PlayerSession::push_mayoral_hand(Connection& conn, Clock::time_point now) {
    if (mayoral_hand_node_ == 0 || !world_) return;
    const world::Elections* el = world_->elections();
    if (!el || el->mayor_node(account_id_) != mayoral_hand_node_) {   // (no longer this node's mayor: the menu is not asked for again)
        mayoral_hand_node_ = 0;
        return;
    }
    const world::NodeElection* e = el->node(mayoral_hand_node_);
    if (!e || e->mayoral.last_reroll_ms == mayoral_hand_drawn_ms_ || !room_for(2)) return;
    send_mayoral_hand(conn, mayoral_hand_node_, now);   // (the offer was drawn again since the hand the menu was sent)
}

// ---- the hand-in --------------------------------------------------------------------------------------------------------------------------------------------

bool PlayerSession::mayoral_pay_prepare(const quest::QuestInstance& q, const content::QuestRow& def, MayoralPay& pay) {
    pay = MayoralPay{};
    const world::Elections* el = world_ ? world_->elections() : nullptr;
    const world::MayoralData* data = world_ ? world_->mayoral().data() : nullptr;
    if (!el || !data || q.preview.zero() || q.node == 0) return true;   // (a commission of a board's card, or of no node: it has no mayor)
    const world::NodeElection* e = el->node(q.node);
    const world::MayorGuid guid{q.preview.a, q.preview.b, q.preview.c, q.preview.d};
    const world::MayoralCommission* c = e ? mayoral::find(e->mayoral, guid) : nullptr;
    const world::MayoralRecord* rec = c ? data->find(c->commission) : nullptr;
    if (!c || !rec) return true;   // (no mayor bought it, or it is so old the node forgot it: the quest's own pay is all)
    if (world_->node_leased(q.node)) {   // a change of the node is being stored: the count would land under it
        pay.why_not = "the commissions of node " + std::to_string(q.node) + " are being saved";
        return false;
    }
    pay.applies = true;
    pay.node = q.node;
    pay.guid = guid;
    pay.commission_name = rec->name;
    const int64_t now_ms = wall_ms();
    // node reputation: citizens of the node only (the table's Predicate is Node_IsPlayerCitizenOfNode); the row is worked out as the character would hold it after the reward
    if (rec->reputation > 0 && citizenship_.node_guid == q.node) {
        const world::ReputationRules& rules = reputation_rules_of();
        world::NodeRep rep = node_rep_.count(q.node) ? node_rep_.at(q.node) : world::NodeRep{};
        rules.decay(rep, now_ms);
        rules.add(q.node, rep, static_cast<double>(rec->reputation), now_ms);
        pay.reputation = rec->reputation;
        pay.extra.set_reputation = true;
        pay.extra.reputation = svc::NodeReputation{q.node, rep.reputation, rep.last_decay_ms};
    }
    // node currency: the base formula at the quest's level, times 1.5 for a Noble or an Aristocrat of the node (credited by pay_claim after combined purse-cap validation)
    std::optional<double> base;
    if (rec->currency_expr != 0) base = world_->mayoral().currency_base ? world_->mayoral().currency_base(rec->currency_expr, def.level) : mayoral_currency_base(rec->currency_expr, def.level);
    if (base) {
        const int rank = reputation_rank_at(q.node);
        const double modifier = rank == 3 || rank == 4 ? 1.5 : 1.0;   // ENodeReputationRank::Noble and Aristocrat
        pay.currency_asked = combat::rolled_quantity(*base * modifier);
    }
    pay.extra.mayoral = true;
    pay.extra.node = q.node;
    pay.extra.instance = mayoral::guid_hex(guid);
    pay.extra.done_ms = now_ms;
    return true;
}

void PlayerSession::mayoral_pay_apply(Connection& conn, const MayoralPay& pay, Clock::time_point now, bool emit_currency) {
    if (!pay.applies) return;
    (void)now;
    size_t hand_ins = 0;
    if (world::Elections* el = world_ ? world_->elections() : nullptr) {
        bool last = false;   // this hand-in is the one that reached the commission's count
        el->change_node(pay.node, [&](world::NodeElection& ne) {   // (the store has the count already: the world's node follows, and is queued again as the same rows)
            const bool counted = mayoral::count_hand_in(ne.mayoral, pay.guid, character_id_);
            if (const world::MayoralCommission* c = mayoral::find(ne.mayoral, pay.guid)) {
                hand_ins = c->done.size();
                const world::MayoralData* data = world_->mayoral().data();
                const world::MayoralRecord* rec = data ? data->find(c->commission) : nullptr;
                last = counted && rec && static_cast<int64_t>(hand_ins) >= rec->completion_count;
            }
            return counted;
        });
        if (last) world_->mayoral().sweep_soon();   // the commission ends now (the next tick's sweep, not up to its 5 seconds later): its node buffs start at the last hand-in
        world_->save_elections();
    }
    if (emit_currency && pay.currency > 0) {   // the purse is stored with the call: the client learns of it now
        pb_.set_currency(items::kNodeCurrency, wallet_.balance(items::kNodeCurrency));
        queue("ClientShowCurrencyCallout", [amount = pay.currency](bootstrap::PlayerBootstrap& pb) { return pb.currency_callout(items::kNodeCurrencyTier, amount); }, conn, /*must_build=*/true);
        queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, conn, /*must_build=*/true);
    }
    if (pay.reputation > 0) give_node_reputation(conn, pay.node, static_cast<double>(pay.reputation), "a mayor's commission");
    ++mayoral_paid_;
    spdlog::info("[mayoral] {}: handed in the mayor's commission {} of node {} (commission {}): node reputation +{}{}, node currency +{}{}; {} hand-in(s) now", name(), pay.commission_name, pay.node,
                 mayoral::guid_hex(pay.guid), pay.reputation, pay.reputation == 0 ? " (not a citizen of the node, or the table pays none)" : "", pay.currency,
                 pay.currency < pay.currency_asked ? " of " + std::to_string(pay.currency_asked) + " (the purse is full)" : (pay.currency_asked == 0 ? " (no node currency to pay)" : ""), hand_ins);
}

}}  // namespace aoc::worldd
