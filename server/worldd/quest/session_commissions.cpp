// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/session_commissions.cpp: the commission boards on a connection (the members are declared in session/members/commissions.inc)
//
//  A board actor of the world is a quest object whose instance names a board record (quest/commission_boards.h makes the board and its 8 commissions).  A click on it:
//
//    * sets the PlayerController's CurrentCommissionBoard to the board's list (an FCommissionBoardList: protocol/repl/codecs/commission_board_codec.h) and then sends
//      ClientOpenCommissionBoardDialog, which opens the window on what the property holds;
//    * the list is the board's, the same for every player; the player's own part is bCompletedAlready, whether the player has done the card's quest;
//    * a card's click sends ServerNCSBoardAcceptCommission(the card's guid): the card's twin quest is taken through the quest engine like any quest, so its log entry, its markers and its
//      objectives work as any quest's.  The quest has an instance guid of its own, as the game's server gives it; the card's guid and the board's node go on the quest's item as its
//      QuestPreviewGuid and NodeId.  A taken card stays on the board and other players may take it.
//
//  An open window follows the board: when the board draws again (every RefreshTimeMinutes) or the player does a card's quest, the property is set again.
// ============================================================================
#include "session/player_session.h"

#include "bootstrap/constants.h"
#include "protocol/repl/commission_rpc.h"
#include "protocol/repl/destiny_rpc.h"
#include "quest/commission_boards.h"
#include "quest/destiny.h"
#include "world/actor_registry.h"

#include <spdlog/spdlog.h>

#include <cmath>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;

namespace {
constexpr int64_t kObjectiveRecordTypeId = 2174867120698124769LL;   // the type id every quest objective record id carries (the objective table's, NarrativeObjectiveV2)
}

void PlayerSession::register_commissions_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerNCSBoardAcceptCommission", [](PlayerSession& s, const RpcContext& c) { s.on_board_accept(c.conn, c.rpc, c.now); });
}

bool PlayerSession::board_card_done(int64_t quest) const {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    if (const quest::QuestInstance* q = quest_log_.find(quest)) {
        if (q->status == quest::Status::Completed) return true;
        return qb && quest::commission_held(*qb, *q);
    }
    return quest_log_.completions(quest) > 0;
}

repl::CommissionBoardList PlayerSession::board_list(const quest::Board& board) {
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    repl::CommissionBoardList list;
    list.node = board.node;
    list.guid = {board.guid.a, board.guid.b, board.guid.c, board.guid.d};
    list.refreshed_at = bootstrap::effect_clock(board.draw.drawn_at);   // (the clock the client synchronizes to: ClientSetTime's NewSynchronizedTime)
    list.record = board.record;
    for (const quest::BoardCard& card : board.draw.cards) {
        repl::CommissionCard c;
        c.instance = {card.instance.a, card.instance.b, card.instance.c, card.instance.d};
        c.node = board.node;
        c.quest = card.quest;
        c.quest_type = repl::kQuestRecordTypeId;
        if (const content::QuestRow* def = qb ? qb->quest(card.quest) : nullptr) {
            for (const content::QuestObjectiveRow& o : def->objectives) {
                if (o.awake) c.initial_objectives.emplace_back(o.guid, kObjectiveRecordTypeId);   // the objectives awake at the quest's start
            }
        }
        c.completed_already = board_card_done(card.quest);
        if (const content::QuestRow* def = qb ? qb->quest(card.quest) : nullptr) {   // what the hand-in pays: the same roll as the quest's item and its pay, seeded from the card (kept for the card: the list is built every tick the window is open)
            if (card_boxes_.size() > 256) card_boxes_.clear();
            const std::string key = card.instance.hex();
            auto box = card_boxes_.find(key);
            if (box == card_boxes_.end()) box = card_boxes_.emplace(key, commission_reward_box(*def, card.instance)).first;
            if (box->second) c.rewards = *box->second;
        }
        list.commissions.push_back(std::move(c));
    }
    return list;
}

void PlayerSession::on_board_interact(Connection& conn, const world::WorldActor& a, Clock::time_point now) {
    const auto ignore = [&](const std::string& why) {
        ++interact_ignored_;
        spdlog::log(level_for(board_logged_, 60), "[boards] {}: a click on a commission board is ignored: {}", name(), why);
    };
    const quest::CommissionBoards* boards = world_ ? world_->commission_boards() : nullptr;
    const quest::Board* board = boards ? boards->find(a.id) : nullptr;
    if (!board) return ignore("the world holds no board for that actor");
    if (view_->state_of(a.id) != world::ClientState::Awake) return ignore("the client does not have that board open");
    const GoodPosition at = checker_.good();
    const double distance = std::hypot(a.x - at.x, a.y - at.y);
    if (distance > kBoardReachCm) return ignore("it is " + std::to_string(static_cast<int>(distance / 100.0)) + " m away");
    if (!within_budget(vendor_budget_, "a commission board", now) || !room_for(3)) return;
    break_stealth_for_action(conn, now);
    const repl::CommissionBoardList list = board_list(*board);
    board_open_ = a.id;
    board_sent_ = list;
    ++board_opens_;
    spdlog::log(level_for(board_logged_, 60), "[boards] {}: opens {} ({}): {} commission(s), drawn {:.0f} s ago", name(), board->name, a.id, list.commissions.size(), world_->world_clock() - board->draw.drawn_at);
    // the property first (the window reads it when it opens), then the call; a list the player holds already changes nothing
    queue("CurrentCommissionBoard", [list](bootstrap::PlayerBootstrap& pb) { return pb.commission_board(list); }, conn, /*must_build=*/false);
    queue("ClientOpenCommissionBoardDialog", [](bootstrap::PlayerBootstrap& pb) { return pb.open_commission_board_dialog(); }, conn, /*must_build=*/true);
}

void PlayerSession::push_board(Connection& conn) {
    if (board_open_ == 0 || !world_) return;
    const quest::CommissionBoards* boards = world_->commission_boards();
    const quest::Board* board = boards ? boards->find(board_open_) : nullptr;
    if (!board) {   // the board is gone (its town's level changed): the window keeps what it holds
        board_open_ = 0;
        return;
    }
    const repl::CommissionBoardList list = board_list(*board);
    if (list == board_sent_ || !room_for(1)) return;
    board_sent_ = list;
    ++board_pushes_;
    queue("CurrentCommissionBoard", [list](bootstrap::PlayerBootstrap& pb) { return pb.commission_board(list); }, conn, /*must_build=*/false);
}

void PlayerSession::run_commission_boards(Connection& conn, Clock::time_point now) {
    if (board_open_ != 0 && !dead_) push_board(conn);
    run_mayoral(conn, now);   // the mayor's commissions: the sweep of the ones whose time is out and the mayoral board's window (quest/session_mayoral.cpp)
}

void PlayerSession::on_board_accept(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto refuse = [&](const std::string& why) {
        ++board_refused_;
        spdlog::log(level_for(board_logged_, 60), "[boards] {}: a commission is not taken: {}", name(), why);
    };
    const quest::CommissionBoards* boards = world_ ? world_->commission_boards() : nullptr;
    const quest::QuestBook* qb = world_ ? world_->quests() : nullptr;
    const dialogue::Book* book = world_ ? world_->dialogue() : nullptr;
    if (dead_) return refuse("the player is dead");
    if (!boards || !qb || !book) return refuse("the world has no commission boards");
    if (!quests_on_) return refuse("quests are off for this character");
    if (!within_budget(vendor_budget_, "ServerNCSBoardAcceptCommission", now)) return;
    const std::optional<std::array<uint32_t, 4>> words = repl::parse_board_accept_request(rpc.call);
    if (!words) return refuse("the call does not read");
    const quest::Guid128 guid{(*words)[0], (*words)[1], (*words)[2], (*words)[3]};
    if (guid.zero()) return refuse("the guid is zero");
    const quest::CommissionBoards::Found found = boards->find_card(guid);
    if (!found.card) return refuse("no card of any board's current list has the guid " + guid.hex() + " (a list that was drawn again, or none)");
    const world::WorldActor* actor = registry_ ? registry_->find(found.board->actor) : nullptr;
    if (!actor) return refuse("the board is gone");
    const GoodPosition at = checker_.good();
    const double distance = std::hypot(actor->x - at.x, actor->y - at.y);
    if (distance > kBoardReachCm) return refuse("the board " + found.board->name + " is " + std::to_string(static_cast<int>(distance / 100.0)) + " m away");
    const content::QuestRow* def = qb->quest(found.card->quest);
    if (!def) return refuse("the quest " + std::to_string(found.card->quest) + " of the card is not in the data");
    const auto facts = dialogue_facts(nullptr);
    dialogue::Evaluator ev(*book, *facts, [this](const std::string& what) {
        if (dialogue_told_.insert(what).second) spdlog::info("[session] {}: a condition of a quest could not be answered and does not hold: {} (told once)", name(), what);
    });
    if (const quest::Create c = quest_log_.can_start(def, ev, /*bypass_rules=*/false); c != quest::Create::Ok) {
        return refuse(std::string("the quest ") + def->name + " cannot be taken: " + quest::create_name(c));
    }
    start_quest(conn, *def, 0, "the player took a commission", now, quest::CommissionOrigin{guid, found.board->node});
    ++board_taken_;
    const quest::QuestInstance* taken = quest_log_.find(def->guid);   // (the quest has a guid of its own: the card's guid is its QuestPreviewGuid)
    spdlog::log(level_for(board_logged_, 60), "[boards] {}: took the commission {} from {} (instance {}, card {})", name(), def->name, found.board->name, taken ? taken->guid.hex() : std::string("none"), guid.hex());
    push_board(conn);
}

}}  // namespace aoc::worldd
