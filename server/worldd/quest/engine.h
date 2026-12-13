// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/engine.h  (quests milestone, slice 2, "do it and hand it in")
//
//  What happens to the quests in a character's log while the character plays: objectives wake up, become active, count, complete, and the quest completes when its objectives are done.
//  Pure logic over the log and the data: it changes the log and says, in a list of effects, what the world has to do (give items, take items, show a toast, give the rewards, take a
//  finished quest out of the log).  No network, no clock (the caller says what time it is).
//
//  How a quest runs (the game's own rules):
//    * An objective is Awake or not, Hidden or not, and Active or not.  An awake objective that is not active, not failed and not done becomes active as soon as its activation rule
//      holds; an action (ActivateObjective) activates one at once.  Only an active objective counts.
//    * Each kind has its own events (a conversation line, a kill, an interaction, a place, the items carried, a crate delivered); an event adds to the objective's count, which never
//      goes above the objective's CompletionCount.  An objective is done when its count has reached CompletionCount (a Custom objective: when its rule holds).
//    * A done objective runs its success actions.  The quest is done when every objective that is not optional is done, or when the objective that just finished completes the
//      quest by itself (bCompletesQuest).  A done quest runs its success actions and hands out the rewards of the quest and of every objective that was done.
//    * Actions (reveal, activate, succeed, fail, wake ...  an objective; set or raise a quest or player variable; give or take items; show a toast) run when an objective starts,
//      ticks, succeeds or fails, and when a quest starts, ticks, succeeds or fails.  An action may have a condition of its own.
//    * A SubQuest objective that is active starts the quest it names (AutoGrant: the world does, with a StartQuest effect) and is done when that quest is finished, or fails when it fails
//      (bWaitForCompletion); a quest that was finished before counts at once.  The Destiny tracks are made of these (quest/destiny.h).
//    * The quest a Destiny milestone starts is done by its own start actions, but it is not completed: the engine holds it (every objective done, the quest active) until claim() is called
//      for it, which completes it and pays its reward table; the milestone's objective in the track's own quest is done then.  A task of a Destiny track is held the same way: its
//      objective in the track's own quest (the one that starts it, and raises Destiny_Reward) is done when the task is claimed, not when its own objectives are.
//  The engine settles after every event: it goes on until nothing changes any more (the game does one step each tick; the result is the same).
// ============================================================================
#pragma once

#include "dialogue/requirement.h"
#include "items/rarity.h"
#include "quest/destiny.h"
#include "quest/quest_book.h"
#include "quest/quest_log.h"
#include "vendor/sell_rules.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd::quest {

/// What the world has to do because of what the engine did.
struct Effect {
    enum class Kind : uint8_t {
        GrantTable,     // give the reward table `tables[0]` (a GrantItem action, a GiveItems line)
        GrantRewards,   // `quest` is done: give these reward tables (`tables`)
        RemoveItems,    // take `items` (item record, quantity; 0: every one) out of the bags
        Toast,          // show `text`
        ObjectiveDone,  // an objective of `quest` was completed (`objective` is its record)
        QuestDone,      // `quest` is done: take it out of the log as finished
        QuestFailed,    // `quest` failed: take it out of the log
        StartQuest,     // start the quest `quest` (an ActivateQuest action, or `parent` != 0: the SubQuest objective of the quest `parent` that starts it)
        Told,           // `text`: something the data asked for that this milestone does not do (for the log, once)
    };
    Kind                                     kind = Kind::Told;
    int64_t                                  quest = 0, objective = 0;
    int64_t                                  parent = 0;     // StartQuest: the quest whose SubQuest objective starts `quest` (0: an action does)
    std::vector<int64_t>                     tables;
    std::vector<std::pair<int64_t, int64_t>> items;
    std::string                              text;
};

/// The node a conversation with the NPC `npc` (its population instance) starts at because of an active Dialogue objective that names it and a node, or an active TurnIn objective of items
/// (quests part 3, slice 2: its DialogueSources name the node the talk starts at; the hand-in node sits at the end of that talk) (0: no such objective).  The first one in the log's order wins.
inline int64_t dialogue_entry(const QuestLog& log, const QuestBook& book, int64_t npc) {
    if (npc == 0) return 0;
    for (const QuestInstance& q : log.instances()) {
        if (q.status != Status::Active) continue;
        const content::QuestRow* d = book.quest(q.record);
        if (!d) continue;
        for (size_t i = 0; i < q.objectives.size() && i < d->objectives.size(); ++i) {
            const ObjectiveState& o = q.objectives[i];
            const content::QuestObjectiveRow& r = d->objectives[i];
            if (!o.active || o.completed || o.failed || (r.type != "Dialogue" && !(r.type == "TurnIn" && !r.crate))) continue;
            for (const content::QuestSource& s : r.sources) {
                if ((s.kind.empty() || s.kind == "NPC") && s.instance == npc && s.node != 0) return s.node;
            }
        }
    }
    return 0;
}

/// Whether any quest of the log has an active, unfinished objective of kind `type` that `pred` accepts: the cheap look the session takes before it builds an engine for an event (an
/// ability used, an item worn or sold), so that an event nobody listens for costs nothing.
template <typename Pred>
inline bool listens(const QuestLog& log, const QuestBook& book, const char* type, Pred&& pred) {
    for (const QuestInstance& q : log.instances()) {
        if (q.status != Status::Active) continue;
        const content::QuestRow* d = book.quest(q.record);
        if (!d) continue;
        for (size_t i = 0; i < q.objectives.size() && i < d->objectives.size(); ++i) {
            const ObjectiveState& o = q.objectives[i];
            if (!o.active || o.completed || o.failed || d->objectives[i].type != type) continue;
            if (pred(d->objectives[i])) return true;
        }
    }
    return false;
}

class Engine {
public:
    /// `ev` answers the rules (its Facts should be `facts`: the objective counts of the items carried come from them); `effects` collects what the world has to do.
    Engine(QuestLog& log, const QuestBook& book, dialogue::Evaluator& ev, const dialogue::Facts& facts, std::vector<Effect>& effects, double now)
        : log_(log), book_(book), ev_(ev), facts_(facts), fx_(effects), now_(now) {}

    // ---- starting -------------------------------------------------------------------------------------------------------------------------------------------------

    /// Whether the SubQuest objectives start their quests, wait for them and are linked to them (default: yes).  A world that does not give the Destiny tracks turns it off, and every
    /// SubQuest objective stays as it was before this part: an objective nothing ever counts.
    void set_sub_quests(bool on) { sub_quests_ = on; }

    /// Quests to skip inside `settle()`: direct events still run on them, while unrelated starts or actions are not blocked by a background quest held at the purse cap.
    void set_skip_settle(std::set<int64_t> skip) { skip_settle_ = std::move(skip); }

    /// Quests directly targeted or modified by an event call (never populated by background `settle()` / `tick_quest()`).
    const std::set<int64_t>& direct_quests() const { return direct_quests_; }

    /// Takes the quest (the caller has asked QuestLog::can_start): the instance joins the log, its start actions run and everything settles.  The instance, or null when the log has none.
    /// An objective that starts awake starts active (QuestLog::start_instance) and nothing activates it, so what it does when it starts (its start actions: the item a hand-in objective asks
    /// for, a variable raised ...) is done here, after the quest's own start actions; an objective one of those actions activates ran its start actions then and is not run twice.
    QuestInstance* start(const content::QuestRow& def, int64_t source) {
        Started s = log_.start(def, now_, source, /*run_actions=*/false);
        QuestInstance* q = s.instance;
        if (!q) return nullptr;
        const int64_t record = q->record;
        direct_quests_.insert(record);
        std::vector<size_t> starting;   // the objectives that start active
        for (size_t i = 0; i < q->objectives.size() && i < def.objectives.size(); ++i) {
            if (!q->objectives[i].active) continue;
            const content::QuestObjectiveRow& r = def.objectives[i];
            if (sub_quests_ && r.type == "SubQuest" && r.sub_quest != 0 && !r.activation.empty()) {
                // a SubQuest objective starts a quest, so it waits for its rule (the Destiny quests' milestones are awake from the start and open at a count of finished tasks)
                ev_.scope(record);
                const bool ok = ev_.holds(r.activation);
                ev_.scope(0);
                if (!ok) {
                    q->objectives[i].active = false;
                    q->objectives[i].start_time = 0;
                    continue;
                }
            }
            starting.push_back(i);
        }
        run_actions(def.start_actions, *q, -1);
        for (const size_t i : starting) {
            QuestInstance* cur = log_.find(record);
            if (!cur || cur->status != Status::Active || i >= cur->objectives.size()) break;
            ObjectiveState& o = cur->objectives[i];
            if (!o.active || o.completed || o.failed) continue;   // an action ended it already
            if (!started_.insert({record, o.record}).second) continue;   // a start action activated it: its start actions ran
            run_actions(def.objectives[i].on_start, *cur, static_cast<int>(i));
        }
        settle();
        return log_.find(record);
    }

    /// Goes through every quest until nothing changes any more.  True when anything did.
    bool settle() {
        bool any = false;
        for (int pass = 0; pass < kMaxPasses; ++pass) {
            bool changed = false;
            for (QuestInstance& q : log_.instances_for_wire()) {
                if (q.status != Status::Active || skip_settle_.count(q.record) != 0) continue;
                const content::QuestRow* d = book_.quest(q.record);
                if (d) changed = tick_quest(q, *d) || changed;
            }
            any = any || changed;
            if (!changed) break;
        }
        if (sub_quests_) log_.link_parents(book_.data());   // (the quests a SubQuest objective started carry their parent's guid to the client)
        return any;
    }

    // ---- events ---------------------------------------------------------------------------------------------------------------------------------------------------

    /// A dialogue action CompleteDialogueObjective (`complete`) or IncrementDialogueObjective ran in a conversation with the NPC `npc` (its population instance) that has visited the
    /// nodes `visited`: when `objective` is non-zero and matches an active Dialogue objective (of `quest`, when non-zero), that objective counts directly (even when its `sources` list is
    /// empty); otherwise every active Dialogue objective whose `sources` name this NPC and one of `visited` counts.
    bool dialogue(int64_t npc, const std::set<int64_t>& visited, bool complete, int64_t quest = 0, int64_t objective = 0) {
        bool any = false;
        if (objective != 0) {
            each_active("Dialogue", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
                if (r.guid != objective) return;
                if (quest != 0 && q.record != quest) return;
                direct_quests_.insert(q.record);
                update_objective(q, i, r, complete ? r.count - q.objectives[i].count : 1);
                any = true;
            });
            if (any) return finish_event(true);
        }
        each_active("Dialogue", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            bool match = false;
            for (const content::QuestSource& s : r.sources) {
                if ((!s.kind.empty() && s.kind != "NPC") || s.instance == 0 || s.instance != npc) continue;
                if (s.node == 0 || visited.count(s.node)) match = true;
            }
            if (!match) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, complete ? r.count - q.objectives[i].count : 1);
            any = true;
        });
        return finish_event(any);
    }

    /// Quests part 3, slice 2: the character handed `count` items in for the TurnIn objective `objective` of `quest` (the hand-in panel's delivery; the caller has checked the items): the
    /// objective counts them, never above its CompletionCount, and a quest variable it raises is raised by what it took.  Returns how many it took (0: it is no active hand-in
    /// objective of an active quest, or it needs no more); the caller takes that many items, no more.
    int64_t turn_in(int64_t quest, int64_t objective, int64_t count) {
        if (count <= 0) return 0;
        QuestInstance* q = log_.find(quest);
        if (!q || q->status != Status::Active) return 0;
        const content::QuestRow* d = book_.quest(q->record);
        const int i = index_of(*q, objective);
        if (!d || i < 0 || static_cast<size_t>(i) >= d->objectives.size()) return 0;
        const size_t at = static_cast<size_t>(i);
        const content::QuestObjectiveRow& r = d->objectives[at];
        const ObjectiveState& o = q->objectives[at];
        if (r.type != "TurnIn" || r.crate || !o.active || o.completed || o.failed) return 0;
        const int64_t before = o.count;
        update_objective(*q, at, r, count);
        const int64_t taken = q->objectives[at].count - before;
        if (taken > 0) direct_quests_.insert(q->record);
        if (taken > 0 && r.inc_variable && !r.quest_variable.empty()) log_.set_quest_variable(q->record, r.quest_variable, log_.quest_variable(q->record, r.quest_variable) + taken);
        finish_event(taken > 0);
        return taken;
    }

    /// Quests part 3, slice 2: a conversation action CompleteDialogueObjective (`complete`) or IncrementDialogueObjective names a TurnIn objective of one of the character's quests.  The data
    /// completes some hand-in objectives by the talk alone (the optional crest of The Root of the Problem is done at the last node of Eudoxia's talk), so the named objective counts.
    bool dialogue_turn_in(const content::DialogueActionRow& a, bool complete) {
        if (a.quest == 0 || a.objective == 0) return false;
        QuestInstance* q = log_.find(a.quest);
        if (!q || q->status != Status::Active) return false;
        const content::QuestRow* d = book_.quest(q->record);
        const int i = index_of(*q, a.objective);
        if (!d || i < 0 || static_cast<size_t>(i) >= d->objectives.size()) return false;
        const size_t at = static_cast<size_t>(i);
        const content::QuestObjectiveRow& r = d->objectives[at];
        const ObjectiveState& o = q->objectives[at];
        if (r.type != "TurnIn" || r.crate || !o.active || o.completed || o.failed) return false;
        direct_quests_.insert(q->record);
        update_objective(*q, at, r, complete ? r.count - o.count : 1);
        return finish_event(true);
    }

    /// The GM console's complete-objective: the objective `objective` of the character's active quest `quest` is done now, with its success actions and rewards (and the quest's, when
    /// every required objective is done or this one completes the quest).  False when the log has no such active, unfinished objective.
    bool succeed(int64_t quest, int64_t objective) {
        QuestInstance* q = log_.find(quest);
        if (!q || q->status != Status::Active) return false;
        const int i = index_of(*q, objective);
        if (i < 0) return false;
        const content::QuestRow* d = book_.quest(q->record);
        if (!d || static_cast<size_t>(i) >= d->objectives.size()) return false;
        direct_quests_.insert(q->record);
        return finish_event(complete_objective(*q, static_cast<size_t>(i)));
    }

    /// The character killed the creature `instance` (a population instance) of elite rank `elite`.  `tags` are the creature's gameplay tags in lower case, each with its parents (a Kill
    /// objective by tag query counts the kills whose tags the query accepts).
    bool kill(int64_t instance, int elite, const std::set<std::string>& tags = {}) {
        bool any = false;
        const std::vector<int64_t>& sets = book_.kill_sets(instance);
        // the quest items the creature drops for an active objective of the character's quests (before the kill counts: the kill may finish the objective)
        for (QuestInstance& q : log_.instances_for_wire()) {
            if (q.status != Status::Active) continue;
            const content::QuestRow* d = book_.quest(q.record);
            if (!d) continue;
            for (size_t i = 0; i < q.objectives.size() && i < d->objectives.size(); ++i) {
                const ObjectiveState& o = q.objectives[i];
                if (!o.active || o.completed || o.failed) continue;
                for (const content::QuestObjectiveRow::ItemReward& ir : d->objectives[i].item_rewards) {
                    bool match = std::find(ir.instances.begin(), ir.instances.end(), instance) != ir.instances.end();
                    for (size_t k = 0; k < sets.size() && !match; ++k) match = std::find(ir.sets.begin(), ir.sets.end(), sets[k]) != ir.sets.end();
                    if (!match || ir.table == 0) continue;
                    Effect e;
                    e.kind = Effect::Kind::GrantTable;
                    e.quest = q.record;
                    e.tables.push_back(ir.table);
                    fx_.push_back(std::move(e));
                    direct_quests_.insert(q.record);
                    any = true;
                }
            }
        }
        each_active("Kill", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (r.kill_owner || r.use_context) return;   // quest-owner kills and quest-spawned creatures are not modelled
            if (r.advanced && elite < r.elite) return;
            bool match = std::find(r.kill_instances.begin(), r.kill_instances.end(), instance) != r.kill_instances.end();
            for (size_t k = 0; k < sets.size() && !match; ++k) match = std::find(r.kill_sets.begin(), r.kill_sets.end(), sets[k]) != r.kill_sets.end();
            if (!match && r.kill_query) match = vendor::tag_query_matches(*r.kill_query, tags);
            if (!match) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, 1);
            any = true;
        });
        return finish_event(any);
    }

    /// The character used an interactable made from the component definition `component` (and the actor definition `actor`; 0: none).
    bool interact(int64_t component, int64_t actor) {
        bool any = false;
        each_active("Interact", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            const bool match = (component != 0 && std::find(r.components.begin(), r.components.end(), component) != r.components.end()) ||
                               (actor != 0 && std::find(r.actors.begin(), r.actors.end(), actor) != r.actors.end());
            if (!match) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, 1);
            any = true;
        });
        return finish_event(any);
    }

    /// The character stands at (`x`, `y`, `z`) cm: an active GoTo objective with a place that completes it, and the character inside it, is done.
    bool position(double x, double y, double z) {
        bool any = false;
        each_active("GoTo", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            for (const content::QuestLocation& l : r.locations) {
                if (!l.completes) continue;
                const double dx = x - l.x, dy = y - l.y, dz = z - l.z;
                if (std::sqrt(dx * dx + dy * dy) > l.radius || std::fabs(dz) > std::max(l.radius, 2000.0)) continue;
                direct_quests_.insert(q.record);
                update_objective(q, i, r, r.count - q.objectives[i].count);
                any = true;
                break;
            }
        });
        return finish_event(any);
    }

    /// Whether any active objective is a GoTo one (so that the caller asks for the position only when it matters).
    bool wants_position() {
        bool any = false;
        each_active("GoTo", [&](QuestInstance&, size_t, const content::QuestObjectiveRow&) { any = true; });
        return any;
    }

    /// `count` crates were put into a construction project: `item` is the crate item, `crate_type` its crate type (0: unknown).  Every active TurnIn objective that takes crates of that
    /// type (or that item) counts them.  Returns how many crates the quests took (0: none counts).
    int64_t deposit(int64_t item, int64_t crate_type, int64_t count) {
        if (count <= 0) return 0;
        int64_t taken = 0;
        each_active("TurnIn", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (!r.crate) return;
            const bool match = (crate_type != 0 && std::find(r.crate_types.begin(), r.crate_types.end(), crate_type) != r.crate_types.end()) ||
                               (item != 0 && std::find(r.crate_items.begin(), r.crate_items.end(), item) != r.crate_items.end());
            if (!match) return;
            const int64_t before = q.objectives[i].count;
            update_objective(q, i, r, count);
            if (q.objectives[i].count > before) direct_quests_.insert(q.record);
            taken = std::max(taken, q.objectives[i].count - before);
            if (r.inc_variable && !r.quest_variable.empty()) log_.set_quest_variable(q.record, r.quest_variable, log_.quest_variable(q.record, r.quest_variable) + count);
        });
        finish_event(taken > 0);
        return taken;
    }

    /// A player event of the game's notification kinds happened (an EventNotification objective names the kind and, for a crafting event, the recipe): ConstructionCrateEquipped,
    /// ContributedToServiceBuildingConstruction, OpenedCrafting ...  `recipe` 0: none.
    bool notified(const std::string& type, int64_t recipe) {
        bool any = false;
        each_active("EventNotification", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (r.notify != type) return;
            if (r.recipe != 0 && r.recipe != recipe) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, 1);
            any = true;
        });
        return finish_event(any);
    }

    /// The character collected `count` of the item `item` in the way `how` (Purchase, Sell, Craft, Process, Equip): every active Collect objective of that kind that names the item counts.
    /// `rarity` is the rarity the items have (Common 0 ... Artifact 6; -1: not asked, which keeps the objective's rarities out of it): an objective that lists rarities counts the items of those only.
    bool collected(const std::string& how, int64_t item, int64_t count, int rarity = -1) {
        bool any = false;
        each_active("Collect", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (r.collect_type != how || std::find(r.items.begin(), r.items.end(), item) == r.items.end() || !rarity_counts(r, rarity)) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, count);
            any = true;
        });
        return finish_event(any);
    }

    /// The character harvested `count` of the item `item` (a rarity `rarity`: Common 0 ... Artifact 6) working the profession `profession` (a node, a tree or plant, a fishing spot, a hunted corpse): every
    /// active Gather objective that names the profession (none named: any), the item (no filter: any) and the rarity (none named: any) counts them.
    bool gathered(int64_t profession, int64_t item, int64_t count, int rarity) {
        bool any = false;
        each_active("Gather", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (!r.gather_professions.empty() && std::find(r.gather_professions.begin(), r.gather_professions.end(), profession) == r.gather_professions.end()) return;
            if ((!r.items.empty() || !r.tags.empty()) && std::find(r.items.begin(), r.items.end(), item) == r.items.end()) return;   // (tags and no item: a query nothing satisfies)
            if (!rarity_counts(r, rarity)) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, count);
            any = true;
        });
        return finish_event(any);
    }

    /// The character bought `count` ranks of a skill tree whose leveling type is `leveling_type` (a refund and the ranks a level gives by itself are no purchase): every active SkillTreeChange
    /// objective that names the type (none named: any) counts them.
    bool skill_ranks_bought(int64_t leveling_type, int64_t count) {
        bool any = false;
        each_active("SkillTreeChange", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (!r.leveling_types.empty() && std::find(r.leveling_types.begin(), r.leveling_types.end(), leveling_type) == r.leveling_types.end()) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, count);
            any = true;
        });
        return finish_event(any);
    }

    /// The server started the ability `ability_id` for the character (`in_combat`: in a fight): every active UseAbility objective that lists it counts one use, those that count only
    /// in a fight too when the character is in one.
    bool ability(int64_t ability_id, bool in_combat = true) {
        bool any = false;
        each_active("UseAbility", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (std::find(r.abilities.begin(), r.abilities.end(), ability_id) == r.abilities.end()) return;
            if (r.in_combat && !in_combat) return;
            direct_quests_.insert(q.record);
            update_objective(q, i, r, 1);
            any = true;
        });
        return finish_event(any);
    }

    /// The Destiny window's Claim button: the quest `quest` of a milestone, held since the milestone opened, is completed now: its reward table is paid (a GrantRewards effect), the milestone's
    /// objective in the track's own quest is done, and the track's own quest is done when that was its last objective.  False (nothing changes, nothing is paid) when `quest` is no milestone's
    /// quest, is not held (not started, or not done yet), was claimed before, or its milestone is not open in the character's own quest of the track.
    /// The quest of a task of a track, held since its objectives were done, is completed the same way: its table is paid, and the objective of the track's own quest that started it is done
    /// (it raises Destiny_Reward by one and opens the milestones that wait for that count).  A task that was re-opened (destiny_reopen_tasks) has that objective done already, so completing
    /// it counts nothing again: the settling skips an objective that is done.  A task needs no open objective in the parent (the track may be finished), and it is claimed once: it leaves the log.
    bool claim(int64_t quest) {
        QuestInstance* q = log_.find(quest);
        const DestinyMilestoneRef* m = book_.destiny_milestone_child(quest);
        const DestinyTaskRef* t = m ? nullptr : book_.destiny_task_child(quest);
        if (!sub_quests_ || !q || (!m && !t) || !destiny_held(book_, *q)) return false;
        if (m) {
            if (log_.completions(quest) > 0) return false;
            const QuestInstance* parent = log_.find(m->parent);
            if (!parent || parent->status != Status::Active) return false;
            const int i = index_of(*parent, m->objective);
            if (i < 0 || !parent->objectives[static_cast<size_t>(i)].active) return false;
        }
        direct_quests_.insert(q->record);
        complete_quest(*q, /*claimed=*/true);
        return finish_event(true);
    }

    /// The hand-in of a commission (the Complete button of its Rewards panel, the Journal's collect-all): the twin quest of a commission that waits in the log, done (commission_held), is
    /// completed now: its reward tables are paid (a GrantRewards effect), it is counted as finished (a QuestDone effect, and the Destiny task that asks for finished quests), and it leaves the
    /// log a moment later like any finished quest.  False (nothing changes, nothing is paid) when `quest` is no commission's quest, is not in the log, is not done yet, or was handed in already.
    bool hand_in_commission(int64_t quest) {
        QuestInstance* q = log_.find(quest);
        if (!q || !commission_held(book_, *q)) return false;
        direct_quests_.insert(q->record);
        complete_quest(*q, /*claimed=*/true);
        return finish_event(true);
    }

    // ---- actions of a dialogue (the game runs them as the quest's own) -------------------------------------------------------------------------------------------------

    /// One action of a conversation line or node: ActivateObjective, RevealObjective or FailObjective on the quest and objective it names, GiveItems (reward tables).  Anything else is not the
    /// engine's.  True when something changed.
    bool dialogue_action(const content::DialogueActionRow& a) {
        if (a.action == "GiveItems") {
            for (const int64_t table : a.rewards) {
                Effect e;
                e.kind = Effect::Kind::GrantTable;
                e.tables.push_back(table);
                fx_.push_back(std::move(e));
            }
            return !a.rewards.empty();
        }
        if (a.action != "ActivateObjective" && a.action != "RevealObjective" && a.action != "FailObjective") return false;
        if (a.quest == 0 || a.objective == 0) return false;
        QuestInstance* q = log_.find(a.quest);
        if (!q || q->status != Status::Active) return false;
        content::QuestAction act;
        act.action = a.action;
        act.quest = a.quest;
        act.objective = a.objective;
        const bool changed = apply(act, *q, -1);
        if (changed) direct_quests_.insert(q->record);
        settle();
        return changed;
    }

private:
    static constexpr int kMaxPasses = 12;

    QuestLog&                 log_;
    const QuestBook&          book_;
    dialogue::Evaluator&      ev_;
    const dialogue::Facts&    facts_;
    std::vector<Effect>&      fx_;
    double                    now_;
    bool                      sub_quests_ = true;
    std::set<int64_t>         skip_settle_;
    std::set<int64_t>         direct_quests_;
    std::set<std::string>     told_;
    std::set<std::pair<int64_t, int64_t>> started_;   // (quest, objective) whose start actions have run in this engine's start of a quest
    std::set<std::pair<int64_t, int64_t>> granted_;   // (quest, objective) of the SubQuest objectives whose quest this engine has asked the world to start

    bool finish_event(bool any) {
        if (any) settle();
        return any;
    }

    /// Calls `fn(quest, index, record)` for every active, unfinished objective of the given kind in every active quest.  (`fn` may change the log's values, never the vector's size.)
    template <typename Fn>
    void each_active(const char* type, Fn&& fn) {
        for (QuestInstance& q : log_.instances_for_wire()) {
            if (q.status != Status::Active) continue;
            const content::QuestRow* d = book_.quest(q.record);
            if (!d) continue;
            for (size_t i = 0; i < q.objectives.size() && i < d->objectives.size(); ++i) {
                const ObjectiveState& o = q.objectives[i];
                if (!o.active || o.completed || o.failed) continue;
                if (d->objectives[i].type != type) continue;
                fn(q, i, d->objectives[i]);
            }
        }
    }

    void told(const std::string& what) {
        if (!told_.insert(what).second) return;
        Effect e;
        e.kind = Effect::Kind::Told;
        e.text = what;
        fx_.push_back(std::move(e));
    }

    /// Whether an item of rarity `rarity` is one the objective counts: it lists no rarity, or the rarity is not asked (-1), or the objective lists it.
    static bool rarity_counts(const content::QuestObjectiveRow& r, int rarity) {
        if (r.rarities.empty() || rarity < 0) return true;
        for (const std::string& name : r.rarities) {
            if (items::rarity_named(name) == rarity) return true;
        }
        return false;
    }

    /// Whether the quest `q` was started (through its parents' SubQuest objectives) by the quest `record`.
    bool descends_from(const QuestInstance& q, int64_t record) const {
        const QuestInstance* at = &q;
        for (int depth = 0; depth < 16 && at && !at->parent.zero(); ++depth) {
            at = log_.find_guid(at->parent);
            if (at && at->record == record) return true;
        }
        return false;
    }

    /// Whether a CompleteQuest objective of the quest `q` counts the quest `done` (of flavor `flavor`): the flavor is one it lists, and `done` is neither `q` nor a quest that started it.
    bool counts_quest(const QuestInstance& q, const content::QuestObjectiveRow& r, const QuestInstance& done, const std::string& flavor) const {
        if (std::find(r.quest_flavors.begin(), r.quest_flavors.end(), flavor) == r.quest_flavors.end()) return false;
        return done.record != q.record && !descends_from(q, done.record);
    }

    /// How many quests a retroactive CompleteQuest objective of the quest `q` finds finished: those the log records as finished (a record, how often) and those that are done and still in the log, of
    /// the flavors it lists, except `q` itself and the quests that started it.
    int64_t finished_quests(const QuestInstance& q, const content::QuestObjectiveRow& r) const {
        int64_t n = 0;
        for (const auto& [record, times] : log_.completed()) {
            const content::QuestRow* d = book_.quest(record);
            if (d && record != q.record && std::find(r.quest_flavors.begin(), r.quest_flavors.end(), d->flavor) != r.quest_flavors.end()) n += times;
        }
        for (const QuestInstance& done : log_.instances()) {
            if (done.status != Status::Completed) continue;
            const content::QuestRow* d = book_.quest(done.record);
            if (d && counts_quest(q, r, done, d->flavor)) ++n;
        }
        return n;
    }

    /// The quest `done` was completed: every active CompleteQuest objective that counts it counts one more (a retroactive one reads the log instead: tick_quest).
    void count_completed_quest(const QuestInstance& done, const content::QuestRow& d) {
        each_active("CompleteQuest", [&](QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
            if (r.retroactive || !counts_quest(q, r, done, d.flavor)) return;
            update_objective(q, i, r, 1);
        });
    }

    static int index_of(const QuestInstance& q, int64_t objective) {
        for (size_t i = 0; i < q.objectives.size(); ++i) {
            if (q.objectives[i].record == objective) return static_cast<int>(i);
        }
        return -1;
    }

    /// Adds `delta` to an objective's count; the count never goes above the objective's CompletionCount.
    void update_objective(QuestInstance& q, size_t i, const content::QuestObjectiveRow& r, int64_t delta) {
        ObjectiveState& o = q.objectives[i];
        const int64_t top = std::max<int64_t>(r.count, 0);
        const int64_t next = std::min<int64_t>(std::max<int64_t>(o.count + delta, 0), top);
        if (next == o.count) return;
        o.count = static_cast<int32_t>(next);
        log_.touch(q);
    }

    // ---- the objectives -------------------------------------------------------------------------------------------------------------------------------------------

    void activate(QuestInstance& q, size_t i) {
        ObjectiveState& o = q.objectives[i];
        o.active = true;
        o.awake = true;   // (as the first slice modelled it: an objective an action activates is awake, as the quest's own first one is)
        o.succeeded = o.completed = o.failed = false;
        o.start_time = now_;
        log_.touch(q);
        started_.insert({q.record, o.record});
        const content::QuestRow* d = book_.quest(q.record);
        if (d && i < d->objectives.size()) run_actions(d->objectives[i].on_start, q, static_cast<int>(i));
    }

    bool all_required_done(const QuestInstance& q, const content::QuestRow& d) const {
        for (size_t i = 0; i < q.objectives.size(); ++i) {
            const bool optional = i < d.objectives.size() && d.objectives[i].optional;
            if (!optional && !q.objectives[i].completed) return false;
        }
        return true;
    }

    /// Completes an active objective (the game's CompleteObjective); the quest is done when every required objective is, or this one completes the quest.
    bool complete_objective(QuestInstance& q, size_t i) {
        ObjectiveState& o = q.objectives[i];
        if (o.completed || o.failed || !o.active) return false;
        o.active = false;
        o.succeeded = true;
        o.completed = true;
        const content::QuestRow* d = book_.quest(q.record);
        if (d && i < d->objectives.size()) {   // a done Custom objective shows its full total, however it was done (its rule, a game master's complete, an action that succeeds it)
            if (const int64_t total = custom_progress_total(d->objectives[i]); total > 0) o.count = static_cast<int32_t>(total);
        }
        log_.touch(q);
        Effect e;
        e.kind = Effect::Kind::ObjectiveDone;
        e.quest = q.record;
        e.objective = o.record;
        fx_.push_back(std::move(e));
        if (!d) return true;
        const bool completes = i < d->objectives.size() && d->objectives[i].completes;
        if (i < d->objectives.size()) run_actions(d->objectives[i].on_success, q, static_cast<int>(i));
        if (q.status == Status::Active && (all_required_done(q, *d) || completes)) complete_quest(q);
        return true;
    }

    bool fail_objective(QuestInstance& q, size_t i) {
        ObjectiveState& o = q.objectives[i];
        if (o.failed || o.completed) return false;
        o.failed = true;
        o.active = false;
        log_.touch(q);
        const content::QuestRow* d = book_.quest(q.record);
        if (d && i < d->objectives.size()) run_actions(d->objectives[i].on_fail, q, static_cast<int>(i));
        return true;
    }

    /// `claimed`: the Claim button asked for the quest of a Destiny milestone or task (claim()), or the hand-in of a commission (hand_in_commission()); any other way to complete one is held back (the
    /// quest stays, active, with its objectives done).
    bool complete_quest(QuestInstance& q, bool claimed = false) {
        if (q.status != Status::Active) return false;
        if (!claimed && sub_quests_ && book_.destiny_claim_child(q.record)) {   // (a world that does not give the Destiny tracks has no milestone or task)
            log_.touch(q);
            return false;
        }
        if (!claimed && book_.commission_child(q.record)) {   // the twin of a commission waits in the log, done, for its hand-in (hand_in_commission): nothing is paid
            log_.touch(q);
            return false;
        }
        q.status = Status::Completed;
        q.end_time = now_;
        log_.touch(q);
        const content::QuestRow* d = book_.quest(q.record);
        if (d) run_actions(d->on_success, q, -1);
        Effect rewards;
        rewards.kind = Effect::Kind::GrantRewards;
        rewards.quest = q.record;
        if (d) {
            rewards.tables = d->rewards;
            for (size_t i = 0; i < q.objectives.size() && i < d->objectives.size(); ++i) {
                if (!q.objectives[i].completed) continue;
                rewards.tables.insert(rewards.tables.end(), d->objectives[i].rewards.begin(), d->objectives[i].rewards.end());
            }
        }
        if (!rewards.tables.empty()) fx_.push_back(std::move(rewards));
        Effect done;
        done.kind = Effect::Kind::QuestDone;
        done.quest = q.record;
        fx_.push_back(std::move(done));
        if (d) count_completed_quest(q, *d);   // (the Destiny task that asks for finished quests)
        return true;
    }

    bool fail_quest(QuestInstance& q) {
        if (q.status != Status::Active) return false;
        q.status = Status::Failed;
        q.end_time = now_;
        log_.touch(q);
        const content::QuestRow* d = book_.quest(q.record);
        if (d) run_actions(d->on_fail, q, -1);
        Effect e;
        e.kind = Effect::Kind::QuestFailed;
        e.quest = q.record;
        fx_.push_back(std::move(e));
        return true;
    }

    // ---- the actions ----------------------------------------------------------------------------------------------------------------------------------------------

    /// Runs a list of actions of quest `q` (of its objective `self`, or -1 for the quest's own list).  True when any of them changed something.
    bool run_actions(const std::vector<content::QuestAction>& list, QuestInstance& q, int self) {
        bool any = false;
        for (const content::QuestAction& a : list) {
            if (!a.rule.empty()) {
                ev_.scope(q.record);
                const bool ok = ev_.holds(a.rule);
                ev_.scope(0);
                if (!ok) continue;
            }
            any = apply(a, q, self) || any;
        }
        return any;
    }

    bool apply(const content::QuestAction& a, QuestInstance& q, int self) {
        QuestInstance* tq = &q;
        if (a.quest != 0 && a.quest != q.record) tq = log_.find(a.quest);   // an action may name another quest the character has
        int target = -1;
        if (tq) target = a.objective != 0 ? index_of(*tq, a.objective) : (tq == &q ? self : -1);
        const std::string& n = a.action;
        if (n == "RevealObjective" || n == "HideObjective" || n == "WakeObjective" || n == "ActivateObjective" || n == "DeactivateObjective" || n == "SucceedObjective" ||
            n == "FailObjective" || n == "ResetObjective") {
            if (!tq || target < 0) return false;
            ObjectiveState& o = tq->objectives[static_cast<size_t>(target)];
            const size_t i = static_cast<size_t>(target);
            if (n == "RevealObjective") {
                if (!o.hidden) return false;
                o.hidden = false;
            } else if (n == "HideObjective") {
                if (o.hidden) return false;
                o.hidden = true;
            } else if (n == "WakeObjective") {
                if (o.awake) return false;
                o.awake = true;
            } else if (n == "ActivateObjective") {
                if (o.completed) return false;   // an objective that is done stays done (a conversation node that is entered again must not open it again; ResetObjective does)
                activate(*tq, i);
                return true;
            } else if (n == "DeactivateObjective") {
                if (!o.active) return false;
                o.active = false;
            } else if (n == "SucceedObjective") {
                return complete_objective(*tq, i);
            } else if (n == "FailObjective") {
                return fail_objective(*tq, i);
            } else {   // ResetObjective
                o.active = o.succeeded = o.completed = o.failed = false;
                o.count = 0;
            }
            log_.touch(*tq);
            return true;
        }
        if (n == "CompleteQuest") return tq && complete_quest(*tq);
        if (n == "FailQuest") return tq && fail_quest(*tq);
        if (n == "ActivateQuest") {
            if (a.quest == 0) return false;
            Effect e;
            e.kind = Effect::Kind::StartQuest;
            e.quest = a.quest;
            fx_.push_back(std::move(e));
            return true;
        }
        if (n == "IncrementQuestVariable") {
            log_.set_quest_variable(q.record, a.variable, log_.quest_variable(q.record, a.variable) + a.value);
            return true;
        }
        if (n == "SetQuestVariable") {
            log_.set_quest_variable(q.record, a.variable, a.value);
            return true;
        }
        if (n == "SetPlayerVariable") {
            log_.set_variable(a.variable, a.value);
            return true;
        }
        if (n == "IncrementPlayerVariable") {
            log_.set_variable(a.variable, log_.variable(a.variable) + a.value);
            return true;
        }
        if (n == "RemovePlayerVariable") {
            log_.set_variable(a.variable, 0);
            return true;
        }
        if (n == "GrantItem") {
            if (a.reward_table == 0) return false;
            Effect e;
            e.kind = Effect::Kind::GrantTable;
            e.quest = q.record;
            e.tables.push_back(a.reward_table);
            fx_.push_back(std::move(e));
            return true;
        }
        if (n == "RemoveItem") {
            if (a.items.empty()) return false;
            Effect e;
            e.kind = Effect::Kind::RemoveItems;
            e.items = a.items;
            fx_.push_back(std::move(e));
            return true;
        }
        if (n == "Toast") {
            if (a.text.empty()) return false;
            Effect e;
            e.kind = Effect::Kind::Toast;
            e.text = a.text;
            fx_.push_back(std::move(e));
            return false;
        }
        // the world's own switches (spawns, weather, effects, foliage ...) and the variables of the world: not done by this milestone
        told("the quest action " + n + " is not done yet");
        return false;
    }

    // ---- the tick -------------------------------------------------------------------------------------------------------------------------------------------------

    /// What a Custom objective's rule says, read in ONE evaluation: `holds` (the rule alone decides when the objective is done: the count never does) and `count`, the number the objective
    /// shows (the client's ".Count" variable).
    struct CustomRead {
        bool    holds = false;
        int64_t count = 0;
    };

    /// The count: for a rule of the shape custom_progress_criterion names (one criterion, GreaterThanOrEqual or GreaterThan a value above 1, a left side the evaluator reads as a number) it is
    /// the real progress, the left side's value, at least 0 and below the value while the rule does not hold, and the full total (the value, never below CompletionCount) when it holds.  Every
    /// other rule keeps its count: the quest variable a LocalQuestVariable rule reads, else 1 (CompletionCount) when it holds and 0 when not, never above CompletionCount (at least 1).
    CustomRead read_custom(QuestInstance& q, const content::QuestObjectiveRow& r) {
        std::optional<int64_t> left;
        ev_.scope(q.record);
        const bool ok = ev_.holds(r.rule, left);
        ev_.scope(0);
        CustomRead out;
        out.holds = !r.rule.empty() && ok;
        const int64_t top = std::max<int64_t>(r.count, 1);
        const bool counter = r.rule.criteria.size() == 1 && r.rule.criteria[0].kind == "LocalQuestVariable";
        out.count = std::min<int64_t>(counter ? std::max<int64_t>(0, facts_.quest_variable(q.record, r.rule.criteria[0].variable)) : (ok ? top : 0), top);
        if (const content::DialogueCriterion* c = custom_progress_criterion(r); c && left) out.count = ok ? custom_progress_total(r) : std::clamp<int64_t>(*left, 0, c->value - 1);
        return out;
    }

    /// A SubQuest objective that is active: it starts its quest (kind AutoGrant; the world does, through a StartQuest effect, which asks the quest's own rules again), and is done when
    /// that quest is finished (bWaitForCompletion; else as soon as the character has it).  1: done, -1: the quest failed (so does the objective), 0: it goes on.  The one the Destiny
    /// tracks list as a milestone starts its quest like any other, and that quest is held until the Claim button (complete_quest); a milestone whose quest was finished is done, never started again.
    int sub_quest(QuestInstance& q, size_t i, const content::QuestObjectiveRow& r) {
        const ObjectiveState& o = q.objectives[i];
        if (const QuestInstance* child = log_.find(r.sub_quest)) {
            if (!r.sub_wait) return 1;
            if (child->status == Status::Completed) return 1;
            return child->status == Status::Failed ? -1 : 0;
        }
        const content::QuestRow* child = book_.quest(r.sub_quest);
        if (!child) {
            told("an objective starts the quest " + std::to_string(r.sub_quest) + ", which the data does not hold");
            return 0;
        }
        if ((!child->repeatable || book_.destiny_milestone(o.record)) && log_.completions(child->guid) > 0) return 1;   // finished before (a log that was saved between the child's end and the parent's; a claimed milestone)
        if (r.sub_kind != "AutoGrant") {
            told("a SubQuest objective of the kind " + (r.sub_kind.empty() ? std::string("None") : r.sub_kind) + " is not done yet");
            return 0;
        }
        if (granted_.insert({q.record, o.record}).second) {
            Effect e;
            e.kind = Effect::Kind::StartQuest;
            e.quest = child->guid;
            e.parent = q.record;
            fx_.push_back(std::move(e));
        }
        return 0;
    }

    bool tick_quest(QuestInstance& q, const content::QuestRow& d) {
        bool any = run_actions(d.on_tick, q, -1);
        if (q.status != Status::Active) return true;
        if (d.timeout > 0 && now_ >= q.start_time + d.timeout) {
            if (d.succeed_on_timeout) complete_quest(q);
            else fail_quest(q);
            return true;
        }
        for (size_t i = 0; i < q.objectives.size() && i < d.objectives.size(); ++i) {
            if (q.status != Status::Active) return true;
            ObjectiveState& o = q.objectives[i];
            const content::QuestObjectiveRow& r = d.objectives[i];
            if (o.completed) {   // a done Custom objective shows its full total (one that was done and saved before the count was the real progress holds 1): set once, the log is touched only then
                if (const int64_t total = custom_progress_total(r); total > 0 && o.count != total) {
                    o.count = static_cast<int32_t>(total);
                    log_.touch(q);
                    any = true;
                }
            }
            if (!o.active) {
                if (o.awake && !o.failed && !o.completed) {
                    ev_.scope(q.record);
                    const bool ok = ev_.holds(r.activation);
                    ev_.scope(0);
                    if (ok) {
                        activate(q, i);
                        any = true;
                    }
                }
                continue;
            }
            if (run_actions(r.on_tick, q, static_cast<int>(i))) any = true;
            if (q.status != Status::Active) return true;
            if (r.timeout > 0 && now_ >= o.start_time + r.timeout) {
                any = (r.succeed_on_timeout ? complete_objective(q, i) : fail_objective(q, i)) || any;
                continue;
            }
            bool done;
            if (r.type == "Custom") {
                const CustomRead read = read_custom(q, r);
                if (read.count != o.count) {
                    o.count = static_cast<int32_t>(read.count);
                    log_.touch(q);
                    any = true;
                }
                done = read.holds;
            } else if (sub_quests_ && r.type == "SubQuest" && r.sub_quest != 0) {
                const int state = sub_quest(q, i, r);
                if (state < 0) {
                    any = fail_objective(q, i) || any;
                    continue;
                }
                done = state > 0;
            } else {
                if (r.type == "Collect" && (r.collect_type.empty() || r.collect_type == "InventoryUpdate") && (!r.items.empty() || !r.tags.empty())) {
                    // the count follows the items carried (the bag), up to what the objective asks for
                    const int64_t have = std::min<int64_t>(facts_.item_count(r.items, r.items.empty() ? r.tags : std::vector<std::string>()), std::max<int64_t>(r.count, 0));
                    if (have != o.count) {
                        o.count = static_cast<int32_t>(have);
                        log_.touch(q);
                        any = true;
                    }
                }
                if (r.type == "CompleteQuest" && r.retroactive) {
                    // the quests finished before the objective began count: the count is what the log records, up to what the objective asks for (the same at every look, however often it is made)
                    const int64_t have = std::min<int64_t>(finished_quests(q, r), std::max<int64_t>(r.count, 0));
                    if (have != o.count) {
                        o.count = static_cast<int32_t>(have);
                        log_.touch(q);
                        any = true;
                    }
                }
                if (r.type == "Kill" && r.tag_query && !r.kill_query && r.kill_sets.empty() && r.kill_instances.empty()) told("a kill objective by tag query is not done yet");
                done = o.count >= r.count;
            }
            if (done && complete_objective(q, i)) any = true;
        }
        return any;
    }
};

}  // namespace aoc::worldd::quest
