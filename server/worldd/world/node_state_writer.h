// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/node_state_writer.h  (the nodes' state in Postgres: the thread that talks to the node state service)
//
//  The world's tick and its players change the nodes in memory (world/elections.h) and never call the node state service: this class is where every call is made.  ONE worker
//  thread, copies of the data (the market's and the mail's pattern), and no lock held across a call.
//
//    saving   submit() takes a node's whole state and the parts of it that changed (svc::NodeParts) and returns at once.  Several changes of one node that wait together become
//             one call (the latest state, the parts added up).  The worker saves a node at the version it last knew (the load's, or the answer to its own last save), asks again
//             after a growing pause (1 s, 2 s ... 30 s) while the service does not answer, and drops a save the service refuses (the node's rules: it is logged, and asking again
//             would never help).  A node that is not in the store yet is made (version 0, every part).
//    stale    a save made from an old version means another world server changed the node: the worker drops the save, reads the node again and hands the node it read to
//             take_refreshed(), which the world's thread applies (its own change to that node is gone, and said so in the log).
//    loading  request_load() asks for every node, until the service answers (every 5 s).  load_nodes_once() is one such attempt, also made by the world at its start: it
//             imports the nodes of an old file into a database that holds none, and reads them back.  The world's nodes' features stay off until a load answered.
//    actions  a PLAYER's change of a node (step 3 of the nodes in Postgres) is a job of its own: submit_action() queues it, the worker makes the one call (SaveNode from the version
//             it knows, or AddTreasury) with no retry, and the result (stored, refused or failed, or stale with the node read again) waits in take_action_results() for the world's
//             thread to apply.  An action goes after the node's own waiting save (it was queued first), and actions_open() says whether a character has one queued, running, waiting for
//             its next try or not yet taken by the world: the log-in barrier (PlayerWorld::character_writes_pending) waits for that.
//             An action that holds the player's bags (kind Coupled) is asked again with the same action key until the service gives a clear answer, but never on the worker's time: an
//             answer that is no answer puts the action back with a pause (the saves' way), the worker serves everything else meanwhile, and unanswered() counts the tries at once so
//             that the world's circuit opens while they go on.  The saver's own writes of the character are claimed before the first try (set_claim_hook).
//    flush    flush() waits until everything queued is saved or the time is up and says which; the destructor stops the worker (it finishes the call it is in: the service's own
//             deadline bounds it) and logs what it left.
//    vassals  the vassal tax (world/vassal_tax.h) is one call of its own: submit_vassal_tax() queues it (one at a time), the worker saves the waiting saves of the nodes it names, makes
//             the call, and keeps what the answer says of each vassal's due time (vassal_tax_wanted() reads it) and of the nodes' new versions; the answer waits in take_vassal_tax()
//             for the world's thread, which applies it to the nodes it leased for the call.  A call that comes to nothing (the service does not answer, or a waiting save of one of its nodes is
//             refused as stale, which puts the call off) is asked for again at the next tick the first time; each miss after it in a row waits longer (retry_first, doubling, up to retry_max),
//             and a call that is made ends the run.
// ============================================================================
#pragma once

#include "svc/node_state.h"
#include "world/vassal_tax.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace aoc::worldd::world {

/// The nodes of an old elections file, as the service's form, for a database that holds no node (empty: none to import).  Called on whichever thread loads.
using NodeImportSource = std::function<std::vector<svc::NodeState>()>;
/// Called after a successful import with how many nodes it wrote.
using NodeImported = std::function<void(size_t count)>;

/// One attempt to read every node: load; when the database holds none and `source` gives some, import them (one transaction) and load again.  Ok with the nodes, or the
/// first call that failed.  An import another world server won (the database holds nodes by then) is not a failure: the nodes are read.
svc::NodeLoadResult load_nodes_once(svc::NodeStateApi& api, const NodeImportSource& source, const NodeImported& imported);

class NodeStateWriter {
public:
    struct Config {
        std::chrono::milliseconds retry_first{1000};   // the pause before the second try of a save; it doubles
        std::chrono::milliseconds retry_max{30000};
        std::chrono::milliseconds load_every{5000};    // the pause between the reads of a load that failed
        std::chrono::milliseconds flush_pause{200};    // a flush asks again this often
        int                       breaker_failures = 3;                  // the world's circuit breaker: this many player saves in a row that the service did not take open it
        std::chrono::milliseconds breaker_open{5000};                    // ... for this long (a player's node action is refused at once; the next one after is the probe)
        VassalTaxSetup            vassal_tax;                            // the vassal tax: the service to call, the share and the period (no service: the tax is off)
    };

    /// One player's change of a node: a save of `parts` of `state` (kind Save), a delta of the treasury (kind Treasury), or an action that also holds the character's bags and/or
    /// the account's citizenship (kind Coupled: ONE call, `coupled`, made again with the same action key until the service gives a clear answer; the node of the call is `node`
    /// with `state` and `parts`, whose expected version the worker fills in).
    struct ActionJob {
        enum Kind : uint8_t { Save, Treasury, Coupled } kind = Save;
        uint64_t       ticket = 0;
        int64_t        node = 0;
        std::string    character_id;
        svc::NodeState state;      // Save, Coupled: the node after the change
        uint32_t       parts = 0;  // Save, Coupled: the parts it changed
        int64_t        delta = 0;  // Treasury
        svc::NodeCoupledRequest coupled;   // Coupled
        // what the worker keeps of a Coupled action between its tries
        bool           prepared = false;   // the request has its node, version, parts and state, and the saver's writes were claimed: every try is the same request
        int            attempts = 0;       // tries the service did not answer
        std::chrono::steady_clock::time_point due{};   // the next try
    };
    struct ActionResult {
        uint64_t        ticket = 0;
        int64_t         node = 0;
        std::string     character_id;
        svc::CallStatus status = svc::CallStatus::Failed;
        std::string     reason;
        bool            stale = false;               // the node was at another version: nothing was written, and `fresh` is the node as the store has it (empty: it could not be read)
        int64_t         new_version = 0, treasury = 0;
        std::optional<svc::NodeState> fresh;
        bool            duplicate = false;           // Coupled: the action key was used before (an earlier try committed): the answer is an Ok that wrote nothing now
        std::vector<std::pair<int64_t, int64_t>> coupled_versions;   // Coupled: every node the call named, with the version it has now
        int             transport_failures = 0;      // calls the service did not answer (unreachable, deadline, internal): what the world's circuit counts; a refusal, a missing node and a stale answer are not
    };

    explicit NodeStateWriter(svc::NodeStateApi& api, Config config = {});
    ~NodeStateWriter();
    NodeStateWriter(const NodeStateWriter&) = delete;
    NodeStateWriter& operator=(const NodeStateWriter&) = delete;

    /// The version the store has of a node (what a load read, or what a refresh read): the next save of it is made from this.  A node not told is made.
    void set_version(int64_t node, int64_t version);

    /// Queues `state` (every part) with the parts that changed.  Never blocks on the network.
    void submit(svc::NodeState state, uint32_t parts);

    /// Reads every node until the service answers (see load_nodes_once); take_loaded() gives the answer once.
    void request_load(NodeImportSource source, NodeImported imported);
    std::optional<svc::NodeLoadResult> take_loaded();

    /// The nodes another world server changed under a save (a stale answer), as they are in the store now: the world's thread takes them and makes them the nodes it has.
    std::vector<svc::NodeState> take_refreshed();

    /// Called on the worker's thread before the first try of a Coupled action that writes the character's bags or progress: the saver's own writes of the character must not land after
    /// the action's (`bags`: his bags; `progress`: his level, experience, citizenship or reputation).  False: the action is not made (the saver is stopping).
    using ClaimHook = std::function<bool(const std::string& character_id, bool bags, bool progress)>;
    void set_claim_hook(ClaimHook hook);

    /// How many tries of Coupled actions the service did not answer, over the actions that are asked again now (each action's own count goes at its clear answer): the world's circuit
    /// reads it from any thread and refuses a player's change of a node at once while it is at the breaker's number.
    int unanswered() const { return unanswered_.load(); }

    /// Queues a player's change; never blocks on the network.  The result comes from take_action_results().
    void submit_action(ActionJob job);
    std::vector<ActionResult> take_action_results();
    /// Whether the character has an action queued, running, or answered and not yet taken by take_action_results() (safe to ask from any thread: the log-in's).
    bool actions_open(const std::string& character_id) const;

    /// What the writer's thread made of the vassal tax's call, for the world's thread: the answer, the nodes the world leased for the call and the clock the call was made with.
    struct VassalTaxOutcome {
        svc::VassalTaxResult result;       // not Ok: nothing was paid (the call was not answered, or an earlier save of one of the nodes is not stored yet)
        std::vector<int64_t> nodes;        // the nodes the world leased: every node of the call that has a lord, and the lords
        int64_t              now_ms = 0;
    };
    /// The vassal tax is set up (a service, a share and a period).
    bool vassal_tax_on() const { return config_.vassal_tax.on(); }
    /// Whether a call is worth making at `now_ms` with `links` (vassal_links of the registry): none is out or waiting to be taken, and a link has no due time known, has another lord
    /// than the one the due time was made for, or has a due time that has passed, or a node that has no lord has a due time known (its row is to go).  Reads what the answers said.
    bool vassal_tax_wanted(const std::vector<svc::VassalLink>& links, int64_t now_ms) const;
    /// Queues the call for the worker (the setup's share and period).  False when one is out or its answer is not taken yet.  Never blocks on the network.
    bool submit_vassal_tax(std::vector<svc::VassalLink> links, int64_t now_ms);
    /// A game master's switch (the client's ServerGMForceVassalTaxDueDateNow): the next call that is made takes every vassal's due time as passed, so each pays at the next node tick, through the
    /// same one-transaction payment.  The switch is spent by the call that is made with it (a call that is not answered leaves it on); until then vassal_tax_wanted() says a call is worth making.
    void force_vassal_tax_due();
    /// The answer of the call, once, for the world's thread.
    std::optional<VassalTaxOutcome> take_vassal_tax();
    /// A call is queued, running, or answered and not taken.
    bool vassal_tax_open() const;

    /// Waits until nothing is queued and no call runs, at most `max_wait` (saves that wait for a retry go at once meanwhile); true when it did.
    bool flush(std::chrono::milliseconds max_wait);

    /// The nodes with a save waiting (or running), and what their parts are, for the log.
    std::vector<std::pair<int64_t, uint32_t>> pending_nodes() const;
    size_t pending() const;
    size_t saved() const { return saved_; }       // saves the service took
    size_t retried() const { return retried_; }   // saves it did not answer (asked again)
    size_t refused() const { return refused_; }   // saves it refused (dropped)
    size_t stale() const { return stale_; }       // saves that found the node changed by another world server
    size_t loads_failed() const { return loads_failed_; }

private:
    struct Job {
        svc::NodeState state;
        uint32_t       parts = 0;
        int            attempts = 0;
        bool           refresh = false;   // stale: read the node again instead of saving
        std::chrono::steady_clock::time_point due{};
    };

    void run();
    /// The job to do now (removed from the queue; true), or none: `wake` gets the time the first of the others is due (max when none).  Called with the lock held.
    bool take_due(std::chrono::steady_clock::time_point now, Job& out, std::chrono::steady_clock::time_point& wake);
    /// The action waiting for its next try whose pause is over (removed from the list; true), or none: `wake` gets the time the first of the others is due.  Called with the lock held.
    bool take_due_retry(std::chrono::steady_clock::time_point now, ActionJob& out, std::chrono::steady_clock::time_point& wake);
    /// Does one waiting save (called with the lock held: it unlocks around the call).
    void save_waiting(std::unique_lock<std::mutex>& lock, Job job);
    /// Does one player's action: the node's own waiting save first, then the one call.  Called with the lock held.
    void run_action(std::unique_lock<std::mutex>& lock, ActionJob job);
    /// Does the queued vassal tax call: the waiting saves of the nodes it names first, then the one call.  Called with the lock held.
    void run_vassal_tax(std::unique_lock<std::mutex>& lock);
    std::chrono::milliseconds backoff(int attempts) const;

    svc::NodeStateApi&       api_;
    const Config             config_;
    mutable std::mutex       mu_;
    std::condition_variable  cv_;       // the worker waits here: work, a due time, or stop
    std::condition_variable  idle_cv_;  // flush waits here
    std::map<int64_t, Job>   jobs_;     // the node's waiting save
    std::deque<int64_t>      order_;    // the nodes in jobs_, oldest first
    std::map<int64_t, int64_t> versions_;
    std::vector<svc::NodeState> refreshed_;
    std::deque<ActionJob>    actions_;           // the players' changes, oldest first
    std::deque<ActionJob>    retrying_;          // Coupled actions the service did not answer, each with the time of its next try
    std::atomic<int>         unanswered_{0};
    ClaimHook                claim_hook_;
    std::vector<ActionResult> action_results_;
    std::string              running_action_character_;   // the character whose action runs now ("" : none)
    // the vassal tax
    std::optional<svc::VassalTaxRequest> tax_job_;         // the call that waits for the worker
    bool                     tax_running_ = false;         // the worker is making it
    std::optional<VassalTaxOutcome> tax_outcome_;          // its answer, not taken yet
    std::map<int64_t, std::pair<int64_t, int64_t>> tax_dues_;   // by vassal: its lord and its next due time, as the last answer said
    bool                     tax_forced_ = false;          // a game master asked for every due time to be taken as passed: the next queued call carries it
    std::atomic<size_t>      tax_failures_{0};             // calls the service did not answer
    int                      tax_misses_ = 0;              // calls in a row that came to nothing (not answered, or put off by a node's own waiting save): the pause that follows grows with the run
    std::chrono::steady_clock::time_point tax_next_try_{};   // no call is asked for before this (nothing: ask at the next tick)
    bool                     running_ = false;   // a call of the worker is in flight
    int64_t                  running_node_ = 0;
    uint32_t                 running_parts_ = 0;
    bool                     flushing_ = false;
    bool                     stop_ = false;
    // the load
    bool                     load_requested_ = false;
    std::chrono::steady_clock::time_point load_due_{};
    NodeImportSource         import_source_;
    NodeImported             imported_;
    std::optional<svc::NodeLoadResult> loaded_;
    std::atomic<size_t>      saved_{0}, retried_{0}, refused_{0}, stale_{0}, loads_failed_{0};
    std::thread              thread_;   // last: it starts once every other member is built
};

}  // namespace aoc::worldd::world
