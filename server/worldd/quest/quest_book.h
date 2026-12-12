// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/quest_book.h  (quests milestone, slice 1, "take a quest")
//
//  The quests of the data, read whole: each quest with its objectives, the quests an NPC offers (and the node its talk starts at while one is on offer), the nodes that offer
//  a quest, the quests a zone of influence starts and the items bound to quests.
// ============================================================================
#pragma once

#include "content/content_db.h"

#include <cctype>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::quest {

/// The milestone of a Destiny track that a quest belongs to (QuestBook::destiny_milestone_child): the quest a milestone objective of the track's own quest starts, which waits for the Claim button.
struct DestinyMilestoneRef {
    size_t  track = 0;       // the index in QuestBook::destiny_tracks()
    int64_t parent = 0;      // the track's own quest
    int64_t objective = 0;   // the milestone objective of the parent that starts the quest
    int64_t child = 0;       // the quest (its rewards are paid by the claim)
};

/// The task of a Destiny track that a quest is (QuestBook::destiny_task_child): the quest an objective of the track's own quest that is no milestone starts.  Its reward waits for the
/// Claim button of its Rewards box, like a milestone's, and the track counts it when it is claimed.
struct DestinyTaskRef {
    size_t  track = 0;       // the index in QuestBook::destiny_tracks()
    int64_t parent = 0;      // the track's own quest
    int64_t objective = 0;   // the objective of the parent that starts the quest
    int64_t child = 0;       // the task's quest
};

class QuestBook {
public:
    QuestBook() = default;
    explicit QuestBook(content::QuestData data) : d_(std::move(data)) {
        for (size_t t = 0; t < d_.destiny_tracks.size(); ++t) {
            const content::DestinyTrackRow& track = d_.destiny_tracks[t];
            milestones_.insert(track.milestones.begin(), track.milestones.end());
        }
        for (size_t t = 0; t < d_.destiny_tracks.size(); ++t) {
            const content::DestinyTrackRow& track = d_.destiny_tracks[t];
            // the quest each milestone objective of the track's own quest starts
            const auto own = d_.quests.find(track.quest);
            if (own == d_.quests.end()) continue;
            for (const int64_t m : track.milestones) {
                for (const content::QuestObjectiveRow& o : own->second.objectives) {
                    if (o.guid == m && o.sub_quest != 0) children_[o.sub_quest] = {t, own->first, m, o.sub_quest};
                }
            }
            // ... and the task each of its other SubQuest objectives starts (the tracks' eight tasks)
            for (const content::QuestObjectiveRow& o : own->second.objectives) {
                if (o.type != "SubQuest" || o.sub_quest == 0 || milestones_.count(o.guid) || children_.count(o.sub_quest) || tasks_.count(o.sub_quest)) continue;
                tasks_[o.sub_quest] = {t, own->first, o.guid, o.sub_quest};
                task_list_.push_back(tasks_[o.sub_quest]);
            }
        }
    }

    const content::QuestRow* quest(int64_t guid) const {
        const auto it = d_.quests.find(guid);
        return it == d_.quests.end() ? nullptr : &it->second;
    }
    const content::QuestRow* by_name(const std::string& name) const {
        const auto it = d_.by_name.find(name);
        return it == d_.by_name.end() ? nullptr : quest(it->second);
    }
    /// A quest named by its record id (digits) or its design name; null for neither.
    const content::QuestRow* find(const std::string& ref) const {
        if (ref.empty()) return nullptr;
        bool digits = true;
        for (const char c : ref) digits = digits && std::isdigit(static_cast<unsigned char>(c));
        if (digits && ref.size() < 19) return quest(std::stoll(ref));
        return by_name(ref);
    }

    /// The quests an NPC offers: its own instance's list, else its asset's (the instance wins, as it does for the conversation); empty for an NPC that offers none.
    const std::vector<content::QuestOfferRow>& offers(int64_t instance, int64_t asset) const {
        static const std::vector<content::QuestOfferRow> none;
        if (const auto it = d_.instance_offers.find(instance); it != d_.instance_offers.end()) return it->second;
        if (const auto it = d_.asset_offers.find(asset); it != d_.asset_offers.end()) return it->second;
        return none;
    }
    const content::QuestAcceptRow* accept(int64_t node) const {
        const auto it = d_.accepts.find(node);
        return it == d_.accepts.end() ? nullptr : &it->second;
    }
    /// The quests the zone of influence starts for a character who stands in it.
    const std::vector<int64_t>& zone_quests(int64_t zoi) const {
        static const std::vector<int64_t> none;
        const auto it = d_.zoi_quests.find(zoi);
        return it == d_.zoi_quests.end() ? none : it->second;
    }
    /// The quests an item is bound to (null: none).
    const std::vector<content::QuestItemLink>* item_links(int64_t item) const {
        const auto it = d_.item_quests.find(item);
        return it == d_.item_quests.end() ? nullptr : &it->second;
    }
    /// Quests from items: the quest the use of an item offers (0: the item offers none).  Only the items whose activation is OfferQuest are listed.
    int64_t item_offer(int64_t item) const {
        const auto it = d_.item_offers.find(item);
        return it == d_.item_offers.end() ? 0 : it->second;
    }
    /// Quests, slice 2: the population sets (of the Kill objectives) a creature stands in; empty for none.
    const std::vector<int64_t>& kill_sets(int64_t instance) const {
        static const std::vector<int64_t> none;
        const auto it = d_.kill_sets.find(instance);
        return it == d_.kill_sets.end() ? none : it->second;
    }
    /// ... the interactable definitions of the Emberspring of a place (an attune point); empty for none.
    const std::vector<int64_t>& shrine_icds(int64_t place) const {
        static const std::vector<int64_t> none;
        const auto it = d_.shrine_icds.find(place);
        return it == d_.shrine_icds.end() ? none : it->second;
    }
    /// ... and the crate type of a crate item (0: the item is no crate).
    int64_t crate_of(int64_t item) const {
        const auto it = d_.item_crate.find(item);
        return it == d_.item_crate.end() ? 0 : it->second;
    }
    /// The Destiny window (quest/destiny.h): the tracks in the data's order, the track a quest record names (its _02_Root; null for none), whether an objective is one of the tracks'
    /// milestone objectives, and the quest each one starts (it waits for the Claim button).
    const std::vector<content::DestinyTrackRow>& destiny_tracks() const { return d_.destiny_tracks; }
    const content::DestinyTrackRow* destiny_track(int64_t track_quest) const {
        for (const content::DestinyTrackRow& t : d_.destiny_tracks) {
            if (t.track_quest == track_quest) return &t;
        }
        return nullptr;
    }
    bool destiny_milestone(int64_t objective) const { return milestones_.count(objective) != 0; }
    /// The milestone a quest is the quest of (the quest a track's milestone objective starts; it waits for the Claim button); null for any other quest.
    const DestinyMilestoneRef* destiny_milestone_child(int64_t quest) const {
        const auto it = children_.find(quest);
        return it == children_.end() ? nullptr : &it->second;
    }
    /// The task a quest is the quest of (a task of a track: the quest a non-milestone objective of the track's own quest starts); null for any other quest.
    const DestinyTaskRef* destiny_task_child(int64_t quest) const {
        const auto it = tasks_.find(quest);
        return it == tasks_.end() ? nullptr : &it->second;
    }
    /// Every task of the tracks, in the data's order (the tracks', then each own quest's objectives').
    const std::vector<DestinyTaskRef>& destiny_tasks() const { return task_list_; }
    /// Whether a quest waits for the Claim button when it is done: the quest of a milestone or of a track's task.
    bool destiny_claim_child(int64_t quest) const { return children_.count(quest) != 0 || tasks_.count(quest) != 0; }
    /// Whether a quest is the twin of a commission record (the commission boards): a quest of flavor Commission named "zLegacy_<the record's name>".  Such a quest that is done waits in the
    /// log, done, paying nothing, until the commission's hand-in (quest/destiny.h commission_held).
    bool commission_child(int64_t quest) const {
        const content::QuestRow* q = this->quest(quest);
        return q && q->flavor == "Commission" && q->name.rfind("zLegacy_", 0) == 0;
    }
    size_t quests() const { return d_.quests.size(); }
    const content::QuestData& data() const { return d_; }

    /// Every reward table a quest can hand out: its own and its objectives', the ones its actions give (GrantItem), and the ones of the quest items that creatures drop for an objective.
    /// The world reads them into the reward book that the quests roll.
    std::set<int64_t> reward_tables() const {
        std::set<int64_t> out;
        const auto take = [&](const std::vector<content::QuestAction>& list) {
            for (const content::QuestAction& a : list) {
                if (a.reward_table != 0) out.insert(a.reward_table);
            }
        };
        for (const auto& [guid, q] : d_.quests) {
            out.insert(q.rewards.begin(), q.rewards.end());
            take(q.start_actions);
            take(q.on_success);
            take(q.on_fail);
            take(q.on_tick);
            for (const content::QuestObjectiveRow& o : q.objectives) {
                out.insert(o.rewards.begin(), o.rewards.end());
                take(o.on_start);
                take(o.on_tick);
                take(o.on_success);
                take(o.on_fail);
                for (const content::QuestObjectiveRow::ItemReward& ir : o.item_rewards) {
                    if (ir.table != 0) out.insert(ir.table);
                }
            }
        }
        out.erase(0);
        return out;
    }

private:
    content::QuestData d_;
    std::set<int64_t>  milestones_;   // the Destiny tracks' milestone objectives
    std::map<int64_t, DestinyMilestoneRef> children_;   // the quest of each milestone -> the milestone
    std::map<int64_t, DestinyTaskRef>      tasks_;      // the quest of each task -> the task
    std::vector<DestinyTaskRef>            task_list_;  // ... in the data's order
};

}  // namespace aoc::worldd::quest
