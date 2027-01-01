// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Node citizenship: contributed by MrJambix in #19.
// ============================================================================
//  session/members/citizenship.inc: the members of PlayerSession for node citizenship (session/player_citizenship.cpp, world/citizenship.h)
//  (included at the end of the class by session/members_registered.inc)
// ============================================================================
private:
    /// What the Node Administrator offered last: the join dialog or the renounce warning, for that NPC's node.  The application must name that node.
    struct CitizenshipOffer {
        uint64_t          npc = 0;      // the NPC (actor id)
        int64_t           node = 0;     // its node
        int64_t           vendor = 0;   // the shop of the tax receipts the dialog's purchase button opens
        int32_t           cost = 0;     // the Tax Receipts the dialog asked for
        bool              join = true;  // the join dialog (false: the renounce warning)
        Clock::time_point at{};
    };
    /// How long the offer stands (modelled: the client keeps its dialog open as long as the player likes; the server takes an answer within this).
    static constexpr std::chrono::minutes kCitizenshipOfferFor{10};
    /// The Node Administrator's line (dialogue AddNodeCitizenship or RemoveNodeCitizenship): ClientShowAddNodeCitizenshipDialog or ClientShowCitizenshipRenouncementWarning,
    /// or ClientCitizenshipApplicationRejection when the player cannot join that node.
    void open_citizenship_dialog(Connection& conn, const world::WorldActor& npc, bool join, int64_t vendor, Clock::time_point now);
    /// The NPC of the standing join offer whose shop is `vendor` and who is within reach (the dialog's purchase button, ServerOpenVendor, after the conversation ended); null for none.
    const world::WorldActor* citizenship_offer_npc(int64_t vendor, Clock::time_point now) const;
    void on_citizenship_application(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_citizenship_renounce(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_citizenship_dues(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    /// ClientPopulateCitizenshipData: the window's data for the account's citizenship now.
    void send_citizenship_window(Connection& conn);
    /// ServerSetEssentialCitizenshipWindowData: counted (the RPC table's entry answers it, with the connection).
    void on_citizenship_window_request();
    size_t citizenship_requests_ = 0;
    repl::CitizenshipWindowData citizenship_window(int64_t now_ms) const;
    /// What a citizenship that the store took gives the session: its own copy, OwnerInfo (CitizenNodeGuid, CharactersNodeData) and a progress save (the world's copy and the node's
    /// citizens are the world's: PlayerWorld::apply_coupled_effect).
    void take_citizenship(Connection& conn, const svc::Citizenship& c, const char* why);
    /// One reliable call of the controller with `params` set by `fill` (false: it does not build, nothing goes out).
    void send_citizenship_call(Connection& conn, const char* rpc, std::function<bool(const protocol::schema::RpcSchema&, repl::RpcParams&)> fill);
    /// Takes `cost` Tax Receipts (the TaxVoucher items) out of the bags (the bags as they were, and false with `why`, when they hold fewer, or the data has no such currency); `paid`
    /// is what the client is told of it once the store has the action.
    bool take_tax_receipts(int32_t cost, items::Outcome& paid, std::string& why);
    /// The whole bags and `c` in one call of the character service; false with `why` (nothing stored) when a mail claim or a listing's save is writing the bags, or the call did not
    /// store both.  A world with no character service stores nothing and says true.
    bool store_bags_and_citizenship(const svc::Citizenship& c, std::string& why);
    /// The account's dues now (world/citizenship.h): what one period costs at `now_ms`, with the late part once overdue; `factors` and `rank` (when given) get what
    /// it was made of.
    int32_t citizenship_dues(int64_t now_ms, world::CitizenshipRules::DuesFactors* factors = nullptr, int* rank = nullptr) const;
    /// The citizenship node's next dues date after `now_ms` (its schedule; a node with none yet: from the account's join, or now).
    int64_t node_dues_date(int64_t now_ms) const;
    /// Starts `node`'s dues schedule at `at_ms` if it has none (the store keeps it).
    void    start_dues_schedule(int64_t node, int64_t at_ms);
    /// Whether the dues for the node's coming date are paid (then the window shows them paid and a payment is refused).
    bool    dues_paid_ahead(int64_t now_ms) const;
    /// The highest level among the account's characters (HighestCharacterLevelOnAccount: the dues' level impact).
    int     account_highest_level() const;
    /// Every few seconds: the account's citizenship as another session of it changed it (adopted, not saved again), and a citizenship whose dues stayed unpaid too long lapses.
    void run_citizenship(Connection& conn);
    // ---- stage 2: mayors
    /// This character as the elections know a citizen, a candidate or a voter (the account, the character, its name).
    world::ElectionPerson election_person() const;
    /// The account's primary character as the elections' citizen.
    world::ElectionPerson citizen_person() const;
    world::ElectionPerson citizen_person(const svc::Citizenship& c) const;
    /// The client is told the Tax Receipts left the bags (once the store has the action that took them).
    void send_tax_receipt_events(Connection& conn, int32_t cost, const items::Outcome& paid);
    /// The Sheriff's "stand for mayor" line (dialogue AddNodeMayorCandidate) and ServerAddNodeMayorCandidate: the character stands in its citizenship's node.
    void stand_for_mayor(Connection& conn, const char* by);
    void on_mayor_candidate(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_mayor_ranked_vote(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_mayor_named_vote(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_mayor_message(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_mayor_citizens(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    /// The elections' news for this session: OwnerInfo.MayorNode, the results of its node's election (ClientFinishMayorVote).
    void run_elections(Connection& conn, int64_t now_ms);
    /// ServerGMSetElectionStateAndDuration (the client's game master console; answered only with --gm-commands): the named node's election (NodeName empty: the node the
    /// player stands in) enters ElectionState for DurationInSeconds (0: the phase's own length).
    void on_gm_set_election(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    /// The node's election enters `state` (see on_gm_set_election).  What was done, or why nothing was.
    std::string gm_set_election(Connection& conn, const std::string& node_name, int state, int64_t duration_secs);
    /// The node at the NPC's place: its guid and level (0 and -1 for none).
    std::pair<int64_t, int> citizenship_node_at(double x, double y) const;
    svc::Citizenship                citizenship_;
    int64_t                         account_id_ = 0;   // the character's account: citizenship is the account's
    bool                           citizenship_changed_ = false;   // this session changed it: every progress save carries it
    uint64_t                        node_maps_election_version_ = 0;   // the elections' version the GameState's node maps were last brought to
    std::optional<CitizenshipOffer> citizenship_offer_;
    RequestBudget                   citizenship_budget_{kVendorBurst, kVendorInterval};
    size_t                          citizenship_log_ = 0;
    int64_t                         citizenship_checked_ms_ = 0;   // run_citizenship's last look
    uint64_t                        election_seen_version_ = 0;    // the elections' version run_elections last looked at
    int                             election_seen_state_ = -1;     // the state of the citizenship node's election then (-1: none)
    size_t                          election_seen_candidates_ = 0; // its candidates then (a change sends the window again)
    uint32_t                        election_windows_pushed_ = 0;  // windows sent for a phase or candidates change
    int64_t                         mayor_node_ = 0;               // OwnerInfo.MayorNode as last set
    uint32_t                        mayor_candidacies_ = 0, mayor_votes_ = 0, mayor_results_seen_ = 0;
    uint32_t citizenship_lapses_ = 0, citizenship_adopted_ = 0;
    uint32_t citizenship_joins_ = 0, citizenship_renounces_ = 0, citizenship_dues_paid_ = 0, citizenship_refused_ = 0, citizenship_windows_ = 0, citizenship_dialogs_ = 0;
    // ---- a game master's (session/player_citizenship_gm.cpp; the client's console, answered only for a game master: gm_rpc_admitted)
    void on_gm_set_mayor(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_set_mayor_candidate(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_set_mayor_message(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_add_node_citizen(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_remove_node_citizen(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_set_dues_due(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_end_renounce_cooldown(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_check_citizenship(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_citizenship_dues_switch(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now, bool off);
    void on_gm_mayor_vote_data(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_gm_ranked_vote(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    /// The node a game master's call names (a record or display name, any case; empty: the node the player stands in); 0 with `why` for none.
    int64_t gm_node_named(const std::string& name, std::string& why) const;
    /// The mayor's tools refuse a player who is no mayor: ClientShowMustBeMayorCallout.
    void send_must_be_mayor(Connection& conn);
    /// The nodes' records are not read yet (the node state service has not answered since worldd started: PlayerWorld::node_records_off): tells the player so with a callout (at most
    /// one every 3 s) and says true.  The node's calls that need the elections call this first and refuse.
    bool node_records_off(Connection& conn, Clock::time_point now);
    Clock::time_point               node_records_said_{};
    uint32_t                        node_records_refused_ = 0;
    // ---- a change of a node that only changes the node (session/player_node_state.cpp): the store call is the writer's thread's
    /// What node_job came to: the rules refused it (nothing changed); it was refused at once with a callout (a change of this player's or of another's is being stored, or the circuit is
    /// open); it was queued (the player is answered when the store has answered); or it changed nothing to store (or the world keeps no store) and was done at once.
    enum class NodeJob : uint8_t { Refused, Blocked, Queued, Done };
    /// Runs `mutate` (the rules, as they were) on a COPY of `node` held in a scratch Elections; true: the rules took it.  The changed parts go to the writer's thread; `done` runs on this
    /// thread when the store has taken them and the world applied them (it sends the player what the change brought).  A store that did not take them leaves the node as it was and
    /// the player gets a callout.  The node is leased until then.
    /// `failed` (optional) runs on this thread after the callout when the change did not happen (refused at once, not stored, or stale): the client's window that waits for an answer is
    /// sent what it shows again.
    ///
    /// An action that also holds this player's bags, his citizenship, the node's treasury or his reputation passes a `plan` (step 4): the bags are changed in memory before the call
    /// (what left them is held), and ONE call of the character service stores the bags and the node's side together.  `plan` says which parts the call has; when the action does not
    /// happen (refused at once, the store did not take it, or the node changed) the bags and the purse go back exactly as they were (items/bag_delta.h) before `failed` runs.
    /// A node of 0 has no node part.  `done` runs when the store has everything.
    struct CoupledPlan {
        bool                            write_bags = false;     // the bags are part of the call (plan_snapshot sets it, with what they were before the action)
        std::vector<svc::InventoryItem> items_before;
        std::vector<svc::WalletEntry>   wallet_before;
        bool                            set_citizenship = false;
        svc::Citizenship                citizenship;
        world::ElectionPerson           person;                 // the account as a citizen of citizenship.node_guid
        int64_t                         treasury_node = 0, treasury_delta = 0;
        bool                            set_reputation = false;
        svc::NodeReputation             reputation;
        int64_t                         xp = 0;                 // Adventuring experience the action grants, already multiplied by the XP buff (earned_xp) when the action was planned: the level and the total after it go in the same call, and the session takes it when the store has it
        bool                            progress_sent = false;  // the call carries the level and the experience (set when it is submitted): the session's progress saves wait for its answer
        bool                            quiet = false;          // no callout when it does not happen (the lapse asks again by itself)
        std::string                     kind = "action";        // a few letters of the action key
        std::vector<svc::InventoryItem> sent_items;             // set when it is submitted
        std::vector<svc::WalletEntry>   sent_wallet;
        items::BagDelta                 delta;                  // what the action itself did to the bags and the purse: items_before to sent_items (set with `submitted`)
        bool                            submitted = false;      // the call was submitted with the bags: `delta` is the action's own, and it is what an answer that refuses the call undoes
        /// The call writes something a progress save writes too (the level and the experience, the account's citizenship, a reputation row): the session's progress saves wait for its answer.
        bool writes_progress() const { return progress_sent || set_citizenship || set_reputation; }
    };
    NodeJob node_job(Connection& conn, Clock::time_point now, int64_t node, const std::function<bool(world::Elections&)>& mutate, std::function<void(Connection&)> done,
                     std::function<void(Connection&)> failed = {}, std::shared_ptr<CoupledPlan> plan = nullptr);
    /// Notes the bags and the purse as they are, for a plan whose action is about to change them.
    void plan_snapshot(CoupledPlan& plan) const;
    /// Gives back what an action that did not happen took from the bags and the purse (and takes out what it put in): the action's OWN delta, and nothing the player gained, spent or used
    /// since.  After the submit that is `plan->delta` (the call's own; the player's bags move on while the call is out); before it (node_job's early refusals and a failed save of a
    /// world with no node store, all in the tick the action took its units in) nothing else changed the bags, so it is the difference between items_before and the bags as they are.
    void undo_plan(const std::shared_ptr<CoupledPlan>& plan);
    /// The account's citizenship becomes `c` (an empty one ends it), as ONE call of the character service with whatever `plan` holds; the node's citizens, the mayor's office and the
    /// dues schedule change with it.  When the store has it the session takes it over (the client is told, the progress carries it) and `done` runs.
    NodeJob set_citizenship(Connection& conn, Clock::time_point now, const svc::Citizenship& c, const char* why, std::shared_ptr<CoupledPlan> plan = nullptr,
                            std::function<void(Connection&)> done = {}, std::function<void(Connection&)> failed = {});
    /// A bag save waits while an action's save is in flight (the market's way): true when it was held.
    bool coupled_hold_bag_save(const char* why);
    /// The same for a progress save while an action's save that carries the level and the experience is in flight: true when it was held (progress_changed_ stays set).  A save made
    /// now would hold the experience as it was and could land after the action's, so the progress is handed over when the answer is in (run_node_answers), or by the world when the
    /// session ended (node_end).
    bool coupled_hold_progress_save(const char* why);
    /// The same for a change of the node's treasury by `delta` (AddTreasury).
    NodeJob node_treasury_job(Connection& conn, Clock::time_point now, int64_t node, int64_t delta, std::function<void(Connection&)> done, std::function<void(Connection&)> failed = {});
    NodeJob node_submitted(Connection& conn, Clock::time_point now, const PlayerWorld::NodeSubmit& sub, std::function<void(Connection&)> done, std::function<void(Connection&)> failed,
                           std::shared_ptr<CoupledPlan> plan);
    /// Every tick: takes the answer of this player's change in flight.
    void run_node_answers(Connection& conn);
    /// The session ends: its change in flight is left to the world (it is applied there and its answer dropped).
    void node_end();
    uint64_t                         node_ticket_ = 0;   // this player's change in flight (0: none)
    std::function<void(Connection&)> node_done_, node_failed_;
    std::shared_ptr<CoupledPlan>     node_plan_;         // the plan of the change in flight, when it holds the bags or the citizenship
    uint64_t                         coupled_seq_ = 0;   // makes the action keys of one session differ
    /// A node action that writes this character's bags is out (its call was made from the bags as they were when it was submitted): the Marketplace and the mail refuse or hold a write of
    /// the same bags until its answer is in.
    bool node_bags_in_flight() const { return node_ticket_ != 0 && node_plan_ && node_plan_->write_bags; }
    bool                             coupled_bag_held_ = false;
    bool                             coupled_progress_held_ = false;
    uint32_t                         node_jobs_refused_ = 0;
public:
    uint32_t node_jobs_refused() const { return node_jobs_refused_; }
    bool     node_job_in_flight() const { return node_ticket_ != 0; }
public:
    uint32_t node_records_refused() const { return node_records_refused_; }
    /// A game master makes this account a citizen of `node` (ServerGMAddNodeCitizen): no cost, no level asked, the dues due a period on.  What was done.
    std::string gm_join_citizenship(Connection& conn, int64_t node, const std::string& by);
    /// A game master ends this account's citizenship (ServerGMRemoveNodeCitizen), with no renounce cooldown.  What was done.
    std::string gm_leave_citizenship(Connection& conn, const std::string& by);
    /// What gm_set_mayor came to.  Not `ok`: refused, nothing was changed, `refusal` says why (`not_found`: the node is no node of this world).  `ok` and not `pending`: done, `text` says
    /// what.  `ok` and `pending`: the node state service has the change, and `when_done` is called, once, when it has stored it or has not.
    struct GmMayorResult {
        bool        ok = false;
        bool        not_found = false;
        bool        pending = false;
        std::string refusal;
        std::string text;
    };
    /// The answer of a queued gm_set_mayor: whether the change was made, and one line saying what came of it.  It is called on the network thread, once; a session that ends with the
    /// change still out answers it (false) when its callbacks are dropped, so a caller that waits for it never waits for ever.
    using GmMayorDone = std::function<void(bool ok, const std::string& what)>;
    /// The body of ServerGMSetMayor (the client's console) and of the admin API's set-mayor: the citizen of the node `node_name` that is called `who` becomes its mayor, as an election's result
    /// makes one (`who` empty: the node has no mayor), as a change of the node that THIS session runs (node_job): the node state service stores it before the world has it, and
    /// run_elections tells this session's client its MayorNode.  The caller has seen to who may ask (gm_rpc_admitted for the console; the admin service's own token for the admin API).
    GmMayorResult gm_set_mayor(Connection& conn, Clock::time_point now, const std::string& node_name, const std::string& who, const std::string& by, GmMayorDone when_done = {});
    /// The account's citizenship as a game master reads it (ServerGMCheckCitizenshipStatus).
    std::string citizenship_status_text() const;
    const svc::Citizenship& citizenship() const { return citizenship_; }
    size_t   citizenship_requests() const { return citizenship_requests_; }   // the window's requests (ServerSetEssentialCitizenshipWindowData)
    uint32_t citizenship_joins() const { return citizenship_joins_; }
    uint32_t citizenship_renounces() const { return citizenship_renounces_; }
    uint32_t citizenship_dues_paid() const { return citizenship_dues_paid_; }
    uint32_t citizenship_refused() const { return citizenship_refused_; }
    uint32_t citizenship_windows() const { return citizenship_windows_; }
    uint32_t citizenship_dialogs() const { return citizenship_dialogs_; }
    uint32_t citizenship_lapses() const { return citizenship_lapses_; }
    uint32_t citizenship_adopted() const { return citizenship_adopted_; }
    uint32_t mayor_candidacies() const { return mayor_candidacies_; }
    uint32_t mayor_votes() const { return mayor_votes_; }
    uint32_t mayor_results_seen() const { return mayor_results_seen_; }
    uint32_t election_windows_pushed() const { return election_windows_pushed_; }
    int64_t  mayor_node() const { return mayor_node_; }
    /// A test: the game master's election change, past the --gm-commands gate.
    std::string gm_set_election_for_test(Connection& conn, const std::string& node_name, int state, int64_t duration_secs) {
        return gm_set_election(conn, node_name, state, duration_secs);
    }
    /// A test: run_citizenship now (not waiting for its few seconds).
    void run_citizenship_for_test(Connection& conn) { citizenship_checked_ms_ = 0; run_citizenship(conn); }
    /// A test: the elections as a new login first looks at them (the mayor's message comes again).
    void relogin_elections_for_test() {
        election_seen_version_ = 0;
        election_seen_state_ = -1;
    }
    /// The node of the standing offer (0: none).
    int64_t citizenship_offer_node() const { return citizenship_offer_ ? citizenship_offer_->node : 0; }
    /// A test: the Node Administrator's line for `npc`, as the conversation runs it.
    void open_citizenship_dialog_for_test(Connection& conn, const world::WorldActor& npc, bool join, int64_t vendor, Clock::time_point now) {
        open_citizenship_dialog(conn, npc, join, vendor, now);
    }
    /// A test: the account's citizenship as the join read it.
    void set_citizenship_for_test(const svc::Citizenship& c) { citizenship_ = c; }
    /// A test: the player earned `amount` Adventuring experience (a kill, a craft): the session's progress changed and was handed over.
    void earn_xp_for_test(Connection& conn, int64_t amount, Clock::time_point now) { grant_adventuring_xp(conn, amount, now, "a test"); }
    /// A test: the player earned `delta` reputation with `node` earlier in the session (its list changed and was handed over with the progress).
    void earn_reputation_for_test(Connection& conn, int64_t node, double delta) { give_node_reputation(conn, node, delta, "a test"); }
    /// A test: the player uses up `count` of the item `record` from the bags (a sale, a craft, a consumable) while an action's call is out.
    bool use_up_for_test(int64_t record, int64_t count) {
        const items::Outcome taken = inventory_.take(record, count);
        if (taken.ok) inventory_dirty_ = inventory_changed_ = true;
        return taken.ok;
    }
    /// A test: `copper` of the purse is paid into `node`'s treasury in ONE call that writes the bags (as a shop's tax does); true when the call was submitted, false when it was refused
    /// (the purse is then as it was).
    bool pay_tax_for_test(Connection& conn, int64_t node, int64_t copper, Clock::time_point now) {
        const auto plan = std::make_shared<CoupledPlan>();
        plan->kind = "test";
        plan_snapshot(*plan);
        if (!wallet_.pay(copper)) return false;
        inventory_dirty_ = inventory_changed_ = true;
        plan->treasury_node = node;
        plan->treasury_delta = copper;
        return node_job(conn, now, 0, nullptr, nullptr, nullptr, plan) == NodeJob::Queued;
    }
    /// A test: `copper` of the purse is paid and the account's citizenship becomes `c` in one step that writes the bags (as a join's dues do), in a world with no node state service: the
    /// saver's own call.  True when it was done, false when it was refused (the purse and the citizenship are then as they were).
    bool pay_dues_for_test(Connection& conn, const svc::Citizenship& c, int64_t copper, Clock::time_point now) {
        const auto plan = std::make_shared<CoupledPlan>();
        plan->kind = "test";
        plan_snapshot(*plan);
        if (!wallet_.pay(copper)) return false;
        inventory_dirty_ = inventory_changed_ = true;
        return set_citizenship(conn, now, c, "a test", plan) == NodeJob::Done;
    }
private:
