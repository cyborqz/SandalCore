// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/loot_roll.inc: the members of the group's loot rolls (session/player_loot_roll.cpp)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
//
//  The rules of a roll are world/loot_roll.h and the corpse's stacks and open rolls are combat/aftermath.h; this file is the session's side: the two client calls (the click that starts a
//  roll, a member's answer), what every session does about the rolls of its world each tick (ends them, gives the item, keeps its own loot window right), and who may take what from a corpse.
// ============================================================================
public:
    /// Rolls this session started for its player, and the starts it refused (tests).
    size_t loot_rolls_started() const { return roll_starts_; }
    size_t loot_rolls_refused() const { return roll_refused_; }
    /// The lines of rolls (a choice, a winner, everyone passed) waiting for room in this player's reply queue, and the ones dropped because he had too many waiting.
    size_t roll_lines_waiting() const { return roll_outbox_.size(); }
    size_t roll_lines_dropped() const { return roll_lines_dropped_; }
    /// How many times this player's open loot window was sent again because what it shows had changed (tests).
    size_t loot_windows_refreshed() const { return loot_refreshed_; }
    /// How many times this player's open loot window was closed because nothing in it was his any more (tests).
    size_t loot_windows_closed() const { return loot_closed_; }
    /// Holds this player's bags as if a commit of a trade or a crate were in flight, or lets them go (tests): a roll he won is then tried again each tick for 5 s.
    void hold_bags_for_test(bool held) { crate_undecided_ = held; }

private:
    // ---- the client's calls ----
    /// ServerStartGroupRollForLoot(LootComponent, Slot, ItemGuid): the click on a stack the group rolls for; every member who shares the corpse and is in the world is asked once.
    void on_loot_roll_start(const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// ServerRollForItem(TransactionId, ItemID, RollType): a member's answer.
    void on_loot_roll_answer(const protocol::repl::ClientRpc& rpc, Clock::time_point now);

    // ---- every tick (run_group_loot) ----
    /// This player's waiting roll lines go out, the rolls of the world that are over are ended and their items given, the loot window that is open on a corpse about to go is closed, and the open
    /// loot window is sent again if it changed.
    void run_loot_rolls(Connection& conn, Clock::time_point now);
    /// Ends the rolls of this world whose members have all answered or are gone, or whose time is out: the closing line to every member who was asked and is in the world, then the item.
    void serve_loot_rolls(Clock::time_point now);
    /// The closing line of the roll `roll` (it has ended): the winner's, or everyone passed.
    void announce_roll_end(const loot::Roll& roll);
    /// The end of the roll for the stack `slot` of corpse `npc`, whose outcome is decided: the winner gets the item, it stays in the corpse as his, or it is free again.
    void settle_loot_roll(uint64_t npc, size_t slot, Clock::time_point now);
    /// What came of giving a rolled stack to its winner.
    enum class RollGrant : uint8_t { Given, Full, Crate, Gone };
    /// This player won the stack `slot` of corpse `npc`: it goes into his bag as a take does (Aftermath::take, then the grant, put_back when it fails), wherever he is.  A crate is not given.
    RollGrant grant_rolled_stack(uint64_t npc, size_t slot, Clock::time_point now);
    /// One line of a roll for this player: it joins his queue and goes out when his reply queue has room.
    void receive_roll_line(const bootstrap::LootRollLine& line);
    /// Sends the waiting roll lines, in order, as far as the reply queue has room.
    void flush_roll_lines(Connection& conn);
    /// The line `line` to every member of `roll` who was asked and is in the world.
    void send_roll_line_to_all(const loot::Roll& roll, const bootstrap::LootRollLine& line);
    /// The session of the character `guid` when he is in the world and can be reached, else nullptr (a pointer for the length of the call that asked, never kept).
    PlayerSession* loot_member_of(const std::array<uint32_t, 4>& guid) const;

    // ---- the window ----
    /// Whether the window this player holds open (loot_actor_) is a CORPSE's, one that send_loot_window sent: loot_view_npc_ names it.  The broken-open crates (session/player_crates.cpp) use
    /// loot_actor_ for their own window, with the actor id of a ground crate, which is no corpse of the Aftermath and has no view here; everything that looks a corpse up for the open window
    /// asks this first and leaves any other window alone, so that it never forgets a crate's window because no corpse answers to it.
    bool corpse_window_open() const { return loot_actor_ != 0 && loot_view_npc_ == loot_actor_; }
    /// Whether the corpse goes within loot::kWindowCloseLeadSeconds of the world's clock now (Corpse::about_to_go, and no open roll holds it): a window on it is closed, and a new press on it opens nothing.
    bool loot_corpse_going(const combat::Corpse& corpse) const;
    /// The loot window open on a corpse that is about to go (or has gone) is closed (ClientRemoveListenerFromStorage, which the client ignores once the corpse's actor is gone) and forgotten, whoever's
    /// corpse it is: a group's, a solo player's, a pile's, a fish's.  An emptied corpse has no open window any more, and a player who closed his own has none either.
    void close_loot_window_with_corpse(Connection& conn);
    /// How the loot window shows one stack to this player: gone (taken), his to take, another member's, or one the group rolls for.  This is THE decision of the window: the payload's check
    /// and permissions are made from it (a stack to roll has the check off, a stack to take his GUID, another's the holder's), and so is what the game's window lists for him (the first
    /// and the last kind: loot_slot_is_listed, loot_slots_listed), so what is sent and what is counted never disagree.
    static constexpr uint8_t kLootGone = 0, kLootTake = 1, kLootTheirs = 2, kLootRoll = 3;
    uint8_t loot_mode(const combat::Corpse& corpse, size_t slot, double clock) const;
    /// Whether the game's window lists a stack that is shown in this `mode`: a stack to take, and a stack to roll for (its check is off: the window's own test leaves out only a stack whose check is on
    /// and whose list does not name the player).
    static bool mode_is_listed(uint8_t mode) { return mode == kLootTake || mode == kLootRoll; }
    /// How many stacks the game's window of this player lists NOW, on his client's side: the stacks his last payload listed (loot_view_) that are still in the corpse.  The client's list is fixed when
    /// the payload is sent, and a stack that becomes his afterwards (a turn's 60 s end) is not in it until the window is sent again, so a window closes when this reaches 0 (a take of the last stack
    /// it lists, his own or another member's), not when loot_slots_listed does; a window with no payload of this corpse in memory falls back to loot_slots_listed.
    size_t loot_window_lists(const combat::Corpse& corpse) const;
    /// The loot window of `corpse` as this player sees it, sent to his client (it opens the window, or changes the one that is open).  Nothing is sent, and false is returned, when the window would list
    /// nothing for him: the game closes such a window, and the server never opens one.
    bool send_loot_window(Connection& conn, const combat::Corpse& corpse, const world::WorldActor& actor);
    /// An open loot window whose stacks are not what the corpse holds now (a roll ended, a turn's 60 s ran out, a winner's bag was full) is sent again when something in it is still his: it also takes off
    /// the lock a click leaves.  When nothing in it is his any more the window is closed (ClientRemoveListenerFromStorage) as a take closes it, and the server never opens a window by itself.
    void refresh_loot_window(Connection& conn, Clock::time_point now);

    // ---- who may take what ----
    /// What the corpse allows this player to do with one stack, at the world's clock.
    enum class LootVerdict : uint8_t { Ok, Another, Rolling, ToRoll, NoRight };
    /// Whether this player may open the corpse and take from it: he fought it or shares it (his pawn is in its rights), or a stack of it names his character (a winner, a master looter or a turn holder
    /// who came back after a relog: his pawn is a new one).
    bool loot_has_right(const combat::Corpse& corpse) const;
    LootVerdict loot_verdict(const combat::Corpse& corpse, size_t slot) const;
    /// The one system line a take that left nothing of its request says (nothing for a stack that is merely not his to take).
    void say_loot_refused(LootVerdict why);

    RequestBudget                       roll_start_budget_{16, std::chrono::milliseconds(100)};   // Collect All: one start per stack, in one tick
    RequestBudget                       roll_answer_budget_{32, std::chrono::milliseconds(50)};   // Greed All and Pass All: one answer per row, several corpses
    std::deque<bootstrap::LootRollLine> roll_outbox_;
    static constexpr size_t             kMaxRollLinesWaiting = 64;
    std::vector<uint8_t>                loot_view_;       // what this player's open loot window shows for each slot, as of the last time it was sent
    uint64_t                            loot_view_npc_ = 0;
    size_t                              roll_starts_ = 0, roll_refused_ = 0, roll_logged_ = 0, roll_refused_logged_ = 0, roll_lines_dropped_ = 0, loot_refreshed_ = 0, loot_closed_ = 0;
private:
