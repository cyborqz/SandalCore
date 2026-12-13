// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_held_trade.h: a player trade commit that holds a character's bags, for the TUs that test what waits for them (the citizen vendor and the artisan building vendors)
// ============================================================================
#pragma once

#include "items_session_ws_helpers.h"
#include "trade/trade_book.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

/// A player of the world's trade book that is no session: one of the two characters of a trade the test runs.  It agrees to whatever it is asked and holds nothing.
class CsvGhost : public trade::TradePeer {
public:
    explicit CsvGhost(std::string id) : id_(std::move(id)) {}
    std::string character_id() const override { return id_; }
    bool can_commit_trade() const override { return true; }
    bool collect_trade_offer(const trade::OfferSide&, std::vector<svc::InventoryItem>& out) const override {
        out.clear();
        return true;
    }
    trade::PlanError plan_trade_side(const trade::OfferSide&, const std::vector<svc::InventoryItem>&, int64_t, trade::TradeSidePlan& out) const override {
        out.persist.character_id = id_;
        return trade::PlanError::None;
    }
    trade::TradeBeforeSnapshot capture_before_trade_snapshot() const override {
        trade::TradeBeforeSnapshot before;
        before.character_id = id_;
        return before;
    }
    void apply_committed_trade(const trade::TradeSidePlan&) override {}
    void on_trade_commit_aborted() override {}
    void on_trade_commit_undecided() override {}

private:
    std::string id_;
};

/// A trade commit of two other characters, one of them named `character_id`, held at the harness's sink: the world's trade worker is inside the call, so the world says it saves that
/// character's bags (`trade_saving`), while the session of that character is no part of the trade (its own `trade_commit_pending()` is false).  That is a commit that the ended session of
/// a character left out, seen by the session that took its place.  The commit is let go by `let_go`, or when this is destroyed: declare it after the Harness, whose world waits for the worker.
class CsvHeldTrade {
public:
    explicit CsvHeldTrade(Harness& h) : h_(h) {}
    CsvHeldTrade(const CsvHeldTrade&) = delete;
    CsvHeldTrade& operator=(const CsvHeldTrade&) = delete;
    ~CsvHeldTrade() {
        let_go();
        if (!started_) return;
        trade::TradeBook& book = *h_.fx.world->trade_book();   // (the book keeps no pointer to the ghosts past their life: the trade ends with them)
        book.disconnect(kOne, 0, kOnePawn);
        book.disconnect(kTwo, 0, kTwoPawn);
    }

    /// Runs the two characters' trade up to its commit; true when the commit is in the sink's hands and held there.
    bool start(const std::string& character_id) {
        h_.sink.on_commit = [this](const svc::CommitTradeRequest&) {
            std::unique_lock<std::mutex> lock(mu_);
            entered_ = true;
            cv_.notify_all();
            cv_.wait(lock, [this] { return released_; });
            return svc::CommitTradeResult{svc::CallStatus::Ok, false, {}};
        };
        one_ = std::make_unique<CsvGhost>(character_id);
        two_ = std::make_unique<CsvGhost>("0000000000000000000000000000c0de");
        trade::TradeBook& book = *h_.fx.world->trade_book();
        const double now = world_time_at(h_.t);
        started_ = true;
        book.connect(kOne, "Ghost one", kOnePawn, one_.get());
        book.connect(kTwo, "Ghost two", kTwoPawn, two_.get());
        const trade::PlayerStatus ready{true, false, false, false};   // phased in, alive, out of combat, not corrupted
        book.update_status(kOne, kOnePawn, ready, now);
        book.update_status(kTwo, kTwoPawn, ready, now);
        book.update_position(kOne, kOnePawn, 0, 0, 0);
        book.update_position(kTwo, kTwoPawn, 0, 0, 0);
        if (book.request(kOne, kTwo, now) != 0) return false;
        if (!book.respond(kTwo, kOne, static_cast<uint8_t>(repl::TradeRequestResponse::Accept), now)) return false;
        const trade::ActiveTrade* active = book.active_trade(kOne);
        if (!active) return false;
        const trade::TradeGuid guid = active->guid;
        // the first one offers 500 copper (an empty trade cannot be locked), both lock, and when the confirm guard has passed both confirm: the commit goes to the worker
        if (!book.apply_offer(kOne, guid, 1, true, {}, {}, 500)) return false;
        if (!book.lock_trade(kOne, guid, now + 3) || !book.lock_trade(kTwo, guid, now + 3)) return false;
        if (!book.confirm_trade(kOne, guid, now + 6) || !book.confirm_trade(kTwo, guid, now + 6)) return false;
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait_for(lock, std::chrono::seconds(3), [this] { return entered_; });
        return entered_;
    }

    /// The worker's call returns: the commit is answered, and the world takes the answer on its next ticks.
    void let_go() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            released_ = true;
        }
        cv_.notify_all();
    }

    /// Runs the world (the trade book takes the worker's answer on its tick) until it no longer saves `character_id`'s bags for a trade.
    bool wait_settled(Harness& h, const std::string& character_id) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (h.fx.world->trade_saving(character_id)) {
            if (std::chrono::steady_clock::now() > until) return false;
            h.fx.world->tick_world(world_time_at(h.t));
            ws_run(h, 20);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return true;
    }

private:
    static constexpr trade::PlayerGuid kOne{0x6057u, 0u, 0u, 1u}, kTwo{0x6057u, 0u, 0u, 2u};
    static constexpr uint64_t          kOnePawn = 0x7a001, kTwoPawn = 0x7a002;
    Harness&                           h_;
    std::unique_ptr<CsvGhost>          one_, two_;
    std::mutex                         mu_;
    std::condition_variable            cv_;
    bool                               entered_ = false, released_ = false, started_ = false;
};
