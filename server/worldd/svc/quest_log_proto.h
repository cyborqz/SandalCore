// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/quest_log_proto.h
//
//  A character's quest log as the quest service's message (aoc.quest.v1.QuestLog).  Two callers write it: the quest service's SaveLog (quest/quest_service.cpp) and the character
//  service's SaveInventoryAndQuests (svc/grpc_services.cpp, the hand-in of a commission), so the two say the same thing about a log.
// ============================================================================
#pragma once

#include "aoc/quest/v1/quest.pb.h"
#include "svc/services.h"

namespace aoc::worldd::svc {

/// Fills `out` (empty) with `log`.
inline void fill_quest_log(::aoc::quest::v1::QuestLog* out, const SavedQuestLog& log) {
    for (const SavedQuest& s : log.instances) {
        ::aoc::quest::v1::QuestInstance* q = out->add_instances();
        q->set_instance_guid(s.instance_guid);
        q->set_record_id(s.record_id);
        q->set_status(s.status);
        q->set_start_time(s.start_time);
        q->set_source_guid(s.source_guid);
        q->set_preview_guid(s.preview_guid);
        q->set_node_id(s.node_id);
        for (const SavedObjective& so : s.objectives) {
            ::aoc::quest::v1::ObjectiveState* o = q->add_objectives();
            o->set_instance_guid(so.instance_guid);
            o->set_record_id(so.record_id);
            o->set_active(so.active);
            o->set_awake(so.awake);
            o->set_hidden(so.hidden);
            o->set_completed(so.completed);
            o->set_succeeded(so.succeeded);
            o->set_failed(so.failed);
            o->set_count(so.count);
            o->set_start_time(so.start_time);
        }
    }
    for (const SavedCompleted& c : log.completed) {
        ::aoc::quest::v1::CompletedQuest* o = out->add_completed();
        o->set_record_id(c.record_id);
        o->set_count(c.count);
    }
    for (const SavedVariable& v : log.variables) {
        ::aoc::quest::v1::PlayerVariable* o = out->add_variables();
        o->set_name(v.name);
        o->set_value(v.value);
    }
}

}  // namespace aoc::worldd::svc
