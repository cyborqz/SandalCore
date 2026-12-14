// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/group_loot.inc: the members of the group loot feature (session/player_group_loot.cpp)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
//
//  What a group holds for its loot (the rules, the turn, the vote) is in PartyGroup (session/members/party.inc); the rules and the vote themselves are world/group_loot.h and
//  world/loot_vote.h.  This file is the session's side of them: the six client calls (the leader's changes of the rules and of the master looter, the vote's answers), who
//  gets a corpse when its creature dies, and what the players at one corpse see of each other's takes.
// ============================================================================
public:
    /// The loot-sharing hook of the aftermath (combat::Aftermath::set_loot_side): who gets the corpse of a death.  nullopt: every fighter, as before.  It reads the groups of the
    /// fighters it is given and may be called only while the death is handled (the allotment it returns holds the winning group).
    static std::optional<combat::LootSide> share_loot(const combat::LootDeath& death);

    /// The players whose open loot window is this corpse (tests).
    size_t loot_watchers_of(uint64_t npc) const;
    /// How many stacks of `corpse` the game's loot window lists for this player now: the stacks he may take (loot_may_take) and the stacks whose check is off in the payload (the ones the group
    /// rolls for, which every member who shares the corpse is listed), by the one decision that also fills the payload (loot_mode, session/player_loot_roll.cpp).  The game closes a window that lists
    /// none and never opens one, so 0 means no window: none is sent, the server holds none of his, and one that is open is closed.
    size_t loot_slots_listed(const combat::Corpse& corpse) const;
    /// True while a vote on a change of the loot rules is running in this player's group (tests).
    bool loot_vote_running() const { return party_group_ != nullptr && party_group_->loot_vote.has_value(); }

private:
    // ---- the client's calls ----
    /// ServerTrySetPartyLootAllocationMethods and ServerTrySetRaidLootAllocationMethods: the leader proposes new rules; a vote asks the others.
    void on_loot_rules_proposed(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now, bool raid_call);
    /// ServerApproveGroupLootAllocationMethods and ServerRejectGroupLootAllocationMethods: a member's answer.
    void on_loot_vote_answer(const protocol::repl::ClientRpc& rpc, Clock::time_point now, bool yes);
    /// ServerSetOverridePartyLootSettings: the raid leader ticks or clears "Use Party Loot Rules".
    void on_loot_use_party_rules(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// ServerSetGroupMasterLooter: the leader names the master looter.
    void on_loot_master(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);

    // ---- the vote ----
    /// The vote's clock: seconds on the steady clock the sessions share.
    static double loot_vote_seconds(Clock::time_point now);
    /// The vote of `group` came to `outcome` (not Running): the rules take effect or not, every member reads the result, the vote is over.
    void finish_loot_vote(PartyGroup& group, group_loot::Vote::Outcome outcome);
    /// The vote of `group` is over without a result (its leader changed, it became a raid or a party): nobody is told.
    static void end_loot_vote(PartyGroup& group);
    /// The member `who` left `group`: the vote counts again.
    void loot_vote_member_left(PartyGroup& group, const std::array<uint32_t, 4>& who);
    /// Every tick: the clock of the vote of this player's own group.
    void run_group_loot(Connection& conn, Clock::time_point now);
    /// A refused change of the loot rules: one system line, and the asker's settings window is sent what the group holds.
    void refuse_loot_change(const char* text);
    /// The group's loot rules and master looter as a ClientUpdateGroupSettings and a frame, to every member.
    void send_loot_settings(PartyGroup& group, const char* what);

    /// The group a port's group key names (the key is the group's address: PlayerPort::group_key), or nullptr for a key that is none of the groups there are.
    static PartyGroup* party_group_by_key(uint64_t key);

    // ---- the corpse ----
    /// Whether this player may take the stack now (its claim at the world's clock).
    bool loot_may_take(const combat::LootStack& stack) const;
    /// Whether the character `who` is in the world (for a master looter's stack, which stays his while he is).
    bool loot_holder_in_world(const std::array<uint32_t, 4>& who) const;
    /// The one GUID the loot window lists for a stack: this player's when he may take it, else the holder's.
    protocol::repl::GuidValue loot_permission_of(const combat::LootStack& stack, const protocol::repl::GuidValue& me) const;
    /// Whether the game's loot window lists the stack in `slot` for this player: it is still there and the window's own test lets him see it (its check is off, or its check is on and his GUID
    /// is in its list, which is loot_permission_of naming him).  Both are read from loot_mode, so the payload and the count cannot disagree.
    bool loot_slot_is_listed(const combat::Corpse& corpse, size_t slot) const;
    /// The one system line of a take of another member's stack.
    void say_loot_not_yours();
    /// This player has the window of corpse `npc` open now: so that a take of another player's reaches it.
    void note_loot_window(uint64_t npc);
    /// This player took `removed` from `corpse`: the other players whose window is the corpse lose them too; the window of a player with nothing left in what his client lists
    /// (loot_window_lists) is closed, as the last take closes them all (the corpse itself stays unless it is emptied); a window is forgotten only once its close is queued.
    void loot_taken_here(const combat::Corpse& corpse, const world::WorldActor& actor, const std::vector<bootstrap::LootRemoval>& removed);
    /// The session is going away: it is in no corpse's list of open windows.
    void forget_group_loot();

    /// Four calls at once, then two a second (a change costs the group a frame and an update).
    RequestBudget group_loot_setting_budget_{4, std::chrono::milliseconds(500)};
    /// A member answers a vote once; a client that sends more is dropped at this.
    RequestBudget group_loot_vote_budget_{4, std::chrono::milliseconds(500)};
private:
