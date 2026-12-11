// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// ============================================================================
//  session/friend_lookups.inc
//
//  Social, step 7: the lookup worker of one world.  Every friend character lookup (join refresh by id, friend request by name and offline
//  by id, offline accept/remove by id, and character name checks by name) runs here off the network thread so a slow character service cannot
//  stall other players' ticks.  Jobs run in submission order; results wait under their ticket until taken.  A session that ends cancels every
//  pending ticket (completed, queued, or currently in flight) so finished results never accumulate in done_.  A job holds the sink it was
//  submitted with, so a worker that outlives nothing asks nothing.
// ============================================================================
#pragma once

#include <spdlog/spdlog.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>

namespace aoc { namespace worldd {

/// One worker thread for a world's friend lookups (session/player_world.h).
class FriendLookups {
public:
    FriendLookups() : thread_([this] { run(); }) {}
    ~FriendLookups() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stop_ = true;
            jobs_.clear();
            done_.clear();
            cancelled_.clear();
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
        {
            std::lock_guard<std::mutex> lock(mu_);
            done_.clear();
            cancelled_.clear();
        }
    }
    FriendLookups(const FriendLookups&) = delete;
    FriendLookups& operator=(const FriendLookups&) = delete;

    /// Queues a lookup of `key` and returns its ticket.  `sink` is asked on the worker; null answers Failed.
    uint64_t submit(const std::string& key, bool by_name, PositionSink* sink) {
        std::lock_guard<std::mutex> lock(mu_);
        const uint64_t ticket = next_++;
        if (stop_) {
            done_[ticket] = svc::CharacterResult{};
            return ticket;
        }
        jobs_.push_back(Job{ticket, key, by_name, sink});
        cv_.notify_one();
        return ticket;
    }

    /// Takes the result of `ticket` when it is ready; false when it is not (or was never submitted).
    bool take(uint64_t ticket, svc::CharacterResult& out) {
        std::lock_guard<std::mutex> lock(mu_);
        const auto it = done_.find(ticket);
        if (it == done_.end()) return false;
        out = std::move(it->second);
        done_.erase(it);
        return true;
    }

    /// Cancels `ticket` whether it is already done, still queued, or currently executing on the worker.
    void cancel(uint64_t ticket) {
        if (ticket == 0) return;
        std::lock_guard<std::mutex> lock(mu_);
        if (done_.erase(ticket) > 0) return;
        for (auto it = jobs_.begin(); it != jobs_.end(); ++it) {
            if (it->ticket == ticket) {
                jobs_.erase(it);
                return;
            }
        }
        if (in_flight_ticket_ == ticket) {
            cancelled_.insert(ticket);
        }
    }

    /// Drains all queued jobs (resolving uncancelled ones as Failed so no session hangs or leaks locks) and waits until any
    /// currently running lookup returns from its sink, keeping the worker alive and ticket numbering strictly monotonic.
    void detach_sink() {
        std::unique_lock<std::mutex> lock(mu_);
        while (!jobs_.empty()) {
            const uint64_t ticket = jobs_.front().ticket;
            jobs_.pop_front();
            if (cancelled_.erase(ticket) == 0) {
                done_[ticket] = svc::CharacterResult{};
            }
        }
        idle_cv_.wait(lock, [this] { return in_flight_ticket_ == 0; });
    }

    /// Completed results currently held in `done_` waiting to be taken.
    size_t done_count() const {
        std::lock_guard<std::mutex> lock(mu_);
        return done_.size();
    }

    /// Queued and in-flight jobs that have not yet finished on the worker.
    size_t pending_count() const {
        std::lock_guard<std::mutex> lock(mu_);
        return jobs_.size() + (in_flight_ticket_ != 0 ? 1u : 0u);
    }

private:
    struct Job {
        uint64_t      ticket = 0;
        std::string   key;
        bool          by_name = true;
        PositionSink* sink = nullptr;
    };

    void run() {
        std::unique_lock<std::mutex> lock(mu_);
        for (;;) {
            cv_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
            if (stop_) return;
            Job job = std::move(jobs_.front());
            jobs_.pop_front();
            in_flight_ticket_ = job.ticket;
            lock.unlock();
            svc::CharacterResult result;
            if (job.sink) result = job.by_name ? job.sink->character_by_name(job.key) : job.sink->character_by_id(job.key);
            lock.lock();
            in_flight_ticket_ = 0;
            const bool drop = cancelled_.erase(job.ticket) > 0 || stop_;
            if (!drop) done_[job.ticket] = std::move(result);
            idle_cv_.notify_all();
        }
    }

    mutable std::mutex                       mu_;
    std::condition_variable                  cv_;
    std::condition_variable                  idle_cv_;
    std::deque<Job>                          jobs_;
    std::map<uint64_t, svc::CharacterResult> done_;
    std::set<uint64_t>                       cancelled_;
    uint64_t                                 in_flight_ticket_ = 0;
    bool                                     stop_ = false;
    uint64_t                                 next_ = 1;
    std::thread                              thread_;   // last: it starts once every other member is built
};

namespace {
std::string friend_lock_key(const std::string& id) {
    std::string out = id;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}
}  // namespace

uint64_t PlayerWorld::submit_friend_lookup(const std::string& key, bool by_name) const {
    if (!friend_lookups_) friend_lookups_ = std::make_unique<FriendLookups>();
    return friend_lookups_->submit(key, by_name, sink_);
}

bool PlayerWorld::take_friend_lookup(uint64_t ticket, svc::CharacterResult& out) const {
    return friend_lookups_ && friend_lookups_->take(ticket, out);
}

void PlayerWorld::cancel_friend_lookup(uint64_t ticket) const {
    if (friend_lookups_) friend_lookups_->cancel(ticket);
}

size_t PlayerWorld::friend_lookup_done_count() const {
    return friend_lookups_ ? friend_lookups_->done_count() : 0;
}

size_t PlayerWorld::friend_lookup_pending_count() const {
    return friend_lookups_ ? friend_lookups_->pending_count() : 0;
}

bool PlayerWorld::try_lock_offline_friend_target(const std::string& id) const {
    if (id.empty()) return false;
    return offline_friend_locks_.insert(friend_lock_key(id)).second;
}

void PlayerWorld::unlock_offline_friend_target(const std::string& id) const {
    if (id.empty()) return;
    offline_friend_locks_.erase(friend_lock_key(id));
}

PlayerWorld::~PlayerWorld() {
    if (trade_book_) trade_book_->detach_jobs();
    std::lock_guard<std::mutex> lock(trade_jobs_mu_);
    if (trade_jobs_) trade_jobs_->stop();
}

}}  // namespace aoc::worldd
