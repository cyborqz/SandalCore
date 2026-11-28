// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/destiny.inc: the Destiny window's tracks, milestones and Claim button (quest/destiny.h; the code is in quest/session_quests2.cpp)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
// ============================================================================
public:
    /// The Destiny window's answers sent, and the tracks' quests the session took (tests read them).
    size_t destiny_answers_sent() const { return destiny_answers_; }
    size_t destiny_tracks_seeded() const { return destiny_seeded_; }
    /// The milestone answers sent (the window's asks and the changes it was pushed), the claims paid and the claims refused.
    size_t destiny_milestone_answers_sent() const { return destiny_milestone_answers_; }
    size_t destiny_claims_paid() const { return destiny_claims_; }
    size_t destiny_claims_refused() const { return destiny_claims_refused_; }

private:
    /// ServerGetDestinyClientData: one ClientReceiveDestinyClientData that answers each track the client names (its quest, the guid of the track's own quest instance, the tasks done and
    /// the eight, whether the track is open).  Changes nothing; the requests are budgeted.
    void on_destiny_client_data(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// Takes the own quests of the tracks the character may take now (quest::destiny_seeds): at the login and after every level gained.
    void seed_destiny(Connection& conn, Clock::time_point now);
    /// The window's answer again when what it shows changed since the client was last told (a task done raises the count: the list reads the answer, not the quest cache); only once the
    /// window has asked.
    void push_destiny(Connection& conn);
    /// The answer to a request that names `asked`, as the client is told.
    std::vector<protocol::repl::DestinyTrackReply> destiny_reply(const std::vector<int64_t>& asked) const;

    /// ServerGetDestinyTrackMilestoneRewards: one ClientReceiveDestinyTrackMilestoneRewards for the track the client names (an empty one for a quest that is no track; none for a call that does not
    /// read): a preview for each milestone with its reward table rolled to its items.  Changes nothing; the requests are budgeted.
    void on_destiny_milestones(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// ServerNCSCompleteCommission: the Claim button.  The instance guid names the quest of a milestone that is held: it is completed (its reward table is paid once, the milestone's objective is
    /// done), and the window is told.  Anything else (no such instance, a quest that is no milestone's, one that is not held, a claim that cannot be paid now) pays nothing and changes nothing.
    void on_complete_commission(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// The previews of a track's milestones, as the client is told.
    std::vector<protocol::repl::DestinyMilestonePreview> destiny_previews(const content::DestinyTrackRow& track);
    void send_destiny_milestones(Connection& conn, const content::DestinyTrackRow& track);
    /// The milestone answer again for each track the window asked for whose milestones changed (one became claimable, one was claimed): the client reads its Claim button on every answer.
    void push_destiny_milestones(Connection& conn);
    /// Whether the claim of the quest `quest` can be paid now: nothing waits for room in the reply queue, the queue has room, and the tables of its reward are in a reward book.
    bool claim_can_pay(int64_t quest);
    void refuse_claim(const char* kind, const std::string& what);
    /// Whether the quest `quest` is in the log as the quest of a Destiny milestone that waits for the Claim button: a game master's finish or fail of it is refused (no milestone counts as
    /// claimed without a payout).
    bool destiny_milestone_held(int64_t quest) const;

    static constexpr uint32_t                  kDestinyBurst = 4;   // ServerGetDestinyClientData: the window asks when it opens
    static constexpr uint32_t                  kDestinyMilestoneBurst = 8;   // ServerGetDestinyTrackMilestoneRewards: once for each of the six tracks the player looks at
    static constexpr uint32_t                  kDestinyClaimBurst = 8;       // ServerNCSCompleteCommission: one click sends a claim for each open milestone of the track (four at most), a double click twice that
    static constexpr std::chrono::milliseconds kDestinyInterval{500};

    bool          destiny_seed_pending_ = false;   // the tracks' quests are looked at on the next quest tick (set at the login and by every level gained)
    RequestBudget destiny_budget_{kDestinyBurst, kDestinyInterval};
    size_t        destiny_answers_ = 0, destiny_refused_ = 0, destiny_seeded_ = 0, destiny_logged_ = 0;
    std::vector<int64_t>                           destiny_asked_;   // the tracks the window asked for last (empty: it has not asked)
    std::vector<protocol::repl::DestinyTrackReply> destiny_told_;    // what the client was last told of them
    RequestBudget destiny_milestone_budget_{kDestinyMilestoneBurst, kDestinyInterval};
    RequestBudget destiny_claim_budget_{kDestinyClaimBurst, kDestinyInterval};
    size_t        destiny_milestone_answers_ = 0, destiny_claims_ = 0, destiny_claims_refused_ = 0;
    /// The tracks (by their _02_Root quest) the window asked the milestones of, and for each what the client was last told of its milestones: one byte for a milestone, 1 held and 2 claimed.
    std::map<int64_t, std::vector<uint8_t>> destiny_milestones_told_;
