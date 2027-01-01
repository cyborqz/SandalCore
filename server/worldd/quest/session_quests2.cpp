// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/session_quests2.cpp  (quests, "do it and hand it in")
//
//  PlayerSession's members for playing a quest: the quest engine (quest/engine.h) is built over the
//  character's log whenever something happens that a quest may count (a conversation action, a kill, an interaction, the place the character stands at, the items it carries, a delivery
//  of crates) and says what the world has to do: give the rewards, take items, show a toast, take the finished quest out of the log.  This file does those things.
// ============================================================================

#include "session/player_session.h"

#include "bootstrap/character_setup.h"
#include "combat/combat_world.h"
#include "crafting/job.h"
#include "crafting/rewards.h"
#include "crafting/rules.h"
#include "crafting/station.h"
#include "content/content_db.h"
#include "dialogue/talk.h"
#include "protocol/repl/ability_rpc.h"
#include "protocol/repl/dialogue_rpc.h"
#include "world/city_nodes.h"
#include "protocol/repl/hit_rpc.h"
#include "protocol/repl/item_rpc.h"
#include "protocol/repl/move_packed.h"
#include "protocol/repl/storage_rpc.h"
#include "session/gm_travel.h"
#include "protocol/repl/rpc_fields.h"
#include "items/acquired.h"
#include "vendor/node_tax.h"
#include "vendor/sell_rules.h"
#include "quest/destiny.h"
#include "session/player_combat_side.h"
#include "quest/quest_wire.h"
#include "quest/registry_points.h"
#include "world/zoi_surface.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <set>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
namespace schema = ::aoc::protocol::schema;
namespace wire = ::aoc::protocol::wire;
using bootstrap::Role;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

/// How often the places, the items carried and the rules are looked at.
constexpr std::chrono::seconds kQuestTick{1};

}  // namespace

double PlayerSession::quest_clock(Clock::time_point now) { return pb_.setup().world_time + session_seconds(now); }

bool PlayerSession::roll_quest_reward(const std::vector<int64_t>& tables, int64_t quest, stats::SplitMix& rng, RolledQuestReward& out, const char* why) {
    out = RolledQuestReward{};
    if (tables.empty()) return false;
    const combat::RewardBook* book = world_ ? world_->rewards() : nullptr;
    const auto holds_all = [&](const combat::RewardBook* b) {
        return b != nullptr && std::all_of(tables.begin(), tables.end(), [&](int64_t t) { return b->table(t) != nullptr; });
    };
    std::optional<combat::RewardBook> local_book;
    if (!holds_all(book) && world_) {
        std::string why_not;
        if (auto made = world_->reward_book_of(tables, why_not)) {
            local_book.emplace(std::move(*made));
            if (!book || holds_all(&*local_book) || local_book->tables() > 0) book = &*local_book;
        }
    }
    if (!book) {
        if (quest_told_.insert("no reward tables").second) spdlog::warn("[session] {}: the reward tables of {} are not given: this world has no reward tables", name(), why);
        return false;
    }
    std::string err;
    auto run = gather_run(err);
    if (!run) {
        spdlog::warn("[session] {}: the reward tables of {} are not given: no stat run for the rolls ({})", name(), why, err);
        return false;
    }
    combat::RollContext ctx;
    ctx.npc = run.get();   // the expressions run as the character
    ctx.player_level = progress_.level;
    ctx.loot_max_level = progress_.level;
    ctx.avg_luck = combat::luck_of(*run);   // (a quest's reward is for the one player: his Luck)
    if (const quest::QuestBook* qb = world_->quests()) {   // the experience and the Glint of a quest follow its level (GetNarrativeContentLevel)
        if (const content::QuestRow* def = qb->quest(quest)) ctx.narrative_level = def->level;
    }
    ctx.rng = &rng;
    const GoodPosition at = checker_.good();
    const double gx = quest_giver_set_ ? quest_giver_x_ : at.x;
    const double gy = quest_giver_set_ ? quest_giver_y_ : at.y;
    const world::CityNodes* nodes = world_->city_nodes();
    int64_t ctx_node_guid = 0;
    if (nodes) {
        const world::NodeSite site = nodes->node_at(gx, gy);
        ctx.nodes = nodes;
        ctx.node = site.node_rank;
        ctx.biome = site.biome;
        if (const world::CityNodeInfo* info = nodes->by_rank(site.node_rank)) ctx_node_guid = info->guid;
    }
    ctx.citizen_node = citizenship_.node_guid;
    ctx.target_node = ctx_node_guid;
    ctx.reputation_rank = reputation_rank_at(ctx_node_guid);
    out.rolled = book->roll(tables, ctx);
    out.payout = items::classify_rolled_currencies(out.rolled.currencies, world_->currencies());
    out.node_guid = ctx_node_guid;
    out.giver_set = quest_giver_set_;
    out.giver_x = quest_giver_x_;
    out.giver_y = quest_giver_y_;
    for (const int64_t t : tables) out.held_tables += book->table(t) ? 1 : 0;
    return true;
}

bool PlayerSession::precheck_quest_effects_purse(const std::vector<quest::Effect>& effects, std::vector<std::optional<RolledQuestReward>>& prerolled, stats::SplitMix& rng_after,
                                                 int64_t* overflow_currency, bool* has_wallet_grant) {
    prerolled.assign(effects.size(), std::nullopt);
    rng_after = quest_rng_;
    bool any_new_wallet = false;
    std::map<int64_t, items::WalletGrant> total_wallet;
    // Account for wallet currency already promised to completed quests queued in quest_rewards_waiting_.
    for (const WaitingReward& w : quest_rewards_waiting_) {
        if (!w.prerolled) continue;
        for (const auto& [base_def, grant] : w.prerolled->payout.wallet) {
            items::merge_wallet_grant(total_wallet, base_def, grant.tier_guid, grant.amount);
        }
    }
    for (size_t i = 0; i < effects.size(); ++i) {
        const quest::Effect& e = effects[i];
        if ((e.kind != quest::Effect::Kind::GrantRewards && e.kind != quest::Effect::Kind::GrantTable) || e.tables.empty()) continue;
        RolledQuestReward rr;
        const char* why = e.kind == quest::Effect::Kind::GrantTable ? "a quest action" : "a finished quest";
        if (!roll_quest_reward(e.tables, e.quest, rng_after, rr, why)) continue;
        for (const auto& [base_def, grant] : rr.payout.wallet) {
            if (grant.amount > 0) any_new_wallet = true;
            items::merge_wallet_grant(total_wallet, base_def, grant.tier_guid, grant.amount);
        }
        prerolled[i] = std::move(rr);
    }
    if (has_wallet_grant) *has_wallet_grant = any_new_wallet;
    if (!any_new_wallet) return true;
    return items::wallet_grants_fit(wallet_, total_wallet, overflow_currency);
}

bool PlayerSession::quest_engine(Connection& conn, Clock::time_point now, const char* why, const std::function<void(quest::Engine&)>& fn, bool from_tick) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const dialogue::Book* book = world_ ? world_->dialogue() : nullptr;
    if (!quests_on_ || !qb || !book) return false;
    quest_last_now_ = now;
    const quest::QuestLog log_before = quest_log_;
    const auto facts = dialogue_facts(nullptr);
    dialogue::Evaluator ev(*book, *facts, [this](const std::string& what) {
        if (dialogue_told_.insert(what).second) spdlog::info("[session] {}: a condition of a quest could not be answered and does not hold: {} (told once)", name(), what);
    });
    const auto run_pass = [&](const std::set<int64_t>& skip_settle, std::vector<quest::Effect>& effects,
                              std::vector<std::optional<RolledQuestReward>>& prerolled, stats::SplitMix& rng_after,
                              int64_t& overflow_currency, bool& has_wallet_grant,
                              std::set<int64_t>* direct_quests = nullptr) -> bool {
        effects.clear();
        prerolled.clear();
        rng_after = quest_rng_;
        overflow_currency = 0;
        has_wallet_grant = false;
        quest::Engine engine(quest_log_, *qb, ev, *facts, effects, quest_clock(now));
        engine.set_sub_quests(world_->destiny_tracks());   // (the SubQuest objectives start their quests in a world that gives the Destiny tracks)
        if (!skip_settle.empty()) engine.set_skip_settle(skip_settle);
        fn(engine);
        if (direct_quests) *direct_quests = engine.direct_quests();
        return precheck_quest_effects_purse(effects, prerolled, rng_after, &overflow_currency, &has_wallet_grant);
    };
    const auto maybe_tick_purse_toast = [&]() {
        if (phase_in_done_ && (quest_purse_toast_at_ == Clock::time_point{} || now - quest_purse_toast_at_ >= std::chrono::seconds(10))) {
            quest_purse_toast_at_ = now;
            quest_toast(conn, "Your purse is full.", now);
        }
    };
    std::vector<quest::Effect> effects;
    std::vector<std::optional<RolledQuestReward>> prerolled;
    stats::SplitMix rng_after = quest_rng_;
    int64_t overflow_currency = 0;
    bool has_wallet_grant = false;
    std::set<int64_t> direct_quests;
    const bool fits = run_pass({}, effects, prerolled, rng_after, overflow_currency, has_wallet_grant, &direct_quests);
    const bool deferred_commit = has_wallet_grant && bags_commit_pending();
    if (deferred_commit || !fits) {
        // An unrelated background auto-completing quest held at the purse cap (or waiting on an in-flight bag commit) must not block unrelated quest starts, Destiny seeding, or other
        // quests during settle(). Skip ONLY quests NOT directly targeted by the current event: directly targeted completions (dialogue, kill, interact, turn-in, GM complete, etc.)
        // always fail closed, roll back quest_log_, and notify the player immediately.
        std::set<int64_t> skip;
        for (size_t i = 0; i < effects.size() && i < prerolled.size(); ++i) {
            if (!prerolled[i] || effects[i].quest == 0 || direct_quests.count(effects[i].quest) != 0) continue;
            bool pays = false;
            for (const auto& [base_def, grant] : prerolled[i]->payout.wallet) {
                if (grant.amount > 0) pays = true;
            }
            if (pays) skip.insert(effects[i].quest);
        }
        bool recovered = false;
        if (!skip.empty()) {
            quest_log_ = log_before;
            std::vector<quest::Effect> retry_effects;
            std::vector<std::optional<RolledQuestReward>> retry_prerolled;
            stats::SplitMix retry_rng = quest_rng_;
            int64_t retry_overflow = 0;
            bool retry_wallet = false;
            const bool retry_fits = run_pass(skip, retry_effects, retry_prerolled, retry_rng, retry_overflow, retry_wallet);
            if (retry_fits && !(retry_wallet && bags_commit_pending())) {
                effects = std::move(retry_effects);
                prerolled = std::move(retry_prerolled);
                rng_after = retry_rng;
                recovered = true;
            }
        }
        if (!recovered) {
            quest_log_ = log_before;
            if (deferred_commit) {
                spdlog::info("[session] {}: quest completion/reward deferred ({}): {}", name(), why, bags_committing_reason());
            } else {
                if (!from_tick) quest_toast(conn, "Your purse is full.", now);
                else maybe_tick_purse_toast();
                spdlog::info("[session] {}: quest completion/reward refused ({}): currency {} would exceed the purse cap", name(), why, overflow_currency);
            }
            return false;
        }
        if (deferred_commit) {
            spdlog::info("[session] {}: background quest completion deferred ({}): {}", name(), why, bags_committing_reason());
        } else if (from_tick) {
            maybe_tick_purse_toast();
            spdlog::info("[session] {}: quest completion/reward refused ({}): currency {} would exceed the purse cap", name(), why, overflow_currency);
        } else {
            spdlog::info("[session] {}: background quest completion held back ({}): currency {} would exceed the purse cap", name(), why, overflow_currency);
        }
    }
    quest_rng_ = rng_after;
    apply_quest_effects(conn, effects, now, &prerolled);
    if (quest_log_.wire_pending()) quest_sync(conn, why);
    push_destiny(conn);
    push_destiny_milestones(conn);
    return true;
}

void PlayerSession::apply_quest_effects(Connection& conn, std::vector<quest::Effect>& effects, Clock::time_point now, const std::vector<std::optional<RolledQuestReward>>* prerolled) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const auto quest_name = [&](int64_t record) {
        const content::QuestRow* d = qb ? qb->quest(record) : nullptr;
        return d ? d->name : std::to_string(record);
    };
    for (size_t i = 0; i < effects.size(); ++i) {
        const quest::Effect& e = effects[i];
        const RolledQuestReward* pre = (prerolled && i < prerolled->size() && (*prerolled)[i].has_value()) ? &*(*prerolled)[i] : nullptr;
        switch (e.kind) {
            case quest::Effect::Kind::GrantTable:
                if (quest_grants_.size() < 64) quest_grants_.insert(quest_grants_.end(), e.tables.begin(), e.tables.end());
                grant_quest_rewards(conn, e.tables, "a quest action", now, e.quest, pre);
                break;
            case quest::Effect::Kind::GrantRewards:
                grant_quest_rewards(conn, e.tables, "a finished quest", now, e.quest, pre);
                break;
            case quest::Effect::Kind::RemoveItems:
                take_quest_items(conn, e.items);
                break;
            case quest::Effect::Kind::Toast:
                quest_toast(conn, e.text, now);
                break;
            case quest::Effect::Kind::ObjectiveDone: {
                ++quest_objectives_done_;
                std::string objective = std::to_string(e.objective);
                if (const content::QuestRow* d = qb ? qb->quest(e.quest) : nullptr) {
                    for (const content::QuestObjectiveRow& o : d->objectives) {
                        if (o.guid == e.objective) objective = o.name;
                    }
                }
                spdlog::log(level_for(quests_logged_, 200), "[session] {}: finished the objective {} of quest {}", name(), objective, quest_name(e.quest));
                break;
            }
            case quest::Effect::Kind::QuestDone:   // (the quest leaves the log a moment later, tick_quests: the client is told it is done first)
                ++quests_finished_;
                spdlog::log(level_for(quests_logged_, 200), "[session] {}: finished quest {}", name(), quest_name(e.quest));
                break;
            case quest::Effect::Kind::QuestFailed:
                spdlog::log(level_for(quests_logged_, 200), "[session] {}: failed quest {}", name(), quest_name(e.quest));
                break;
            case quest::Effect::Kind::StartQuest: {
                const content::QuestRow* def = qb ? qb->quest(e.quest) : nullptr;
                const dialogue::Book* book = world_ ? world_->dialogue() : nullptr;
                if (!def || !book) break;
                if (e.parent != 0 && quest_log_.find(def->guid)) break;   // (a SubQuest objective asks again while the quest it asked for waits behind this effect: nothing to say)
                const auto facts = dialogue_facts(nullptr);
                dialogue::Evaluator ev(*book, *facts);
                const quest::Create c = quest_log_.can_start(def, ev, /*bypass_rules=*/false);
                if (c == quest::Create::Ok) start_quest(conn, *def, 0, e.parent != 0 ? "a SubQuest objective started it" : "a quest action started it", now);
                else spdlog::log(level_for(quests_logged_, 200), "[session] {}: {} would start quest {}: not taken, {}", name(), e.parent != 0 ? "a SubQuest objective" : "a quest action", def->name, quest::create_name(c));
                break;
            }
            case quest::Effect::Kind::Told:
                if (quest_told_.insert(e.text).second) spdlog::info("[session] {}: {} (told once)", name(), e.text);
                break;
        }
    }
}

// ---- rewards ---------------------------------------------------------------------------------------------------------------------------------------------------

void PlayerSession::grant_quest_rewards(Connection& conn, const std::vector<int64_t>& tables, const char* why, Clock::time_point now, int64_t quest,
                                        const RolledQuestReward* prerolled) {
    if (tables.empty()) return;
    // behind rewards that wait already (they are given in order)
    if (!quest_rewards_waiting_.empty() || !deliver_quest_rewards(conn, tables, why, now, quest, prerolled)) {
        WaitingReward w;
        w.tables = tables;
        w.why = why ? why : "";
        w.quest = quest;
        if (prerolled) {
            w.prerolled = *prerolled;
        } else {
            RolledQuestReward rolled_now;
            if (roll_quest_reward(tables, quest, quest_rng_, rolled_now, why)) w.prerolled = std::move(rolled_now);
        }
        quest_rewards_waiting_.push_back(std::move(w));
    }
}

bool PlayerSession::deliver_quest_rewards(Connection& conn, const std::vector<int64_t>& tables, const char* why, Clock::time_point now, int64_t quest,
                                          const RolledQuestReward* prerolled, bool* purse_full_told) {
    if (bags_commit_pending()) return false;   // defer quest reward delivery until the in-flight trade/crate commit settles
    if (!world_) return true;
    if (!room_for(16 + world_->auto_grants().size() + 6)) return false;   // (the frames of the reward wait for room in the reply queue)
    RolledQuestReward fresh;
    const RolledQuestReward* rr = prerolled;
    if (!rr) {
        if (!roll_quest_reward(tables, quest, quest_rng_, fresh, why)) return true;
        rr = &fresh;
    }
    int64_t overflow_currency = 0;
    if (!items::wallet_grants_fit(wallet_, rr->payout.wallet, &overflow_currency)) {
        if (purse_full_told) {
            // Deferred reward in quest_rewards_waiting_: NEVER drop it; hold safely in queue until purse has room, toasting once.
            if (!*purse_full_told) {
                *purse_full_told = true;
                quest_toast(conn, "Your purse is full.", now);
                spdlog::info("[session] {}: deferred quest reward waiting ({}): currency {} would exceed the purse cap", name(), why, overflow_currency);
            }
            return false;
        }
        quest_toast(conn, "Your purse is full.", now);
        spdlog::info("[session] {}: quest rewards refused ({}): currency {} would exceed the purse cap", name(), why, overflow_currency);
        return true;
    }
    const combat::Rolled& rolled = rr->rolled;
    gather::Harvest h;
    h.durability_loss = 0;
    h.items = rolled.loot;
    h.items.insert(h.items.end(), rolled.direct.begin(), rolled.direct.end());
    h.items.insert(h.items.end(), rr->payout.carried_items.begin(), rr->payout.carried_items.end());
    // a quest-bound crate is carried, not stored (ONE call places it)
    if (const quest::QuestBook* qb = world_->quests()) {
        for (auto it = h.items.begin(); it != h.items.end();) {
            if (qb->crate_of(it->item) != 0 && qb->item_links(it->item) && carry_quest_crate(conn, *it, now)) it = h.items.erase(it);
            else ++it;
        }
    }
    int64_t node_xp = 0, weapon_xp = 0;
    for (const combat::RolledXp& x : rolled.xp) {
        if (x.type == "Adventuring") h.adventuring_xp += x.amount;
        else if (x.type == "NodeActivity") node_xp += x.amount;
        else if (x.type == "Weapon") weapon_xp += x.amount;
    }
    h.tables = rolled.tables;
    h.gated = rolled.gated;
    // Credit wallet currencies BEFORE deliver_harvest so items and wallet persist together in one hand_over_inventory call.
    std::vector<std::pair<int64_t, items::WalletGrant>> wallet_grants;
    for (const auto& [base_def, grant] : rr->payout.wallet) {
        if (grant.amount <= 0) continue;
        const int64_t added = wallet_.give_currency(base_def, grant.amount);
        if (added > 0) {
            pb_.set_currency(base_def, wallet_.balance(base_def));
            wallet_grants.emplace_back(base_def, items::WalletGrant{grant.tier_guid, added});
            inventory_dirty_ = true;
            inventory_changed_ = true;
        }
    }
    HarvestFrame frame;
    frame.what = std::string("the rewards of ") + why;
    frame.harvest = &h;
    frame.tag = "quest";
    deliver_harvest(conn, now, frame);
    if (!wallet_grants.empty()) {
        for (const auto& [base_def, grant] : wallet_grants) {
            (void)base_def;
            queue("ClientShowCurrencyCallout", [tier = grant.tier_guid, amount = grant.amount](bootstrap::PlayerBootstrap& pb) {
                return pb.currency_callout(tier, amount);
            }, conn, /*must_build=*/true);
        }
        queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, conn, /*must_build=*/true);
    }
    if (rr->payout.reputation > 0 && rr->node_guid != 0) {
        give_node_reputation(conn, rr->node_guid, static_cast<double>(rr->payout.reputation), "a quest reward");
    }
    ++quest_rewards_given_;
    // the town: where the NPC stands that the character talks to (else where the character stands); only a real town (one of the nodes that grow) gets the experience
    const GoodPosition at = checker_.good();
    const world::CityNodes* nodes = world_->city_nodes();
    std::string node_note;
    if (node_xp > 0) {
        double gx = at.x, gy = at.y;
        if (rr->giver_set) {
            gx = rr->giver_x;
            gy = rr->giver_y;
        } else if (quest_giver_set_) {
            gx = quest_giver_x_;
            gy = quest_giver_y_;
        }
        const world::CityNodeInfo* town = nullptr;
        if (nodes) town = nodes->by_rank(nodes->node_at(gx, gy).node_rank);
        world::NodeControl* control = world_->node_control();
        // Node levels: contributed by MrJambix in #19.
        if (town && town->levelable && control && world_->add_node_experience(town->guid, node_xp, "a quest reward")) {   // Nodes 2: times the node rate, with the rest
            node_note = "; " + std::to_string(node_xp) + " node experience (x" + std::to_string(world_->node_experience_rate()) + ") to " + town->display_name;
        } else {
            node_note = "; " + std::to_string(node_xp) + " node experience goes nowhere (" +
                        (!control ? "no node service" : town ? town->display_name + " is not a town that grows" : "the giver stands in no node") + ")";
        }
    }
    spdlog::log(level_for(quests_logged_, 200), "[session] {}: quest rewards ({}): {} table(s) named, {} in the reward book, {} rolled with their sub tables, {} item stack(s), {} wallet currency grant(s), Adventuring +{} XP{}{}{}", name(), why, tables.size(), rr->held_tables,
                rolled.tables, h.items.size(), wallet_grants.size(), h.adventuring_xp, node_note, weapon_xp > 0 ? ", weapon experience " + std::to_string(weapon_xp) + " not modelled" : "",
                rolled.gated > 0 ? ", " + std::to_string(rolled.gated) + " formula(s) did not run" : "");
    return true;
}

void PlayerSession::take_quest_items(Connection& conn, const std::vector<std::pair<int64_t, int64_t>>& items) {
    items::Outcome all;
    all.ok = true;
    for (const auto& [record, quantity] : items) {
        const int64_t have = inventory_.count_of(record);
        const int64_t take = quantity <= 0 ? have : std::min(quantity, have);
        if (take <= 0) continue;
        items::Outcome o = inventory_.take(record, take);
        if (!o.ok) continue;
        all.events.insert(all.events.end(), std::make_move_iterator(o.events.begin()), std::make_move_iterator(o.events.end()));
    }
    send_taken_items(conn, all);
}

void PlayerSession::take_item_stacks(Connection& conn, const std::vector<std::pair<std::string, int32_t>>& stacks) {
    items::Outcome all;
    all.ok = true;
    for (const auto& [guid, quantity] : stacks) {
        const svc::InventoryItem* held = inventory_.find_guid(guid);
        if (!held || quantity <= 0 || quantity > held->quantity) continue;
        const svc::ItemContainer container = held->container;
        const int slot = held->slot;
        items::Outcome o = inventory_.consume(container, slot, guid, quantity);
        if (!o.ok) continue;
        for (items::Event& e : o.events) e.instigated = false;   // as take(): the Remove of a hand-in names nobody
        all.events.insert(all.events.end(), std::make_move_iterator(o.events.begin()), std::make_move_iterator(o.events.end()));
    }
    send_taken_items(conn, all);
}

void PlayerSession::send_taken_items(Connection& conn, const items::Outcome& all) {
    if (all.events.empty()) return;
    inventory_dirty_ = true;
    inventory_changed_ = true;
    ++items_applied_;
    const std::vector<bootstrap::ItemEvent> events = item_events_for(all);
    for (size_t at = 0; at < events.size(); at += bootstrap::kMaxEventsPerChain) {
        const std::vector<bootstrap::ItemEvent> part(events.begin() + static_cast<std::ptrdiff_t>(at),
                                                     events.begin() + static_cast<std::ptrdiff_t>(std::min(events.size(), at + bootstrap::kMaxEventsPerChain)));
        queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, conn, /*must_build=*/true);
    }
    spdlog::info("[session] {}: {} item event(s) took the items a quest asked for", name(), events.size());
}

void PlayerSession::quest_toast(Connection& conn, const std::string& text, Clock::time_point now) {
    constexpr int32_t kCalloutType = 1, kCalloutPointSize = 32;
    constexpr std::chrono::seconds kCalloutLife{3};
    const int64_t ticks = items::ticks_of_ms(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    const uint64_t key = (static_cast<uint64_t>(pb_.setup().player_id) << 32) | (0x40000000u + gather_callout_seq_++);
    queue("a callout", [text, ticks, key](bootstrap::PlayerBootstrap& pb) { return pb.callout_add(text, kCalloutType, kCalloutPointSize, ticks, key); }, conn);
    gather_callouts_.push_back({now + kCalloutLife, key});
}

// ---- what a quest counts -------------------------------------------------------------------------------------------------------------------------------------------

void PlayerSession::run_talk_actions(Connection& conn, const dialogue::Result& r, const world::WorldActor& npc, Clock::time_point now) {
    if (r.actions.empty() || !quests_on_) return;
    const int64_t instance = npc.npc.instance_guid;
    quest_giver_x_ = npc.x;
    quest_giver_y_ = npc.y;
    quest_giver_set_ = true;
    quest_engine(conn, now, "a conversation", [&](quest::Engine& eng) {
        for (const dialogue::Result::Run& run : r.actions) {
            const std::string& a = run.action.action;
            if (a == "CompleteDialogueObjective" || a == "IncrementDialogueObjective") {
                const bool complete = a == "CompleteDialogueObjective";
                if (!eng.dialogue_turn_in(run.action, complete)) {   // quests: a hand-in objective the talk names
                    eng.dialogue(instance, run.visited.empty() ? r.visited : run.visited, complete, run.action.quest, run.action.objective);
                }
            }
            else eng.dialogue_action(run.action);
        }
    });
    quest_giver_set_ = false;
}

void PlayerSession::quest_kill(Connection& conn, const combat::KillReward& k, Clock::time_point now) {
    if (!quests_on_ || k.instance == 0 || quest_log_.instances().empty()) return;
    // every kill reaches the engine: it also hands out the quest items the creature drops for an active objective of ANY kind (a Collect objective's drops included); only the creature's
    // tags (a lookup in the population data) are worked out when an active Kill objective asks by tag query
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    std::set<std::string> tags;
    if (qb && quest::listens(quest_log_, *qb, "Kill", [](const content::QuestObjectiveRow& r) { return r.kill_query != nullptr; })) tags = creature_tags(k);
    quest_engine(conn, now, "a kill", [&](quest::Engine& eng) { eng.kill(k.instance, k.elite, tags); });
}

std::set<std::string> PlayerSession::creature_tags(const combat::KillReward& k) const {
    std::set<std::string> out;
    const auto add = [&out](std::string tag) {   // a tag and every parent of it, in lower case
        std::transform(tag.begin(), tag.end(), tag.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        while (!tag.empty()) {
            out.insert(tag);
            const size_t dot = tag.rfind('.');
            if (dot == std::string::npos) break;
            tag.resize(dot);
        }
    };
    add("character");   // every creature is a Character (the parent of the creature kinds: character.beast.wolf ...)
    const spawns::AreaReport* area = world_ ? world_->area_report() : nullptr;
    const content::PopulationData* data = area ? area->data.get() : nullptr;
    if (!data) return out;
    // the population's tags the way the spawn filter reads them: the instance's, its asset sets' and the asset's
    if (const auto it = data->instances.find(k.instance); it != data->instances.end()) {
        for (const std::string& t : it->second.tags) add(t);
        for (const int64_t set : it->second.asset_sets) {
            if (const auto st = data->asset_set_tags.find(set); st != data->asset_set_tags.end()) {
                for (const std::string& t : st->second) add(t);
            }
        }
    }
    const world::WorldActor* actor = registry_ && k.npc != 0 ? registry_->find(k.npc) : nullptr;
    if (actor) {
        if (const auto it = data->assets.find(actor->npc.asset_guid); it != data->assets.end()) {
            for (const std::string& t : it->second.tags) add(t);
        }
    }
    return out;
}

void PlayerSession::quest_ability(Connection& conn, int64_t ability, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || ability == 0 || quest_log_.instances().empty()) return;
    const bool listened = quest::listens(quest_log_, *qb, "UseAbility", [ability](const content::QuestObjectiveRow& r) {
        return std::find(r.abilities.begin(), r.abilities.end(), ability) != r.abilities.end();
    });
    if (!listened) return;
    quest_engine(conn, now, "an ability was used", [&](quest::Engine& eng) { eng.ability(ability, combat_flag_); });
}

void PlayerSession::quest_collected(Connection& conn, const char* how, int64_t item, int64_t count, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || item == 0 || count <= 0 || quest_log_.instances().empty()) return;
    const std::string kind = how;
    const bool listened = quest::listens(quest_log_, *qb, "Collect", [&](const content::QuestObjectiveRow& r) {
        return r.collect_type == kind && std::find(r.items.begin(), r.items.end(), item) != r.items.end();
    });
    if (!listened) return;
    quest_engine(conn, now, "an item was put on or sold", [&](quest::Engine& eng) { eng.collected(kind, item, count); });
}

void PlayerSession::quest_crate_sold(Connection& conn, int64_t item, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || item == 0 || quest_log_.instances().empty()) return;
    const int64_t crate_type = qb->crate_of(item);
    if (crate_type == 0) return;   // (the item is no crate of the data)
    const bool listened = quest::listens(quest_log_, *qb, "TurnIn", [crate_type](const content::QuestObjectiveRow& r) {
        return r.crate && std::find(r.crate_types.begin(), r.crate_types.end(), crate_type) != r.crate_types.end();
    });
    if (!listened) return;
    int64_t taken = 0;
    // the crate TYPE alone is given (item 0): an objective that lists crate items, as the construction supplies and an event's do, never takes a crate that was sold
    quest_engine(conn, now, "a commodity crate was sold", [&](quest::Engine& eng) { taken = eng.deposit(0, crate_type, 1); });
    spdlog::log(level_for(quests_logged_, 200), "[session] {}: the commodity crate {} (crate type {}) was sold{}", name(), item, crate_type,
                taken > 0 ? "; it counted for a crate objective" : std::string());
}

void PlayerSession::kill_for_tests(Connection& conn, const combat::KillReward& kill, Clock::time_point now) {
    apply_kill(conn, kill, now);   // (the combat world gives a kill through the tick; the area test world has no combat world)
}

void PlayerSession::set_fight_for_tests(bool in_fight) {
    if (combat_side_) combat_side_->wants_in_combat = in_fight;
    combat_flag_ = in_fight;   // (the bit the quests read: the combat tick sets it from the world's timer, and the area test world has no such timer)
}

void PlayerSession::quest_shrine(Connection& conn, int64_t place, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb || quest_log_.instances().empty()) return;
    const std::vector<int64_t>& icds = qb->shrine_icds(place);
    if (icds.empty()) return;
    quest_engine(conn, now, "an Emberspring", [&](quest::Engine& eng) {
        for (const int64_t icd : icds) eng.interact(icd, 0);
    });
}

void PlayerSession::construction_crate_equipped(int64_t item_record) {
    if (!quests_on_ || quest_crate_events_.size() >= 64) return;
    CrateEvent e;
    e.item = item_record;
    quest_crate_events_.push_back(e);
}

void PlayerSession::construction_deposit(int64_t node, int64_t building_or_project, int64_t item_record, int32_t count) {
    if (!quests_on_ || count <= 0 || quest_crate_events_.size() >= 64) return;
    CrateEvent e;
    e.deposit = true;
    e.node = node;
    e.project = building_or_project;
    e.item = item_record;
    e.count = count;
    quest_crate_events_.push_back(e);
}

bool PlayerSession::carry_quest_crate(Connection& conn, const combat::RolledItem& crate, Clock::time_point now) {
    // A crate a quest gives goes to the back like a made one (the cargo slot holds ONE crate).  With the slot taken, or for an item that is no carried crate, the caller keeps it among the other
    // rewards (the bag): the reward is not lost.
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!db || crate.quantity != 1) return false;
    std::string error;
    const auto rec = db->item(crate.item, error);
    if (!rec) return false;
    const auto info = item_catalog().info(crate.item);
    if (!info || !info->cargo_crate()) return false;
    if (inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold)) {
        say(conn, "You are already carrying a crate.", now);
        spdlog::info("[session] {}: a quest gives the crate {}: a crate is carried already, so it goes into the bag", name(), rec->name);
        return false;
    }
    svc::InventoryItem it;
    it.container = svc::ItemContainer::Equipment;
    it.slot = items::equip::CargoHold;
    it.item_record_id = crate.item;
    it.instance_guid = fresh_guid();
    it.quantity = 1;
    it.quality = crate.quality > 0 ? crate.quality : std::max(1, rec->default_quality);
    it.durability = rec->max_durability_at(it.quality);
    it.created_at_ms = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() * 1000;
    const items::Outcome o = inventory_.grant_cargo(it, item_catalog());
    if (!o.ok) {
        spdlog::info("[session] {}: a quest gives the crate {}: it cannot be carried ({}), so it goes into the bag", name(), rec->name, o.refusal);
        return false;
    }
    apply_outcome(conn, o, "a quest crate was given");
    spdlog::info("[session] {}: a quest gives the crate {}: it is carried on the back", name(), rec->name);
    return true;
}

void PlayerSession::tick_quests(Connection& conn, Clock::time_point now) {
    // what the construction crates noted (a crate picked up at a station, crates put into a building under construction)
    while (!quest_crate_events_.empty()) {
        const CrateEvent e = quest_crate_events_.front();
        quest_crate_events_.pop_front();
        if (quest_log_.instances().empty()) continue;
        const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
        if (!qb) continue;
        int64_t taken = 0;
        if (!e.deposit) {
            quest_engine(conn, now, "a construction crate", [&](quest::Engine& eng) {
                eng.notified("ConstructionCrateEquipped", 0);
                eng.collected("Equip", e.item, 1);
            });
        } else {
            quest_engine(conn, now, "a construction deposit", [&](quest::Engine& eng) {
                for (int32_t i = 0; i < e.count; ++i) eng.notified("ContributedToServiceBuildingConstruction", 0);
                taken = eng.deposit(e.item, qb->crate_of(e.item), e.count);
            });
            spdlog::log(level_for(quests_logged_, 200), "[session] {}: {} crate(s) of item {} put into project {} of node {}{}", name(), e.count, e.item, e.project, e.node,
                        taken > 0 ? "; " + std::to_string(taken) + " counted for a crate objective" : std::string());
        }
    }
    // a quest that is done leaves the log a moment after the client was told it is done (the game takes it out a tick later; here the client has had 1.5 s to show it)
    if (quests_on_ && !quest_log_.instances().empty()) {
        constexpr double kDoneStays = 1.5;
        const double clock = quest_clock(now);
        std::vector<std::pair<int64_t, const char*>> leaving;
        for (const quest::QuestInstance& q : quest_log_.instances()) {
            if (q.status == quest::Status::Active || q.wire_dirty || clock - q.end_time < kDoneStays) continue;
            leaving.emplace_back(q.record, q.status == quest::Status::Completed ? "finish" : "fail");
        }
        for (const auto& [record, kind] : leaving) end_quest(conn, record, kind, now);
    }
    // rewards that waited for room in the reply queue
    while (!quest_rewards_waiting_.empty()) {
        WaitingReward& w = quest_rewards_waiting_.front();
        const RolledQuestReward* pre = w.prerolled ? &*w.prerolled : nullptr;
        if (!deliver_quest_rewards(conn, w.tables, w.why.c_str(), now, w.quest, pre, &w.purse_full_told)) break;
        quest_rewards_waiting_.pop_front();
    }
    if (quest_recheck_) {   // a certification changed or a group was joined: a Destiny task's rule is looked at now
        quest_recheck_ = false;
        quest_checked_ = Clock::time_point{};
    }
    if (now - quest_checked_ < kQuestTick) return;
    quest_checked_ = now;
    tick_quest_givers(conn, now);   // (also for a character with an empty log: the NPCs around it have quests to give)
    if (quest_log_.instances().empty()) return;
    quest_engine(conn, now, "a quest tick", [&](quest::Engine& eng) {
        eng.settle();   // the items carried (Collect), the rules (Custom), the objectives that wake up
        if (phase_in_done_ && eng.wants_position()) {
            const GoodPosition at = checker_.good();
            eng.position(at.x, at.y, at.z);
        }
    }, /*from_tick=*/true);
}

// ---- the Destiny window ----------------------------------------------------------------------------------------------------------------------------------------

void PlayerSession::seed_destiny(Connection& conn, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const dialogue::Book* book = world_ ? world_->dialogue() : nullptr;
    if (!quests_on_ || !qb || !book || !world_->destiny_tracks()) return;
    // the tasks that were finished and paid before the claims began come back once, to be claimed one more time: at the first look after the login, and never again (the mark is in the log,
    // which this tick saves; quest/destiny.h).  A login that ends before this look re-opens them at the next one: nothing was changed.
    if (quest_log_.variable(quest::kDestinyTasksReopened) == 0 && !qb->destiny_tasks().empty()) {
        destiny_reopened_ = quest::destiny_reopen_tasks(*qb, quest_log_, quest_clock(now));
        spdlog::info("[session] {}: the one-time re-open of the Destiny tasks: {} task(s) re-opened for a claim; the mark is set", name(), destiny_reopened_);
        if (destiny_reopened_ != 0) quest_sync(conn, "the Destiny tasks were re-opened");
    }
    const auto facts = dialogue_facts(nullptr);
    dialogue::Evaluator ev(*book, *facts);
    for (const content::QuestRow* def : quest::destiny_seeds(*qb, quest_log_, ev)) {
        if (quest_log_.can_start(def, ev, /*bypass_rules=*/false) != quest::Create::Ok) continue;   // (a quest started before this one may have taken it)
        ++destiny_seeded_;
        start_quest(conn, *def, 0, "a Destiny track the character's level opens", now);
    }
}

std::vector<repl::DestinyTrackReply> PlayerSession::destiny_reply(const std::vector<int64_t>& asked) const {
    std::vector<repl::DestinyTrackReply> reply;
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!qb) return reply;
    for (const quest::DestinyAnswer& a : quest::destiny_answers(*qb, quest_log_, asked)) {
        repl::DestinyTrackReply r;
        r.track_quest = a.track_quest;
        r.guid[0] = a.guid.a;
        r.guid[1] = a.guid.b;
        r.guid[2] = a.guid.c;
        r.guid[3] = a.guid.d;
        r.completed = a.completed;
        r.total = a.total;
        r.active = a.active;
        reply.push_back(r);
    }
    return reply;
}

void PlayerSession::push_destiny(Connection& conn) {
    if (destiny_asked_.empty() || !quests_on_ || !world_ || !world_->quests()) return;
    std::vector<repl::DestinyTrackReply> reply = destiny_reply(destiny_asked_);
    if (reply == destiny_told_ || !room_for(1)) return;
    destiny_told_ = reply;
    ++destiny_answers_;
    spdlog::log(level_for(destiny_logged_, 20), "[session] {}: the Destiny window's tracks changed: the client is told again ({} track(s))", name(), reply.size());
    queue("ClientReceiveDestinyClientData", [reply = std::move(reply)](bootstrap::PlayerBootstrap& pb) { return pb.destiny_client_data(reply); }, conn, /*must_build=*/true);
}

void PlayerSession::on_destiny_client_data(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb) {
        ++destiny_refused_;
        spdlog::log(level_for(destiny_logged_, 20), "[session] {}: ServerGetDestinyClientData is ignored: quests are off for this character", name());
        return;
    }
    if (!within_budget(destiny_budget_, "ServerGetDestinyClientData", now) || !room_for(1)) return;
    // the tracks the client names, in its order; a call that does not read names none (and gets the empty answer: the window keeps its tracks locked)
    const std::vector<int64_t> asked = repl::parse_destiny_request(rpc.call, quest::kMaxDestinyRequest);
    std::vector<repl::DestinyTrackReply> reply = destiny_reply(asked);
    destiny_asked_ = asked;
    destiny_told_ = reply;
    ++destiny_answers_;
    spdlog::log(level_for(destiny_logged_, 20), "[session] {}: the Destiny window asks for {} track(s){}: {} answered, {} of them open", name(), asked.size(), rpc.call.decoded ? "" : " (the call does not read)", reply.size(),
                std::count_if(reply.begin(), reply.end(), [](const repl::DestinyTrackReply& r) { return r.active; }));
    queue("ClientReceiveDestinyClientData", [reply = std::move(reply)](bootstrap::PlayerBootstrap& pb) { return pb.destiny_client_data(reply); }, conn, /*must_build=*/true);
}

// ---- the milestones and the Claim ------------------------------------------------------------------------------------------------------------------------------

namespace {

/// The most previews and the most items in one preview an answer holds (a track has four milestones; the codec refuses more than 256 items).
constexpr size_t kMaxMilestonePreviews = 16, kMaxPreviewItems = 64;

/// The FItemInstance a reward box lists for a rolled item: its quantity (at least one), its quality (the item record's default when the roll gave none) and the durability of that quality.
repl::ItemInstance reward_preview_item(const combat::RolledItem& it, const content::ContentDb* db, int64_t created_ms) {
    std::string error;
    const auto rec = db ? db->item(it.item, error) : std::nullopt;
    svc::InventoryItem item;
    item.item_record_id = it.item;
    item.quantity = static_cast<int32_t>(std::clamp<int64_t>(it.quantity, 1, 1000000));
    item.quality = it.quality > 0 ? it.quality : (rec ? std::max(1, rec->default_quality) : 1);
    item.durability = rec ? static_cast<float>(rec->max_durability_at(item.quality)) : 0.0f;
    item.created_at_ms = created_ms;
    return items::to_instance(item);
}

/// One byte for each milestone: 1 when its quest is held (the Claim button is lit), 2 when it was claimed.
std::vector<uint8_t> milestone_flags(const quest::QuestBook& qb, const quest::QuestLog& log, const content::DestinyTrackRow& track) {
    std::vector<uint8_t> out;
    for (const quest::DestinyMilestone& m : quest::destiny_milestones(qb, log, track)) out.push_back(static_cast<uint8_t>((m.held ? 1 : 0) | (m.claimed ? 2 : 0)));
    return out;
}

}  // namespace

std::vector<repl::DestinyMilestonePreview> PlayerSession::destiny_previews(const content::DestinyTrackRow& track) {
    std::vector<repl::DestinyMilestonePreview> out;
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!qb) return out;
    std::vector<quest::DestinyMilestone> list = quest::destiny_milestones(*qb, quest_log_, track);
    if (list.size() > kMaxMilestonePreviews) list.resize(kMaxMilestonePreviews);
    // the tables roll from the world's book, else from one made of just these tables
    const combat::RewardBook* book = world_->rewards();
    std::optional<combat::RewardBook> local_book;
    if (!book) {
        std::vector<int64_t> roots;
        for (const quest::DestinyMilestone& m : list) {
            if (const content::QuestRow* d = qb->quest(m.child)) roots.insert(roots.end(), d->rewards.begin(), d->rewards.end());
        }
        std::string why_not;
        if (auto made = world_->reward_book_of(roots, why_not)) {
            local_book.emplace(std::move(*made));
            book = &*local_book;
        } else if (quest_told_.insert("no milestone reward tables").second) {
            spdlog::info("[session] {}: the milestones' rewards are not shown: {} (told once)", name(), why_not);
        }
    }
    std::string err;
    std::unique_ptr<stats::CharacterStats::Evaluation> run = book ? gather_run(err) : nullptr;
    if (book && !run && quest_told_.insert("no milestone stat run").second) spdlog::info("[session] {}: the milestones' rewards are not shown: no stat run for the rolls ({}) (told once)", name(), err);
    const content::ContentDb* db = world_->content();
    const int64_t created_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    stats::SplitMix rng{0x7e57ab1edea1f00dull};   // (the 23 tables of the data have one container and no dice; a fixed seed keeps a table that had some from changing between two looks)
    for (const quest::DestinyMilestone& m : list) {
        repl::DestinyMilestonePreview p;
        p.quest = m.child;
        p.claimed = m.claimed;
        const content::QuestRow* def = qb->quest(m.child);
        if (def) {
            for (const int64_t t : def->rewards) p.reward.source_reward_tables.emplace_back(static_cast<uint64_t>(t), repl::kRewardTableTypeId);
            if (book && run) {
                combat::RollContext ctx;
                ctx.npc = run.get();   // the expressions run as the character
                ctx.player_level = progress_.level;
                ctx.loot_max_level = progress_.level;
                ctx.avg_luck = combat::luck_of(*run);
                ctx.narrative_level = def->level;
                ctx.rng = &rng;
                if (const world::CityNodes* nodes = world_->city_nodes()) {
                    const GoodPosition at = checker_.good();
                    const world::NodeSite site = nodes->node_at(at.x, at.y);
                    ctx.nodes = nodes;
                    ctx.node = site.node_rank;
                    ctx.biome = site.biome;
                }
                const combat::Rolled rolled = book->roll(def->rewards, ctx);
                for (const std::vector<combat::RolledItem>* group : {&rolled.loot, &rolled.direct}) {
                    for (const combat::RolledItem& it : *group) {
                        if (p.reward.items.size() >= kMaxPreviewItems) break;
                        p.reward.items.push_back(reward_preview_item(it, db, created_ms));
                    }
                }
            }
        }
        out.push_back(std::move(p));
    }
    return out;
}

void PlayerSession::send_destiny_milestones(Connection& conn, const content::DestinyTrackRow& track) {
    std::vector<repl::DestinyMilestonePreview> previews = destiny_previews(track);
    ++destiny_milestone_answers_;
    queue("ClientReceiveDestinyTrackMilestoneRewards", [root = track.track_quest, previews = std::move(previews)](bootstrap::PlayerBootstrap& pb) { return pb.destiny_milestone_rewards(root, previews); }, conn,
          /*must_build=*/true);
}

void PlayerSession::on_destiny_milestones(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb) {
        ++destiny_refused_;
        spdlog::log(level_for(destiny_logged_, 20), "[session] {}: ServerGetDestinyTrackMilestoneRewards is ignored: quests are off for this character", name());
        return;
    }
    if (!within_budget(destiny_milestone_budget_, "ServerGetDestinyTrackMilestoneRewards", now) || !room_for(2)) return;
    const std::optional<int64_t> asked = repl::parse_destiny_milestone_request(rpc.call);
    if (!asked) {   // a call that does not read: no answer
        ++destiny_refused_;
        spdlog::log(level_for(destiny_logged_, 20), "[session] {}: ServerGetDestinyTrackMilestoneRewards does not read: not answered", name());
        return;
    }
    const content::DestinyTrackRow* track = qb->destiny_track(*asked);
    if (!track) {   // a quest that is no track: an answer with no milestones
        ++destiny_milestone_answers_;
        spdlog::log(level_for(destiny_logged_, 20), "[session] {}: the Destiny window asks the milestones of {}, which is no track: an empty answer", name(), *asked);
        queue("ClientReceiveDestinyTrackMilestoneRewards", [root = *asked](bootstrap::PlayerBootstrap& pb) { return pb.destiny_milestone_rewards(root, {}); }, conn, /*must_build=*/true);
        return;
    }
    destiny_milestones_told_[track->track_quest] = milestone_flags(*qb, quest_log_, *track);
    spdlog::log(level_for(destiny_logged_, 20), "[session] {}: the Destiny window asks the milestones of track {}: {} of them", name(), track->track_quest, destiny_milestones_told_[track->track_quest].size());
    send_destiny_milestones(conn, *track);
}

void PlayerSession::push_destiny_milestones(Connection& conn) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (destiny_milestones_told_.empty() || !quests_on_ || !qb) return;
    for (auto& [root, told] : destiny_milestones_told_) {
        const content::DestinyTrackRow* track = qb->destiny_track(root);
        if (!track) continue;
        std::vector<uint8_t> flags = milestone_flags(*qb, quest_log_, *track);
        if (flags == told || !room_for(2)) continue;
        told = std::move(flags);
        spdlog::log(level_for(destiny_logged_, 20), "[session] {}: the milestones of track {} changed: the client is told again", name(), root);
        send_destiny_milestones(conn, *track);
    }
}

bool PlayerSession::destiny_claim_held(int64_t quest) const {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const quest::QuestInstance* q = qb ? quest_log_.find(quest) : nullptr;
    return q && quest::destiny_held(*qb, *q);
}

void PlayerSession::refuse_claim(const char* kind, const std::string& what) {
    ++destiny_claims_refused_;
    if (quest_told_.insert(std::string("claim refused: ") + kind).second) spdlog::info("[session] {}: ServerNCSCompleteCommission is refused ({}): {} (told once for each kind)", name(), kind, what);
}

void PlayerSession::on_complete_commission(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!quests_on_ || !qb) {
        refuse_claim("quests are off", "quests are off for this character");
        return;
    }
    if (!within_budget(destiny_claim_budget_, "ServerNCSCompleteCommission", now)) return;
    const std::optional<std::array<uint32_t, 4>> words = repl::parse_commission_request(rpc.call);
    if (!words) {
        refuse_claim("a call that does not read", "its parameters do not decode");
        return;
    }
    const quest::Guid128 guid{(*words)[0], (*words)[1], (*words)[2], (*words)[3]};
    const quest::QuestInstance* q = quest_log_.find_guid(guid);
    if (!q) {   // a guid the log does not hold: stale (the quest was claimed and left, or the character logged in again) or made up
        refuse_claim("no such instance", "no quest of the log has the guid " + guid.hex());
        return;
    }
    const quest::DestinyMilestoneRef* milestone = qb->destiny_milestone_child(q->record);
    const bool task = milestone == nullptr && qb->destiny_task_child(q->record) != nullptr;
    if (!milestone && !task) {   // a quest of any other kind, a commission of the boards and the three Destiny quests no track starts among them
        if (qb->commission_child(q->record)) {   // the twin of a commission: its hand-in pays its reward (quest/session_quest_pay.cpp)
            if (!quest::commission_held(*qb, *q)) {
                const bool active = q->status == quest::Status::Active;
                refuse_claim(active ? "commission not done yet" : "commission handed in already", "the commission's quest " + std::to_string(q->record) + (active ? " is not done" : " was handed in already"));
                return;
            }
            pay_claim(conn, now, q->record, ClaimKind::Commission);
            return;
        }
        refuse_claim("not a Destiny milestone or task", "quest " + std::to_string(q->record) + " is no milestone's or task's quest");
        return;
    }
    if (!world_->destiny_tracks()) {   // (a commission's hand-in needs no Destiny track: only a milestone's or a task's claim does)
        refuse_claim("the Destiny tracks are off", "the Destiny tracks are off in this world");
        return;
    }
    if (!quest::destiny_held(*qb, *q)) {
        const bool active = q->status == quest::Status::Active;
        refuse_claim(task ? (active ? "task not held yet" : "task claimed already") : (active ? "not held yet" : "claimed already"),
                     std::string("the ") + (task ? "task's" : "milestone's") + " quest " + std::to_string(q->record) + (active ? " is not done" : " is done"));
        return;
    }
    pay_claim(conn, now, q->record, task ? ClaimKind::Task : ClaimKind::Milestone);   // (the reward and the quest's completion are stored in one call: quest/session_quest_pay.cpp)
}

// ---- the tasks' Rewards box and Claim ------------------------------------------------------------------------------------------------------------------------

/// What resolving the rewards of several tasks shares: the stat run the tables' expressions run as and the reward book (the world's, else one made of the tasks' tables).
struct PlayerSession::TaskRewardRun {
    std::unique_ptr<stats::CharacterStats::Evaluation> run;
    std::optional<combat::RewardBook>                  local_book;
    const combat::RewardBook*                          book = nullptr;
    bool                                               tried = false, ok = false;
};

/// A task's reward as the claim pays it: the items the table rolls to (the loot, then the direct ones) and the Adventuring experience.
struct PlayerSession::TaskReward {
    std::vector<combat::RolledItem> items;
    int64_t                         xp = 0;
};

bool PlayerSession::resolve_task_reward(const content::QuestRow& def, TaskRewardRun& st, TaskReward& out) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (!qb || def.rewards.empty()) return false;
    if (!st.tried) {
        st.tried = true;
        st.book = world_->rewards();
        if (!st.book) {   // a world that made no book of its own (run with no combat, a test): one of the tables of every task
            std::vector<int64_t> roots;
            for (const quest::DestinyTaskRef& t : qb->destiny_tasks()) {
                if (const content::QuestRow* d = qb->quest(t.child)) roots.insert(roots.end(), d->rewards.begin(), d->rewards.end());
            }
            std::string why_not;
            if (auto made = world_->reward_book_of(roots, why_not)) {
                st.local_book.emplace(std::move(*made));
                st.book = &*st.local_book;
            } else if (quest_told_.insert("no task reward tables").second) {
                spdlog::info("[session] {}: the tasks' rewards are not shown: {} (told once)", name(), why_not);
            }
        }
        std::string err;
        st.run = st.book ? gather_run(err) : nullptr;
        if (st.book && !st.run && quest_told_.insert("no task stat run").second) spdlog::info("[session] {}: the tasks' rewards are not shown: no stat run for the expressions ({}) (told once)", name(), err);
        st.ok = st.book != nullptr && st.run != nullptr;
    }
    if (!st.ok || !st.book->table(def.rewards.front())) return false;
    // the same context the claim rolls in (deliver_quest_rewards), with no random number generator: the tables of the tasks give everything they hold (algorithm All, one container, constant
    // expressions), and a roll that needed a draw would give nothing here, so the box never shows what the claim would not pay
    combat::RollContext ctx;
    ctx.npc = st.run.get();
    ctx.player_level = progress_.level;
    ctx.loot_max_level = progress_.level;
    ctx.avg_luck = combat::luck_of(*st.run);
    ctx.narrative_level = def.level;
    ctx.rng = nullptr;
    if (const world::CityNodes* nodes = world_->city_nodes()) {
        const GoodPosition at = checker_.good();
        const world::NodeSite site = nodes->node_at(at.x, at.y);
        ctx.nodes = nodes;
        ctx.node = site.node_rank;
        ctx.biome = site.biome;
    }
    const combat::Rolled rolled = st.book->roll(def.rewards, ctx);
    out = TaskReward{};
    out.items = rolled.loot;
    out.items.insert(out.items.end(), rolled.direct.begin(), rolled.direct.end());
    for (const combat::RolledXp& x : rolled.xp) {
        if (x.type == "Adventuring") out.xp += x.amount;
    }
    return true;
}

quest::RewardPreview PlayerSession::task_reward_preview() {
    auto shared = std::make_shared<TaskRewardRun>();
    return [this, shared](const quest::QuestInstance& q) -> std::optional<repl::RewardInstance> {
        const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
        const content::QuestRow* def = qb ? qb->quest(q.record) : nullptr;
        if (def && qb->commission_child(q.record)) return commission_reward_box(*def, q.preview.zero() ? q.guid : q.preview);   // (a commission's box is the roll its hand-in pays)
        TaskReward reward;
        if (!def || !resolve_task_reward(*def, *shared, reward)) return std::nullopt;
        repl::RewardInstance box;
        const content::ContentDb* db = world_->content();
        const int64_t created_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        for (const combat::RolledItem& it : reward.items) {
            if (box.items.size() >= 64) break;
            box.items.push_back(reward_preview_item(it, db, created_ms));
        }
        if (reward.xp > 0) {   // the experience of the box: the Adventuring amount of the experience map (the client's reward summary reads that key)
            box.experience.push_back({static_cast<uint64_t>(content::kGuidAdventuring), static_cast<uint64_t>(content::kTypeLevelingTypeDef),
                                      static_cast<int32_t>(std::min<int64_t>(reward.xp, std::numeric_limits<int32_t>::max()))});
        }
        for (const int64_t t : def->rewards) box.source_reward_tables.emplace_back(static_cast<uint64_t>(t), repl::kRewardTableTypeId);
        return box;
    };
}

}}  // namespace aoc::worldd

namespace aoc::worldd::bootstrap {

namespace repl = ::aoc::protocol::repl;
namespace schema = ::aoc::protocol::schema;

std::optional<Send> PlayerBootstrap::destiny_client_data(std::span<const repl::DestinyTrackReply> tracks) {
    if (!ok_ || !second_state_added_) return std::nullopt;
    const schema::RpcSchema* rpc = pc_.obj.schema->rpc("ClientReceiveDestinyClientData");
    if (!rpc) return std::nullopt;
    const std::optional<repl::RpcParams> params = repl::destiny_client_data_params(*rpc, tracks);
    if (!params) return std::nullopt;
    repl::RpcRequest call;
    call.rpc = "ClientReceiveDestinyClientData";
    call.params = *params;
    return rpcs(Role::PlayerController, "ClientReceiveDestinyClientData", std::span<const repl::RpcRequest>(&call, 1));
}

std::optional<Send> PlayerBootstrap::destiny_milestone_rewards(int64_t track, std::span<const repl::DestinyMilestonePreview> previews) {
    if (!ok_ || !second_state_added_) return std::nullopt;
    const schema::RpcSchema* rpc = pc_.obj.schema->rpc("ClientReceiveDestinyTrackMilestoneRewards");
    if (!rpc) return std::nullopt;
    const std::optional<repl::RpcParams> params = repl::destiny_milestone_rewards_params(*rpc, track, previews);
    if (!params) return std::nullopt;
    repl::RpcRequest call;
    call.rpc = "ClientReceiveDestinyTrackMilestoneRewards";
    call.params = *params;
    return rpcs(Role::PlayerController, "ClientReceiveDestinyTrackMilestoneRewards", std::span<const repl::RpcRequest>(&call, 1));
}

}  // namespace aoc::worldd::bootstrap
