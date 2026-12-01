// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/codecs/commission_board_codec.h
//
//  FCommissionBoardList: the PlayerController's replicated CurrentCommissionBoard, the list of commissions the board window shows.  A NetSerialize struct, as the client's own code
//  (UScriptStruct::TCppStructOps<FCommissionBoardList>::NetSerialize and the element serializer of FQuestPreview) runs it.  Bit stream, LSB first; a count or a number is a raw word
//  ("Ar << int32"), an int64 64 bits, a double 64 bits.
//
//    64            NodeGuid (int64)                     the node whose board it is
//    128           Guid (FGuid: four 32-bit words)      the board's own guid
//    64            TimeOfLastRefresh (double)           when the list was drawn, on the clock the client synchronizes to
//    64            CommissionBoardRecordId (int64)      the board record the window reads its refresh time and its tag query from
//    32            Commissions: the count, then each element (an FQuestPreview) as
//        128           QuestId: the quest's Guid and TypeId (two int64: the Name of the Id is not on the wire)
//        32 + n x 128  InitialObjectives                a count, then each objective as its Guid and its TypeId (two int64)
//        ...           BaseQuestRewards (FRewardInstance, quest_codec.h)
//        64            NodeId (int64)
//        128           InstanceGuid (FGuid)             what the card's click names (ServerNCSBoardAcceptCommission)
//        32            bCompletedAlready (an int32, non-zero: true)
//
//  An empty list is 64 + 128 + 64 + 64 + 32 = 352 bits.  A card with no objectives and an empty reward is 128 + 32 + 192 + 64 + 128 + 32 = 576 bits; each objective adds 128.
//  The order is the client's own element serializer's: it reads QuestId, InitialObjectives, BaseQuestRewards, NodeId, InstanceGuid and bCompletedAlready, which is not the struct's.  It was written the other way
//  round at first (the instance guid first, the quest after the node): the client then read the instance guid as the card's QuestId ("Invalid Commission Record Id") and sent the quest's words back as the
//  card's instance guid.  No recording holds a board's list, so nothing here is proven against a capture.
// ============================================================================
#pragma once

#include "protocol/repl/value.h"

#include <cstdint>
#include <utility>
#include <vector>

namespace aoc { namespace protocol { namespace repl {

/// The most cards one list holds and the most objectives one card lists (a board shows 8).
constexpr size_t kMaxCommissionCards = 64;
constexpr size_t kMaxCommissionObjectives = 64;

/// One element of the list: FQuestPreview.
struct CommissionCard {
    GuidValue                                 instance;               // InstanceGuid
    std::vector<std::pair<int64_t, int64_t>>  initial_objectives;     // InitialObjectives: each objective's Guid and TypeId
    RewardInstance                            rewards;                // BaseQuestRewards
    int64_t                                   node = 0;               // NodeId
    int64_t                                   quest = 0;              // QuestId.Guid
    int64_t                                   quest_type = 0;         // QuestId.TypeId
    bool                                      completed_already = false;
    bool operator==(const CommissionCard&) const = default;
};

/// FCommissionBoardList.
struct CommissionBoardList {
    int64_t                      node = 0;               // NodeGuid
    GuidValue                    guid;                   // Guid
    double                       refreshed_at = 0;       // TimeOfLastRefresh
    int64_t                      record = 0;             // CommissionBoardRecordId
    std::vector<CommissionCard>  commissions;
    bool operator==(const CommissionBoardList& o) const {
        return node == o.node && guid == o.guid && same_bits(refreshed_at, o.refreshed_at) && record == o.record && commissions == o.commissions;
    }
};

}}}  // namespace aoc::protocol::repl
