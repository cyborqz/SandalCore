// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/commissions.inc: the commission boards' window and the taking of a commission (quest/commission_boards.h; the code is in quest/session_commissions.cpp)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
// ============================================================================
public:
    /// The boards the player opened, the lists pushed to its open window after that (a refresh, a quest done), the commissions taken and the accepts refused (tests read them).
    size_t commission_boards_opened() const { return board_opens_; }
    size_t commission_boards_pushed() const { return board_pushes_; }
    size_t commissions_taken() const { return board_taken_; }
    size_t commissions_refused() const { return board_refused_; }
    /// The board actor (its registry id) whose list the player's CurrentCommissionBoard holds now; 0: none.
    uint64_t commission_board_open() const { return board_open_; }

    /// How far from a board actor a player may be to open it and to take one of its commissions: the interactable's own reach (InteractRadius 360 cm) and the margin a step or a lag takes (300 cm).
    static constexpr double                    kBoardReachCm = 660.0;

private:
    /// The click on a board actor (ServerInteractWithInteractableComponent on its component): the player's CurrentCommissionBoard is set to the board's list and ClientOpenCommissionBoardDialog is
    /// sent, in that order.  Out of reach, an actor the client does not have, or a board the world does not hold: nothing is sent.
    void on_board_interact(Connection& conn, const world::WorldActor& a, Clock::time_point now);
    /// ServerNCSBoardAcceptCommission: a card of a board's current draw within reach, whose twin quest the player may take, starts that quest (its item carries the card's guid as QuestPreviewGuid and the board's node as NodeId; its instance guid is its own).  Any other call
    /// (a guid of an earlier draw or of no card, a quest the player holds or finished, a board out of reach, a call that does not read) changes nothing and is logged.
    void on_board_accept(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// The list of a board as this player is shown it: the board's cards, each with whether the player has done its quest.
    protocol::repl::CommissionBoardList board_list(const quest::Board& board) const;
    /// Whether the player has done the quest of a card: it holds the quest done (waiting for its hand-in) or finished it.
    bool board_card_done(int64_t quest) const;
    /// The open window's list again when it changed since it was sent (the board drew again, or a quest of a card was done); nothing when no window is open.
    void push_board(Connection& conn);
    void run_commission_boards(Connection& conn, Clock::time_point now);

    uint64_t                                   board_open_ = 0;
    protocol::repl::CommissionBoardList        board_sent_;
    size_t                                     board_opens_ = 0, board_pushes_ = 0, board_taken_ = 0, board_refused_ = 0, board_logged_ = 0;
