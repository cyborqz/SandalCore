// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/destiny.h  (quests milestone, the Destiny window: the tracks)
//
//  The Destiny window shows six tracks.  In the data a track is a chain of quests: the track quest the window's request names (First Steps: Destiny_Novice_FirstStep_02_Root) has one
//  SubQuest objective that starts the track's own quest (Destiny_Novice_FirstStep_02), and that quest has twelve SubQuest objectives: eight tasks, each started at once and each
//  raising the quest variable Destiny_Reward by one when its quest is done, and the milestones, which wait for Destiny_Reward to reach their number.  The master quest
//  Destiny_Root_Quest has one SubQuest objective for each track's own quest, with the character-level rule that opens the track (First Steps and Combat at level 1, the other four at 5).
//
//  What the game's server does with them (the answers the game's own server sent are the evidence):
//    * the master quest and the track quests never reach the client's quest cache; the six own quests do, with their task quests under them.  So the character's log holds the own
//      quests and the tasks only: seeds() names the own quests whose gate holds now and that are neither in the log nor finished.
//    * ClientReceiveDestinyClientData answers each track the client names: its track quest, the guid of the track's OWN quest instance (the guid the window blacklists and looks up in
//      the cache; zero when the character has none), how many of the eight tasks are done (the quest variable Destiny_Reward), the eight and whether the quest is in the log and active.
//      A track that is finished (its own quest done, and out of the log a moment later) stays in the window as an active row at eight of eight, with no guid.
//    * A milestone of a track (an objective of the track's own quest that opens at a count of tasks) starts its own quest when it opens.  That quest's start actions do all its work, and
//      the engine HOLDS it: it stays in the log, active, with its one objective done, until the Claim button asks for it; the claim completes it (its reward table is paid then), which
//      completes the milestone's objective, and the track's own quest when its last milestone is.  A milestone is claimed when its quest is recorded as finished.
//    * A task of a track is held the same way (it is not given at once: the player claims it): when its required objectives are done its quest stays in the log, active, unpaid, and the
//      Claim button of its Rewards box asks for it.  The track's parent objective of the task stays active until then, so the count (Destiny_Reward), the window's answer and the
//      milestones that open at a count move at the claim.  The reward the box lists is the task's table resolved without a roll (the client reads it from the task's cache item).
//    * The tasks that were finished and paid before the claims began are re-opened once for each character (destiny_reopen_tasks): each comes back as a held task, claimable once.  Its
//      parent objective is done already, so its claim pays its table and raises nothing.
//
//  Pure logic over the log and the data: no network, no clock.
// ============================================================================
#pragma once

#include "dialogue/requirement.h"
#include "quest/quest_book.h"
#include "quest/quest_log.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace aoc::worldd::quest {

/// The master quest's name in the data.
inline constexpr const char* kDestinyMasterQuest = "Destiny_Root_Quest";
/// The quest variable that counts a track's finished tasks (the quest variable name the tasks' success actions raise).
inline constexpr const char* kDestinyRewardVariable = "Destiny_Reward";

/// The own quests the character takes now: each SubQuest objective of the master quest whose activation rule holds starts its quest, when the character has it neither in the log nor
/// finished (QuestLog::can_start).  In the master quest's order.  Nothing here changes the log: the caller starts the quests (which may change what the next one's rule sees).
inline std::vector<const content::QuestRow*> destiny_seeds(const QuestBook& book, const QuestLog& log, dialogue::Evaluator& ev) {
    std::vector<const content::QuestRow*> out;
    const content::QuestRow* master = book.by_name(kDestinyMasterQuest);
    if (!master) return out;
    for (const content::QuestObjectiveRow& o : master->objectives) {
        if (o.type != "SubQuest" || o.sub_quest == 0) continue;
        if (!ev.holds(o.activation)) continue;
        const content::QuestRow* own = book.quest(o.sub_quest);
        if (own && log.completions(own->guid) == 0 && log.can_start(own, ev, /*bypass_rules=*/false) == Create::Ok) out.push_back(own);   // (a track that was finished is never taken again)
    }
    return out;
}

/// One track of the window's answer.
struct DestinyAnswer {
    int64_t track_quest = 0;      // the quest the client named (echoed)
    Guid128 guid;                 // the track's own quest instance in the log (zero: none; zero for a finished track too)
    int32_t completed = 0;        // the tasks done: the quest variable Destiny_Reward, never above `total` (a finished track: `total`)
    int32_t total = 0;            // the tasks: the own quest's objectives that have no activation rule
    bool    active = false;       // the quest is in the log and active (a finished track: yes, the window draws it as an active row at eight of eight)
};

/// The answer for the track the client names by `track_quest` (a _02_Root record); nullopt for a quest that is no track of the data.
inline std::optional<DestinyAnswer> destiny_answer(const QuestBook& book, const QuestLog& log, int64_t track_quest) {
    const content::DestinyTrackRow* track = book.destiny_track(track_quest);
    if (!track) return std::nullopt;
    DestinyAnswer a;
    a.track_quest = track_quest;
    const content::QuestRow* own = track->quest != 0 ? book.quest(track->quest) : nullptr;
    if (!own) return a;
    for (const content::QuestObjectiveRow& o : own->objectives) {
        if (o.activation.empty()) ++a.total;
    }
    const QuestInstance* q = log.find(own->guid);
    if (log.completions(own->guid) > 0 || (q && q->status == Status::Completed)) {   // the track is finished: the quest is recorded done (or is done and about to leave the log)
        a.completed = a.total;
        a.active = true;
        return a;
    }
    if (q) {
        a.guid = q->guid;
        a.active = q->status == Status::Active;
        a.completed = static_cast<int32_t>(std::clamp<int64_t>(log.quest_variable(own->guid, kDestinyRewardVariable), 0, a.total));
    }
    return a;
}

/// The answers to a request that names `tracks` (the DestinyTrackQuest of each element, in the client's order): one for each track of the data, in the request's order, a track named
/// twice answered once, a quest that is no track skipped.  At most `kMaxDestinyRequest` elements are read.
inline constexpr size_t kMaxDestinyRequest = 16;
inline std::vector<DestinyAnswer> destiny_answers(const QuestBook& book, const QuestLog& log, const std::vector<int64_t>& tracks) {
    std::vector<DestinyAnswer> out;
    for (size_t i = 0; i < tracks.size() && i < kMaxDestinyRequest; ++i) {
        const bool again = std::any_of(out.begin(), out.end(), [&](const DestinyAnswer& a) { return a.track_quest == tracks[i]; });
        if (again) continue;
        if (auto a = destiny_answer(book, log, tracks[i])) out.push_back(*a);
    }
    return out;
}

/// Whether `q` is the quest of a milestone or of a task that waits for the Claim button: such a quest that is started and active, with every objective that is not optional done.
inline bool destiny_held(const QuestBook& book, const QuestInstance& q) {
    if (q.status != Status::Active || q.objectives.empty() || !book.destiny_claim_child(q.record)) return false;
    const content::QuestRow* d = book.quest(q.record);
    if (!d) return false;
    for (size_t i = 0; i < q.objectives.size(); ++i) {
        const bool optional = i < d->objectives.size() && d->objectives[i].optional;
        if (!optional && !q.objectives[i].completed) return false;
    }
    return true;
}

/// Whether `q` is the twin quest of a commission that is started and active with every objective that is not optional done: it waits in the log, done, and pays nothing (the commission
/// boards' first slice: the hand-in and its pay come later).  The client is sent such a quest as done, as a Destiny quest that waits for its claim is.
inline bool commission_held(const QuestBook& book, const QuestInstance& q) {
    if (q.status != Status::Active || q.objectives.empty() || !book.commission_child(q.record)) return false;
    const content::QuestRow* d = book.quest(q.record);
    if (!d) return false;
    for (size_t i = 0; i < q.objectives.size(); ++i) {
        const bool optional = i < d->objectives.size() && d->objectives[i].optional;
        if (!optional && !q.objectives[i].completed) return false;
    }
    return true;
}

/// A quest that waits, done, in the log: a Destiny milestone's or task's for its Claim button, or a commission's for its hand-in.  What the client is told of its state.
inline bool done_and_waiting(const QuestBook& book, const QuestInstance& q) { return destiny_held(book, q) || commission_held(book, q); }

/// One milestone of a track, as the window's milestone list shows it.
struct DestinyMilestone {
    int64_t objective = 0;     // the milestone objective of the track's own quest
    int64_t child = 0;         // the milestone's quest
    bool    held = false;      // the quest is in the log and waits for the Claim button
    bool    claimed = false;   // the quest was claimed: it is recorded as finished (or is done and about to leave the log)
    bool operator==(const DestinyMilestone&) const = default;
};

/// The milestones of `track`, in the data's order (the window's: 2, 4, 6, 8 tasks; Combat 3, 6, 8).  An objective that starts no quest is left out.
inline std::vector<DestinyMilestone> destiny_milestones(const QuestBook& book, const QuestLog& log, const content::DestinyTrackRow& track) {
    std::vector<DestinyMilestone> out;
    const content::QuestRow* own = track.quest != 0 ? book.quest(track.quest) : nullptr;
    if (!own) return out;
    for (const int64_t m : track.milestones) {
        for (const content::QuestObjectiveRow& o : own->objectives) {
            if (o.guid != m || o.sub_quest == 0) continue;
            DestinyMilestone d;
            d.objective = m;
            d.child = o.sub_quest;
            const QuestInstance* q = log.find(o.sub_quest);
            d.held = q && destiny_held(book, *q);
            d.claimed = log.completions(o.sub_quest) > 0 || (q && q->status == Status::Completed);
            out.push_back(d);
        }
    }
    return out;
}

/// The tasks of the tracks that the log records as finished and no longer holds (the character finished and was paid them before the Claim button was asked for), taken back into the log
/// once, held: each one's objectives are done, its quest is active, and the Claim button of its Rewards box pays its table (its parent objective is done already: nothing counts again).
/// Done at most once for a character: the mark kDestinyTasksReopened (a variable of the log, saved with it) is set whatever the number is, and a log that holds it re-opens nothing.
/// Returns how many it re-opened (0: none, or the mark was set already).  A data with no tasks sets nothing.
inline size_t destiny_reopen_tasks(const QuestBook& book, QuestLog& log, double now) {
    if (book.destiny_tasks().empty() || log.variable(kDestinyTasksReopened) != 0) return 0;
    size_t reopened = 0;
    for (const DestinyTaskRef& t : book.destiny_tasks()) {
        if (log.completions(t.child) == 0 || log.find(t.child)) continue;
        const content::QuestRow* def = book.quest(t.child);
        if (!def || def->objectives.empty() || log.instances().size() >= kMaxQuests) continue;
        const Started s = log.start(*def, now, /*source=*/0, /*run_actions=*/false);
        if (!s.instance) continue;
        for (size_t i = 0; i < s.instance->objectives.size() && i < def->objectives.size(); ++i) {   // (every objective done, as the quest was when it was finished)
            ObjectiveState& o = s.instance->objectives[i];
            o.awake = true;
            o.hidden = false;
            o.active = false;
            o.completed = o.succeeded = true;
            o.failed = false;
            o.count = static_cast<int32_t>(std::clamp<int64_t>(std::max<int64_t>(def->objectives[i].count, custom_progress_total(def->objectives[i])), 0, 1 << 30));   // (a Custom task shows its full total: "10 of 10")
        }
        ++reopened;
    }
    log.set_variable(kDestinyTasksReopened, 1);
    if (reopened != 0) log.link_parents(book.data());
    return reopened;
}

}  // namespace aoc::worldd::quest
