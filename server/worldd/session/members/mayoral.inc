// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/mayoral.inc: the mayor's commissions on a connection (world/mayoral_commissions.h; the code is in quest/session_mayoral.cpp)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
// ============================================================================
public:
    /// The hands sent to the mayor, the commissions bought, the reroll calls (all refused: the offer refreshes by itself), the commissions taken at the board, the lists sent when the mayoral board is opened, the calls refused and the
    /// hand-ins of a mayor's commission that were paid its mayor's reward (tests read them).
    size_t mayoral_hands_sent() const { return mayoral_hands_; }
    size_t mayoral_bought() const { return mayoral_bought_; }
    size_t mayoral_rerolls() const { return mayoral_rerolls_; }
    size_t mayoral_taken() const { return mayoral_taken_; }
    size_t mayoral_lists_sent() const { return mayoral_lists_; }
    size_t mayoral_refused() const { return mayoral_refused_; }
    size_t mayoral_paid() const { return mayoral_paid_; }

private:
    /// The click on the Town Hall's mayoral board: the node's running commissions are sent (ClientReceiveMayoralCommissions), which opens the Mayoral Commission Board window by itself: no
    /// ClientOpenCommissionBoardDialog and no CurrentCommissionBoard, which would open the normal board's window instead.
    void on_mayoral_board_interact(Connection& conn, const world::WorldActor& a, Clock::time_point now);
    /// ServerRequestMayoralCommissionHand: the node's mayor gets the hand, the commissions bought and the cooling records (ClientReceiveMayoralCommissionHand); a hand not drawn yet is
    /// drawn and kept.  A player who is no mayor gets nothing.
    void on_mayoral_hand_request(Connection& conn, Clock::time_point now);
    /// ServerPurchaseMayoralCommission(twin quest id): the price leaves the node's treasury and the commission runs, in one store call of the node.  The answers are the hand and the node's stores.
    void on_mayoral_purchase(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// ServerRerollMayoralCommissions(node): refused and logged (the client has no reroll button: the offer refreshes by itself every 24 hours, see sweep_mayoral_commissions).
    void on_mayoral_reroll(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// ServerActivateMayoralCommission(guid): the commission's twin quest is taken from the mayoral board (the same start as a normal board's card).
    void on_mayoral_activate(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void send_mayoral_hand(Connection& conn, int64_t node, Clock::time_point now);
    /// The mayor whose menu asked for the hand this session gets the new hand when the node's offer refreshed since the one it was sent.
    void push_mayoral_hand(Connection& conn, Clock::time_point now);
    protocol::repl::MayoralHandReply mayoral_hand_reply(int64_t node, Clock::time_point now);
    std::vector<protocol::repl::MayoralListEntry> mayoral_list(int64_t node, Clock::time_point now);
    void send_mayoral_list(Connection& conn, int64_t node, Clock::time_point now);
    /// Every tick: the world's sweep that ends the commissions whose time is out and refreshes the offers 24 hours after their draw (once in 5 s for the whole world), and the mayor's new hand
    /// (the window's list is sent once, by the click on the board: the client drops the call while the window is open).
    void run_mayoral(Connection& conn, Clock::time_point now);
    void sweep_mayoral_commissions();
    /// Seconds on the client's synchronized clock (the one ClientSetTime gives: bootstrap::effect_clock) of a Unix time in milliseconds.
    int64_t mayoral_sync_seconds(int64_t at_ms, Clock::time_point now);
    /// The node whose mayor this account is (0: none).
    int64_t mayoral_node() const;

    // ---- the hand-in of a commission the mayor bought: what it adds to the quest's own pay (quest/session_mayoral.cpp; the call is pay_claim's)
    struct MayoralPay {
        bool                  applies = false;      // the commission is one the node's mayor bought
        int64_t               node = 0;
        world::MayorGuid      guid;
        std::string           commission_name;
        int64_t               reputation = 0;       // node reputation, citizens of the node only
        int64_t               currency = 0;         // node currency, as much as the purse takes
        int64_t               currency_asked = 0;   // ... as the formula gave it
        svc::QuestSaveExtra   extra;                // the reputation row and the count, for the one call
        std::string           why_not;              // set when the pay cannot be made now (the hand-in is refused for the moment)
    };
    /// Works out the mayor's pay of the commission quest `q` (held, done): the node reputation row and the asked node currency (without mutating the wallet; `pay_claim` pre-validates the combined purse cap and credits the wallet).  `applies` false: no mayor bought it.
    /// false (with `why_not`): the pay cannot be made now (the node's commissions are being stored): nothing was changed.
    bool mayoral_pay_prepare(const quest::QuestInstance& q, const content::QuestRow& def, MayoralPay& pay);
    /// The base of the node currency (the ab_expr `expr`, run as the character at a quest of level `quest_level`); nullopt when the world has no reward book or the formula does not run
    /// (quest/session_quest_pay.cpp: it is the one that rolls reward tables).
    std::optional<double> mayoral_currency_base(int64_t expr, int64_t quest_level);
    /// The hand-in is stored: the character is one of the commission's hand-ins in the world's node, the reputation (and currency callout when `emit_currency`) reach the client, and the line is logged.
    void mayoral_pay_apply(Connection& conn, const MayoralPay& pay, Clock::time_point now, bool emit_currency = false);

    /// The reward a commission of the mayor's pays as its box shows it, kept by the commission's guid (or the record's, for a hand's record): the roll is made once.
    protocol::repl::RewardInstance mayoral_box(const content::QuestRow& def, const quest::Guid128& seed);
    std::map<std::string, protocol::repl::RewardInstance> mayoral_boxes_;
    int64_t                                              mayoral_hand_node_ = 0;       // the node whose hand the menu asked for this session (0: it did not)
    int64_t                                              mayoral_hand_drawn_ms_ = 0;   // ... and the draw time of the hand that was sent
    RequestBudget                                        mayoral_budget_{20, std::chrono::milliseconds(100)};   // (a menu's clicks: a purchase and its hand request, at most 10 calls a second)
    size_t                                               mayoral_hands_ = 0, mayoral_bought_ = 0, mayoral_rerolls_ = 0, mayoral_taken_ = 0, mayoral_lists_ = 0, mayoral_refused_ = 0,
                                                         mayoral_paid_ = 0, mayoral_logged_ = 0;
