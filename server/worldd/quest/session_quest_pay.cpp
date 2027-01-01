// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/session_quest_pay.cpp  (the quests lane, milestone "commission boards": the hand-in and its pay)
//
//  PlayerSession's members for a quest that is paid when the player asks: the hand-in of a commission (the Complete button of its Rewards panel, the Journal's collect-all) and the Claim of a
//  Destiny milestone or task.  All three are ServerNCSCompleteCommission, and all three pay the same way:
//
//    1. the quest engine completes the quest on the character's log (its effects are held, the log is a copy away from being given back);
//    2. the reward tables the effects name are rolled with dice seeded from the quest (quest/commission_pay.h), so the preview a quest's item and a board's card show is the pay;
//    3. the items are put into the bags (all of them, or the claim is refused: nothing is paid) and the experience is worked out, on the session's own state;
//    4. ONE call of the character service writes the bags, the level and the experience and the quest log in one transaction (SaveInventoryAndQuests).  When it says no, every one of those
//       goes back as it was and the client was told nothing: the quest stays done and can be handed in again.  A crash or a relog cannot pay twice or lose the pay, because there is one write;
//    5. only then is the client told (the items, the experience, the quest's change) and the node experience given: that is a separate write, as every node's experience is.
//
//  The call blocks the session's thread for one database transaction (the same precedent as the node citizenship's), once for a click.
// ============================================================================

#include "session/player_session.h"

#include "bootstrap/character_setup.h"
#include "combat/rewards.h"
#include "content/content_db.h"
#include "items/acquired.h"
#include "items/reward_currency.h"
#include "quest/commission_boards.h"
#include "quest/commission_pay.h"
#include "quest/destiny.h"
#include "quest/engine.h"
#include "quest/quest_book.h"
#include "world/city_nodes.h"
#include "world/node_reputation.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <iterator>
#include <limits>
#include <map>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;

namespace {

/// The full-bag callout of a claim that cannot be paid: the one the harvests show when the bag has no room for what they gave.
constexpr const char* kPayNoRoomText = "Unable to loot, not enough inventory space.";
constexpr const char* kNotSavedText = "Your reward could not be saved, so nothing was paid. Try again in a moment.";

/// How long a claim waits for the quest worker's running save of the same character to end.
constexpr std::chrono::milliseconds kWorkerWait{3000};

/// The most items one preview lists.
constexpr size_t kMaxBoxItems = 64;

/// The tables a quest pays when it is done: its own and its objectives'.
std::vector<int64_t> pay_tables_of(const content::QuestRow& def) {
    std::vector<int64_t> tables = def.rewards;
    for (const content::QuestObjectiveRow& o : def.objectives) tables.insert(tables.end(), o.rewards.begin(), o.rewards.end());
    return tables;
}

/// The FItemInstance a reward box lists for a rolled item: its quantity (at least one), its quality (the item record's default when the roll gave none) and the durability of that quality.
repl::ItemInstance box_item(const combat::RolledItem& it, const content::ContentDb* db, int64_t created_ms) {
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

}  // namespace

/// What rolling reward tables needs: a book that holds them (the world's, else one made of these tables) and the stat run their formulas run as.
struct PlayerSession::PayRoll {
    std::optional<combat::RewardBook>                  local;
    const combat::RewardBook*                          book = nullptr;
    std::unique_ptr<stats::CharacterStats::Evaluation> run;
    std::string                                        why;   // why it could not be made
};

bool PlayerSession::open_pay_roll(PayRoll& r, const std::vector<int64_t>& tables) {
    r.book = world_ ? world_->rewards() : nullptr;
    const auto holds_all = [&](const combat::RewardBook* b) {
        return b != nullptr && std::all_of(tables.begin(), tables.end(), [&](int64_t t) { return b->table(t) != nullptr; });
    };
    if (!holds_all(r.book)) {
        r.book = nullptr;
        std::string why;
        if (world_) {
            if (auto made = world_->reward_book_of(tables, why)) {   // a world that made no book of its own (run with no combat, a test) rolls these tables from content.db
                r.local.emplace(std::move(*made));
                r.book = &*r.local;
            }
        }
        if (!holds_all(r.book)) {
            r.book = nullptr;
            r.why = why.empty() ? std::string("a reward table is not in the data") : why;
            return false;
        }
    }
    r.run = gather_run(r.why);
    return r.run != nullptr;
}

combat::Rolled PlayerSession::roll_pay(PayRoll& r, const std::vector<int64_t>& tables, int64_t quest_level, uint64_t seed, int64_t node_guid) {
    combat::RollContext ctx;
    ctx.npc = r.run.get();   // the formulas run as the character
    ctx.player_level = progress_.level;
    ctx.loot_max_level = progress_.level;
    ctx.avg_luck = combat::luck_of(*r.run);   // (a quest's or a commission's reward is for the one player: his Luck)
    ctx.narrative_level = static_cast<double>(quest_level);   // the experience and the Glint of a quest follow ITS level (GetNarrativeContentLevel), not the character's
    stats::SplitMix rng{seed};
    ctx.rng = &rng;
    int64_t ctx_node_guid = node_guid;
    if (const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr) {
        ctx.nodes = nodes;
        if (ctx_node_guid != 0) {
            if (const world::CityNodeInfo* info = nodes->by_guid(ctx_node_guid)) {
                ctx.node = info->rank;
                ctx.biome = node_biome(ctx_node_guid);
            }
        }
        if (ctx.node < 0) {
            const GoodPosition at = checker_.good();
            const world::NodeSite site = nodes->node_at(at.x, at.y);
            ctx.node = site.node_rank;
            ctx.biome = site.biome;
            if (ctx_node_guid == 0) {
                if (const world::CityNodeInfo* info = nodes->by_rank(site.node_rank)) ctx_node_guid = info->guid;
            }
        }
    }
    ctx.citizen_node = citizenship_.node_guid;
    ctx.target_node = ctx_node_guid;
    ctx.reputation_rank = reputation_rank_at(ctx_node_guid);
    return r.book->roll(tables, ctx);   // (no test knob applies: not the loot chance, not the rarity boost)
}

std::optional<double> PlayerSession::mayoral_currency_base(int64_t expr, int64_t quest_level) {
    PayRoll roll;
    if (!open_pay_roll(roll, {})) return std::nullopt;
    combat::RollContext ctx;
    ctx.npc = roll.run.get();   // the formula runs as the character
    ctx.player_level = progress_.level;
    ctx.loot_max_level = progress_.level;
    ctx.avg_luck = combat::luck_of(*roll.run);
    ctx.narrative_level = static_cast<double>(quest_level);   // (the quest's level, as every commission's formula reads)
    return roll.book->number(expr, ctx);
}

std::optional<repl::RewardInstance> PlayerSession::commission_reward_box(const content::QuestRow& def, const quest::Guid128& seed_source) {
    const std::vector<int64_t> tables = pay_tables_of(def);
    if (tables.empty() || !world_) return std::nullopt;
    PayRoll roll;
    if (!open_pay_roll(roll, tables)) {
        if (quest_told_.insert("commission box: " + roll.why).second) spdlog::info("[session] {}: the reward of the commission {} is not shown: {} (told once)", name(), def.name, roll.why);
        return std::nullopt;
    }
    const combat::Rolled rolled = roll_pay(roll, tables, def.level, quest::reward_seed(seed_source, def.guid));
    const quest::QuestPay pay = quest::make_pay(rolled, world_->currencies());
    if (pay_preview_ms_ == 0) pay_preview_ms_ = wall_ms();   // (one time for every item of a preview: a list that is rebuilt must come out equal)
    const content::ContentDb* db = world_->content();
    repl::RewardInstance box;
    for (const combat::RolledItem& it : pay.items) {
        if (box.items.size() >= kMaxBoxItems) break;
        box.items.push_back(box_item(it, db, pay_preview_ms_));
    }
    box.node_activity_experience = static_cast<int32_t>(std::min<int64_t>(pay.node_xp, std::numeric_limits<int32_t>::max()));
    if (pay.adventuring_xp > 0) {
        box.experience.push_back({static_cast<uint64_t>(content::kGuidAdventuring), static_cast<uint64_t>(content::kTypeLevelingTypeDef),
                                  static_cast<int32_t>(std::min<int64_t>(pay.adventuring_xp, std::numeric_limits<int32_t>::max()))});
    }
    for (const int64_t t : def.rewards) box.source_reward_tables.emplace_back(static_cast<uint64_t>(t), repl::kRewardTableTypeId);
    return box;
}

bool PlayerSession::coupled_save_blocked(std::string& why) {
    // a mail claim or a listing's save in flight writes these bags: a save made now would be a second writer of them (the claim's or the listing's answer would undo it)
    if (!mail_claim_in_flight_.empty() || market_pending() > 0) why = "the bags are being saved for a mail or the market";
    // a player trade commit or a ground crate drop or pickup writes these bags in a call of its own, from a worker's thread (the crate's undecided outcome and the commit a session that ended
    // left in the world count too): the hand-in is refused for now, nothing is paid, and the quest stays done to be handed in again
    else if (bags_commit_pending() || world_bags_saving()) {
        why = (trade_commit_pending() || (world_ && world_->trade_saving(character_id_))) ? "the bags are being saved for a player trade" : "the bags are being saved for a ground crate";
    }
    // a node action's call that holds the bags or the level and the experience is out
    else if (node_ticket_ != 0 && node_plan_ && (node_plan_->write_bags || node_plan_->writes_progress())) why = "a node action is being saved";
    else return false;
    return true;
}

void PlayerSession::pay_claim(Connection& conn, Clock::time_point now, int64_t record, ClaimKind kind) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const content::QuestRow* def = qb ? qb->quest(record) : nullptr;
    const bool milestone = kind == ClaimKind::Milestone, task = kind == ClaimKind::Task, commission = kind == ClaimKind::Commission;
    const char* const noun = commission ? "commission" : task ? "Destiny task" : "Destiny milestone";
    const std::string quest_text = def ? def->name : std::to_string(record);
    // the refusal tags are the ones the Destiny claim always had (a task's start with "task"); a commission's start with "commission"
    const auto tag = [&](const char* base) -> std::string {
        if (commission) return std::string("commission: ") + base;
        if (task) return std::string("task: ") + base;
        return base;
    };
    // a refusal pays nothing and changes nothing.  The client hides its button when it sends the claim: a quest's item is sent again (a milestone's window is answered again) and lights it
    const auto refuse = [&](const std::string& what, const std::string& why) {
        if (milestone) {
            const quest::DestinyMilestoneRef* m = qb ? qb->destiny_milestone_child(record) : nullptr;
            if (m) {
                const auto asked = destiny_milestones_told_.find(qb->destiny_tracks()[m->track].track_quest);
                if (asked != destiny_milestones_told_.end()) asked->second.clear();
            }
        } else if (quest::QuestInstance* held = quest_log_.find(record)) {
            quest_log_.touch(*held);
            quest_sync(conn, "a claim was refused");
        }
        refuse_claim(tag(what.c_str()).c_str(), why);
    };

    std::string blocked;
    if (!def || !quest_rewards_waiting_.empty() || !room_for(16 + world_->auto_grants().size() + 8) || coupled_save_blocked(blocked)) {
        refuse("cannot be paid now", std::string("the reward of the ") + noun + " " + quest_text + " cannot be given now (" + (blocked.empty() ? "no room in the reply queue, a reward waits, or the quest is not in the data" : blocked) + ")");
        return;
    }

    // ---- 1: the engine completes the quest on the log; the log as it was is kept to give back
    const quest::QuestLog log_before = quest_log_;
    bool done = false;
    std::vector<quest::Effect> effects;
    {
        const dialogue::Book* book = world_->dialogue();
        if (!quests_on_ || !book) {
            refuse("the engine refused", "quests are off for this character");
            return;
        }
        quest_last_now_ = now;
        const auto facts = dialogue_facts(nullptr);
        dialogue::Evaluator ev(*book, *facts, [this](const std::string& what) {
            if (dialogue_told_.insert(what).second) spdlog::info("[session] {}: a condition of a quest could not be answered and does not hold: {} (told once)", name(), what);
        });
        quest::Engine engine(quest_log_, *qb, ev, *facts, effects, quest_clock(now));
        engine.set_sub_quests(world_->destiny_tracks());
        done = commission ? engine.hand_in_commission(record) : engine.claim(record);
    }
    const auto give_back = [&] { quest_log_ = log_before; };
    if (!done) {
        give_back();
        refuse("the engine refused", std::string("the ") + noun + " of quest " + quest_text + " is not held in the character's own log");
        return;
    }

    // ---- 2: the tables the effects name, rolled with the quest's own dice
    std::vector<quest::Effect> others;   // what the engine asks that is no pay: the toasts, the quests it starts, the finished quest's count
    std::vector<std::pair<int64_t, std::vector<int64_t>>> pays;   // (the quest, the tables) of each GrantRewards and GrantTable effect, in order
    std::vector<int64_t> all_tables;
    for (quest::Effect& e : effects) {
        if (e.kind == quest::Effect::Kind::GrantRewards || e.kind == quest::Effect::Kind::GrantTable) {
            if (e.kind == quest::Effect::Kind::GrantTable && quest_grants_.size() < 64) quest_grants_.insert(quest_grants_.end(), e.tables.begin(), e.tables.end());
            pays.emplace_back(e.quest != 0 ? e.quest : record, e.tables);
            all_tables.insert(all_tables.end(), e.tables.begin(), e.tables.end());
        } else {
            others.push_back(std::move(e));
        }
    }
    combat::Rolled rolled;
    if (!all_tables.empty()) {
        PayRoll roll;
        if (!open_pay_roll(roll, all_tables)) {
            give_back();
            refuse("cannot be paid now", std::string("the reward of the ") + noun + " " + quest_text + " cannot be rolled: " + roll.why);
            return;
        }
        for (const auto& [quest_record, tables] : pays) {
            const content::QuestRow* quest_def = qb->quest(quest_record);
            const quest::QuestInstance* inst = quest_log_.find(quest_record);
            const uint64_t seed = inst ? quest::reward_seed(*inst) : quest::reward_seed(quest::Guid128{}, quest_record);
            quest::merge_roll(rolled, roll_pay(roll, tables, quest_def ? quest_def->level : 0, seed, inst ? inst->node : 0));
        }
    }
    quest::QuestPay pay = quest::make_pay(rolled, commission ? world_->currencies() : nullptr);
    const items::CurrencyPayout table_payout = items::classify_rolled_currencies(pay.currencies, world_->currencies());
    if (!table_payout.carried_items.empty()) {
        std::vector<combat::RolledItem> extra = commission ? quest::pay_in_kinds(world_->currencies(), table_payout.carried_items) : table_payout.carried_items;
        for (const combat::RolledItem& r : extra) {
            const auto same = std::find_if(pay.items.begin(), pay.items.end(), [&](const combat::RolledItem& x) { return x.item == r.item && x.variation == r.variation && x.quality == r.quality; });
            if (same != pay.items.end()) same->quantity += r.quantity;
            else pay.items.push_back(r);
        }
    }

    // ---- 3: the items go into the bags (all of them, or none), the experience is worked out; both on the session's own state, given back when the call does not go through
    const items::Inventory bags_before = inventory_;   // (a copy)
    const leveling::Progress progress_before = progress_;
    const content::ContentDb* db = world_->content();
    items::Outcome granted;
    granted.ok = true;
    std::map<int64_t, std::string> shown_name;   // each item's name for the pick-up popup
    std::map<int64_t, items::ItemRarityFacts> shown_rarity;
    if (!pay.items.empty()) {
        std::vector<svc::InventoryItem> fresh;   // the rolled items cut to the record's stack size, as every harvest makes them
        const int64_t created = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() * 1000;
        for (const combat::RolledItem& it : pay.items) {
            std::string err;
            const auto rec = db ? db->item(it.item, err) : std::nullopt;
            if (rec && !shown_name.count(it.item)) shown_name[it.item] = rec->display_name.empty() ? rec->name : rec->display_name;
            if (rec && !shown_rarity.count(it.item)) shown_rarity[it.item] = *rec;
            const int64_t max_stack = rec ? std::max(1, rec->max_stack_size) : 1;
            const int quality = it.quality > 0 ? it.quality : (rec ? std::max(1, rec->default_quality) : 1);
            for (int64_t left = it.quantity; left > 0;) {
                const int64_t take = std::min(left, max_stack);
                svc::InventoryItem item;
                item.container = svc::ItemContainer::Backpack;
                item.item_record_id = it.item;
                item.instance_guid = fresh_guid();
                for (const svc::InventoryItem& other : fresh) {
                    if (other.instance_guid == item.instance_guid) item.instance_guid = fresh_guid();   // (fresh_guid looks at the inventory only)
                }
                item.quantity = static_cast<int32_t>(std::min<int64_t>(take, 1 << 20));
                item.quality = quality;
                item.durability = rec ? rec->max_durability_at(item.quality) : 0.0f;
                item.created_at_ms = created;
                fresh.push_back(std::move(item));
                left -= take;
            }
        }
        items::GrantResult placed = inventory_.grant_what_fits(fresh, item_catalog(), /*harvest=*/true);
        const bool all_in = placed.outcome.ok && std::all_of(placed.rest.begin(), placed.rest.end(), [](const svc::InventoryItem& i) { return i.quantity <= 0; });
        if (!all_in) {
            inventory_ = bags_before;
            give_back();
            if (placed.outcome.ok) {
                quest_toast(conn, kPayNoRoomText, now);
                refuse("no room in the bags", std::string("the items of the ") + noun + " " + quest_text + " do not fit the bags: nothing is paid, the quest stays done");
            } else {
                refuse("cannot be paid now", std::string("the items of the ") + noun + " " + quest_text + " are not given (" + placed.outcome.refusal + ")");
            }
            return;
        }
        granted = std::move(placed.outcome);
    }
    const leveling::LevelCurve* curve = world_->level_curve();
    leveling::XpResult xp;
    xp.before = xp.after = progress_;
    int64_t earned_adventuring = 0;   // what the claim gives: the reward's XP times the XP buff (the reward box the client was shown names the reward's own number)
    if (curve && pay.adventuring_xp > 0) {
        const leveling::Xp gain = earned_xp(pay.adventuring_xp);
        earned_adventuring = gain.amount();
        xp = leveling::add_xp(*curve, world_->auto_grants(), progress_, gain);
    }

    // ---- 3b: combine reward-table currencies with any mayor's commission reward, pre-validate purse caps whole (zero lost currency), then credit wallet & reputation row
    const items::Wallet wallet_before = wallet_;
    MayoralPay mayoral;
    const quest::QuestInstance* held_before = log_before.find(record);   // (the quest as it was held: it names its card and its node)
    if (commission) {
        if (held_before && !mayoral_pay_prepare(*held_before, *def, mayoral)) {
            wallet_ = wallet_before;
            inventory_ = bags_before;
            give_back();
            refuse("cannot be paid now", std::string("the mayor's reward of the commission ") + quest_text + " cannot be given now (" + mayoral.why_not + ")");
            return;
        }
    }
    std::map<int64_t, items::WalletGrant> combined_wallet = table_payout.wallet;
    if (mayoral.applies && mayoral.currency_asked > 0) {
        items::merge_wallet_grant(combined_wallet, items::kNodeCurrency, items::kNodeCurrencyTier, mayoral.currency_asked);
    }
    int64_t overflow_currency = 0;
    if (!items::wallet_grants_fit(wallet_, combined_wallet, &overflow_currency)) {
        inventory_ = bags_before;
        give_back();
        quest_toast(conn, "Your purse is full.", now);
        refuse("purse is full", std::string("the currency of the ") + noun + " " + quest_text + " (" + std::to_string(overflow_currency) + ") would exceed the purse cap: nothing is paid, the quest stays done");
        return;
    }
    std::vector<std::pair<int64_t, items::WalletGrant>> wallet_grants;
    for (const auto& [base_def, grant] : combined_wallet) {
        if (grant.amount <= 0) continue;
        const int64_t added = wallet_.give_currency(base_def, grant.amount);
        if (added > 0) wallet_grants.emplace_back(base_def, items::WalletGrant{grant.tier_guid, added});
    }
    if (mayoral.applies && mayoral.currency_asked > 0) mayoral.currency = mayoral.currency_asked;

    int64_t table_rep_node = held_before ? held_before->node : 0;
    if (table_rep_node == 0 && table_payout.reputation > 0) {
        if (const world::CityNodes* nodes = world_->city_nodes()) {
            const GoodPosition at = checker_.good();
            if (const world::CityNodeInfo* info = nodes->by_rank(nodes->node_at(at.x, at.y).node_rank)) table_rep_node = info->guid;
        }
    }
    const int64_t table_rep = (table_payout.reputation > 0 && table_rep_node != 0) ? table_payout.reputation : 0;
    svc::QuestSaveExtra save_extra = mayoral.applies ? mayoral.extra : svc::QuestSaveExtra{};
    bool has_save_extra = mayoral.applies;
    if (table_rep > 0) {
        const int64_t now_ms = wall_ms();
        const world::ReputationRules& rules = reputation_rules_of();
        if (mayoral.applies && mayoral.node == table_rep_node) {
            world::NodeRep rep = node_rep_.count(mayoral.node) ? node_rep_.at(mayoral.node) : world::NodeRep{};
            rules.decay(rep, now_ms);
            rules.add(mayoral.node, rep, static_cast<double>(mayoral.reputation + table_rep), now_ms);
            save_extra.set_reputation = true;
            save_extra.reputation = svc::NodeReputation{mayoral.node, rep.reputation, rep.last_decay_ms};
        } else if (!save_extra.set_reputation) {
            world::NodeRep rep = node_rep_.count(table_rep_node) ? node_rep_.at(table_rep_node) : world::NodeRep{};
            rules.decay(rep, now_ms);
            rules.add(table_rep_node, rep, static_cast<double>(table_rep), now_ms);
            save_extra.set_reputation = true;
            save_extra.reputation = svc::NodeReputation{table_rep_node, rep.reputation, rep.last_decay_ms};
            has_save_extra = true;
        }
    }

    // ---- 4: ONE call writes the bags, the purse, the level and the experience and the quest log
    const bool pays_something = !granted.events.empty() || xp.changed() || !wallet_grants.empty() || table_rep > 0 || mayoral.applies;
    bool stored_log = false, stored_bags = false;
    if (sink_ && pays_something) {
        quest_log_.mark_changed();   // (the log is saved by the call, or by the worker if the sink keeps nothing: it is due either way until the call says it stored it)
        if (quest_worker_ && !quest_worker_->claim(character_id_, kWorkerWait)) {
            inventory_ = bags_before;
            wallet_ = wallet_before;
            give_back();
            quest_log_.mark_changed();
            refuse("cannot be paid now", "the quest service is still saving this character's log");
            return;
        }
        svc::QuestXp qx;
        const svc::QuestXp* qxp = nullptr;
        if (xp.changed()) {
            qx = svc::QuestXp{xp.after.level, content::kGuidAdventuring, xp.after.xp, xp.after.debt};
            qxp = &qx;
        }
        const svc::QuestSaveResult saved = sink_->save_inventory_and_quests_now(character_id_, inventory_.items(), wallet_.entries(), jobs_, taught_, wh_storage_.rows(), qxp, quest_log_.to_saved(),
                                                                                has_save_extra ? &save_extra : nullptr);
        if (saved.status != svc::CallStatus::Ok) {
            // nothing was stored: the bags, the progress and the log are as they were, and the client was told nothing.  What the call claimed from the saver (the queued older writes) is due again.
            inventory_ = bags_before;
            wallet_ = wallet_before;
            progress_ = progress_before;
            give_back();
            quest_log_.mark_changed();
            inventory_dirty_ = true;
            inventory_changed_ = true;
            progress_changed_ = true;
            quest_toast(conn, kNotSavedText, now);
            ++commission_saves_failed_;
            spdlog::warn("[session] {}: the {} of quest {} is not paid: the character service did not store the reward and the quest together ({}{}); the quest stays done", name(), noun, quest_text,
                         svc::call_status_name(saved.status), saved.reason.empty() ? "" : ": " + saved.reason);
            refuse("the save failed", std::string("the character service did not store the ") + noun + "'s reward with its quest");
            return;
        }
        stored_log = saved.log_stored;
        stored_bags = saved.log_stored;   // (a sink that keeps nothing keeps no bags either: they go the usual way)
        if (stored_log) quest_log_.clear_changed();
        if (stored_bags) {
            inventory_dirty_ = false;
            ++inventories_handed_over_;
        }
    }
    if (!stored_bags && (!granted.events.empty() || !wallet_grants.empty())) inventory_dirty_ = true;   // (a world with no character service, or a sink that keeps nothing: the bags go the usual way, below)

    // ---- 5: stored: the client is told, the node's experience is given
    if (!granted.events.empty()) {
        inventory_changed_ = true;
        ++items_applied_;
    }
    if (xp.changed()) {
        progress_ = xp.after;
        progress_changed_ = true;
    }
    const bool leveled = xp.leveled();
    if (leveled) levels_gained_ += static_cast<size_t>(xp.after.level - xp.before.level);
    bootstrap::AbilityChange rank_effects;
    std::vector<repl::SkillOnActionbar> skill_updates;
    if (leveled) finish_level_up(xp, false, now, rank_effects, skill_updates);
    if (!granted.events.empty()) {
        std::vector<bootstrap::ItemEvent> events = item_events_for(granted);
        // the pick-up popup: the Add of every item comes with the callout the harvests send (a stack that was topped up arrives as the Remove of the old stack and the Add of the new total)
        const int64_t made = items::ticks_of_ms(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        for (size_t i = 0; i < events.size(); ++i) {
            bootstrap::ItemEvent& ev = events[i];
            if (ev.type != repl::StorageEventType::Add || !ev.item.has_item) continue;
            repl::ItemInstance shown = ev.item;
            if (i > 0 && events[i - 1].type == repl::StorageEventType::Remove && events[i - 1].storage == ev.storage && events[i - 1].slot == ev.slot && events[i - 1].item.has_item &&
                events[i - 1].item.quantity < ev.item.quantity) {
                shown.quantity = ev.item.quantity - events[i - 1].item.quantity;
            }
            const auto item_name = shown_name.find(static_cast<int64_t>(shown.record_id));
            const auto facts = shown_rarity.find(static_cast<int64_t>(shown.record_id));
            ev.callout = items::acquired_callout(shown, item_name != shown_name.end() ? std::string_view(item_name->second) : std::string_view("Unknown item"),
                                                 facts != shown_rarity.end() ? facts->second : items::default_rarity_facts(), made);
        }
        for (size_t at = 0; at < events.size(); at += bootstrap::kMaxEventsPerChain) {
            const std::vector<bootstrap::ItemEvent> part(events.begin() + static_cast<std::ptrdiff_t>(at),
                                                         events.begin() + static_cast<std::ptrdiff_t>(std::min(events.size(), at + bootstrap::kMaxEventsPerChain)));
            queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, conn, /*must_build=*/true);
        }
    }
    if (xp.changed() || leveled) {
        const int64_t total = progress_.xp, debt = progress_.debt;
        queue("XPTracker", [total, debt](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
            if (!pb.set_progress(total, debt)) return std::nullopt;
            return pb.leveling_update();
        }, conn, /*must_build=*/true);
    }
    if (leveled) {
        const int level = progress_.level;
        queue("BroadcastPlayLevelUpEffects", [level](bootstrap::PlayerBootstrap& pb) { return pb.level_up_broadcast(content::kGuidAdventuring, level); }, conn);
        queue("pawn state", [](bootstrap::PlayerBootstrap& pb) { return pb.pawn_state_update("level and stats"); }, conn, /*must_build=*/true);
    }
    for (const repl::SkillOnActionbar& u : skill_updates) {
        queue("ClientUpdateSkillOnActionbar", [u](bootstrap::PlayerBootstrap& pb) { return pb.skill_on_actionbar(u); }, conn, /*must_build=*/true);
    }
    if (!wallet_grants.empty()) {
        inventory_changed_ = true;
        for (const auto& [base_def, grant] : wallet_grants) {
            pb_.set_currency(base_def, wallet_.balance(base_def));
            queue("ClientShowCurrencyCallout", [tier = grant.tier_guid, amount = grant.amount](bootstrap::PlayerBootstrap& pb) {
                return pb.currency_callout(tier, amount);
            }, conn, /*must_build=*/true);
        }
        queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, conn, /*must_build=*/true);
    }
    ++quest_rewards_given_;
    if (!stored_bags && inventory_dirty_) hand_over_inventory(commission ? "a commission was handed in" : "a claim was paid", /*periodic=*/false);
    mayoral_pay_apply(conn, mayoral, now, /*emit_currency=*/false);   // (the mayor's reward of a commission the node's mayor bought: the count and reputation; currency callout emitted above)
    if (table_rep > 0) give_node_reputation(conn, table_rep_node, static_cast<double>(table_rep), commission ? "a commission's reward" : "a claim's reward");

    // the node's experience: separate from the call, as every node's is (it is kept in the node service and flushed to it)
    std::string node_note;
    if (commission) {
        const int64_t node = [&]() -> int64_t { const quest::QuestInstance* q = quest_log_.find(record); return q ? q->node : 0; }();
        if (pay.node_xp > 0 && node != 0 && world_->add_node_experience(node, pay.node_xp, "a commission was handed in")) {
            node_note = "; node experience +" + std::to_string(pay.node_xp) + " (x" + std::to_string(world_->node_experience_rate()) + ") to node " + std::to_string(node);
        } else if (pay.node_xp > 0) {
            node_note = "; node experience +" + std::to_string(pay.node_xp) + " goes nowhere (" + (node == 0 ? "the commission was taken at no node" : "node " + std::to_string(node) + " is not a node that grows") + ")";
        } else {
            node_note = "; node experience +0";
        }
    } else {
        // a Destiny claim: the NodeActivity lines go to the node the character stands in, and the Adventuring and Profession experience earns that node its share, as it always did
        earn_node_experience(pay.adventuring_xp + pay.profession_xp, "a harvest");
        if (pay.node_xp > 0) {
            const world::CityNodes* nodes = world_->city_nodes();
            const GoodPosition at = checker_.good();
            const world::CityNodeInfo* town = nodes ? nodes->by_rank(nodes->node_at(at.x, at.y).node_rank) : nullptr;
            world::NodeControl* control = world_->node_control();
            if (town && town->levelable && control && world_->add_node_experience(town->guid, pay.node_xp, "a quest reward")) {
                node_note = "; " + std::to_string(pay.node_xp) + " node experience (x" + std::to_string(world_->node_experience_rate()) + ") to " + town->display_name;
            } else {
                node_note = "; " + std::to_string(pay.node_xp) + " node experience goes nowhere (" + (!control ? "no node service" : town ? town->display_name + " is not a town that grows" : "the character stands in no node") + ")";
            }
        }
    }
    for (const auto& [base_def, grant] : table_payout.wallet) {
        if (grant.amount <= 0) continue;
        node_note += std::string("; ") + (base_def == items::kNodeCurrency ? "node currency +" : base_def == items::kCopperCurrency ? "copper +" : "currency +") + std::to_string(grant.amount);
    }
    if (table_rep > 0) node_note += "; node reputation +" + std::to_string(table_rep);
    if (pay.profession_xp > 0) node_note += "; Profession +" + std::to_string(pay.profession_xp) + " XP not paid (a reward line names no profession)";

    // what the engine asked besides the pay (the finished quest's count, a toast, the quests it starts), then the quest's change and the Destiny window
    apply_quest_effects(conn, others, now);
    if (quest_log_.wire_pending()) quest_sync(conn, commission ? "a commission was handed in" : "a Destiny quest was claimed");
    push_destiny(conn);
    push_destiny_milestones(conn);
    if (progress_changed_ && (xp.changed() || leveled)) hand_over_progress(leveled ? "a level-up" : commission ? "a commission was handed in" : "a claim was paid");

    std::vector<std::string> got;
    for (const combat::RolledItem& it : pay.items) got.push_back((world_->item_name(it.item)) + " x" + std::to_string(it.quantity));
    std::string items_text;
    for (size_t i = 0; i < got.size(); ++i) items_text += (i ? ", " : "") + got[i];
    if (commission) {
        ++commission_hand_ins_;
        const quest::QuestInstance* q = quest_log_.find(record);
        spdlog::log(level_for(quests_logged_, 200), "[quests] {}: handed in the commission {} (instance {}, card {}): {} item stack(s) [{}], Adventuring +{} XP{}; {}", name(), quest_text,
                    q ? q->guid.hex() : std::string("gone"), q && !q->preview.zero() ? q->preview.hex() : std::string("none"), pay.items.size(), items_text, earned_adventuring, node_note,
                    stored_log ? "the bags, the experience and the quest log were stored in one call" : "stored the usual way (no call that keeps the log)");
    } else {
        if (milestone) ++destiny_claims_;
        else ++destiny_task_claims_;
        spdlog::log(level_for(quests_logged_, 200), "[session] {}: quest rewards (the {} {}): {} table(s) rolled, {} item stack(s), Adventuring +{} XP{}{}", name(), noun, quest_text, pay.tables,
                    pay.items.size(), earned_adventuring, node_note, pay.gated > 0 ? ", " + std::to_string(pay.gated) + " formula(s) did not run" : "");
        spdlog::log(level_for(destiny_logged_, 40), "[session] {}: the {} of quest {} was claimed", name(), noun, record);
    }
}

}}  // namespace aoc::worldd
