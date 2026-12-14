// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/party.inc: the members of the party and raid feature (session/player_party.inc, session/player_raid.inc)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
// ============================================================================
public:
    /// One squad of a raid: its number (1 to 10), its members in the group's order, its one squad leader (a zero GUID: none) and
    /// its member-shouts setting.  A party's one squad is built from the flat roster and the leader when the frame is made, not stored.
    struct GroupSquad {
        int32_t                    number = 1;
        std::vector<PlayerSession*> members;
        std::array<uint32_t, 4>    leader_guid{};
        bool                       member_shouts = true;
    };

    /// One invitation waiting for a player: the invited name, the member who sent it and when it stops being valid.
    struct GroupInvite {
        std::string       name;
        std::string       inviter;
        Clock::time_point expires{};
    };

    /// One world's group: a party or a raid.  Its members are the sessions in SquadMembers order (the earliest remaining first after a
    /// promotion); the leader and the master looter are GUIDs, not positions, so a transfer changes the GUID and keeps the roster as it
    /// is.  The flat `members` roster is the whole group in join order; a raid's `squads` partition it, while a party's one squad is built
    /// (a party's members are all of its one squad).  Several invitations may wait at once, one per invited player.
    struct PartyGroup {
        std::array<uint32_t, 4>     guid{};
        std::array<uint32_t, 4>     leader_guid{};
        std::array<uint32_t, 4>     master_looter_guid{};
        std::vector<PlayerSession*> members;
        std::vector<GroupInvite>    invitations;
        bool                        raid = false;
        std::vector<GroupSquad>     squads;             // a raid's non-empty squads, in number order; a party's is built
        uint64_t                    shout_privilege = 2;   // RaidSettings.ShoutPrivilege of a raid
        bool                        member_shouts = true;  // PartySettings.bEnableMemberShouts: a party's "Enable Party Member Shouts" (a new party starts with it on)
        // ---- the group's loot (session/player_group_loot.cpp) ----
        group_loot::Rules           loot_party;             // the party's loot rules; a new party has the game's own starting rules
        group_loot::Rules           loot_raid;              // the raid's own: a party that becomes a raid copies its rules here
        bool                        loot_use_party = false; // the raid's "Use Party Loot Rules" box: ticked, the party's rules count in the raid
        size_t                      loot_turn = 0;          // where the turn stands: an index into `members` (group_loot::decide)
        std::optional<group_loot::Vote> loot_vote;          // the vote on a change of the rules that is running, if one is
        bool                        loot_vote_raid = false; // ... for the raid's rules (the raid leader's call) or the party's
        /// The rules a corpse is shared by: a raid's own, or the party's (a party's, and a raid's that uses the party's).
        const group_loot::Rules& loot_rules() const { return raid && !loot_use_party ? loot_raid : loot_party; }
    };

    /// True when the session is in a group.
    bool in_party() const { return party_group_ != nullptr; }
    /// True when the session's group is a raid.
    bool in_raid() const { return party_group_ != nullptr && party_group_->raid; }
    /// The key of the squad the session is in, for the combat tiers: a party's one squad is its group; a raid's is the member's squad
    /// (0 when the session is in no group or in none of its squads).
    uint64_t squad_key() const {
        if (!party_group_) return 0;
        if (!party_group_->raid) return reinterpret_cast<uintptr_t>(party_group_);
        for (const GroupSquad& squad : party_group_->squads) {
            for (const PlayerSession* member : squad.members) {
                if (member == this) return reinterpret_cast<uintptr_t>(&squad);
            }
        }
        return 0;
    }

private:
    /// Every tick: the invitations that are five minutes old go, and a leader still alone with nothing waiting gets the one-member
    /// state and the empty group.
    void run_party(Connection& conn, Clock::time_point now);
    /// The client calls of the party and the raid on the PlayerController.
    void on_party_invite(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_party_accept(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_party_decline(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_party_leave(Connection& conn, Clock::time_point now);
    void on_party_kick(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_party_transfer(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_party_disband(Connection& conn, Clock::time_point now);
    /// The group a player with none gets at its first invitation: one member, itself as the leader and the master looter.
    void start_party();
    /// One invitation of `sent`: the target refusals, the start of a party, a full party's ask to the leader (`allow_ask`) or its one
    /// line, a raid's full line, and the ClientRequestJoinGroup.  True when the invitation or the ask went out.
    bool invite_one(const std::string& sent, Clock::time_point now, bool allow_ask);
    /// One member's frame: the whole group as ClientUpdateGroup carries it, queued on its connection.
    void send_party_frame(PlayerSession& to, const PartyGroup& group, const char* what);
    /// The frame of every member, the leader included.
    void send_party_frame(PartyGroup& group, const char* what);
    /// ClientUpdateGroupSettings with the group's own settings, once after the first two-member frame of a new party, after a party's leader transfer and when the leader
    /// changes the party's member shouts.
    void send_party_settings(const PartyGroup& group);
    /// The same to one member: the asker whose call to change the party's member shouts was refused is sent the real settings again, so that his box goes back.
    void send_party_settings(PlayerSession& to, const PartyGroup& group);
    /// ClientUpdateGroup of the empty group, which clears a player's frame.
    void send_empty_group(PlayerSession& to);
    /// One SYSBROADCAST line from Server on a player's connection (a refused invitation, a refused accept and the reason).
    void send_party_line(PlayerSession& to, const std::string& text);
    /// The load answer: the player's group, or the empty group for a player in none.
    void queue_party_or_empty(Connection& conn);
    /// How a player leaves his group: he leaves, he is kicked, or his session ends (nothing is sent to it).
    enum class GroupExit { Left, Kicked, LoggedOut };
    /// Removes `who` from its group and tells the members that remain; a player who leaves or is kicked also has his frame cleared, and a group
    /// that drops to one member sends that member the one-member state and then the empty group.  The info lines of the change (session/player_group_lines.cpp) go out last.
    void remove_from_party(PlayerSession& who, GroupExit how, const char* why);
    /// ServerSetPartyEnableMemberShouts: the leader turns the party's member shouts on or off.
    void on_party_set_member_shouts(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    // ---- the group's info lines (session/player_group_lines.cpp) ----
    /// The squad of a raid this player stands in, or nullptr (a party's one squad is built, not stored).
    const GroupSquad* own_squad() const {
        if (!party_group_) return nullptr;
        for (const GroupSquad& squad : party_group_->squads) {
            for (const PlayerSession* member : squad.members) {
                if (member == this) return &squad;
            }
        }
        return nullptr;
    }
    /// One info line for this player: it joins his queue and goes out when its turn comes.  Skipped (and counted) when the session is still loading or has ended, or the
    /// queue already holds kMaxGroupLinesWaiting.
    void receive_group_line(group_info::Line line, const std::string& player_name);
    /// Sends the first line of the queue as a callout of type 4 when the last callout of that kind was sent kGroupLineSpacing ago or earlier and the reply queue has room;
    /// otherwise it stays first and is tried again at the next tick.
    void send_group_lines(Connection& conn, Clock::time_point now);
    /// The lines still waiting go with the session that ends: dropped and counted.
    void drop_group_lines();
    /// The lines of `news`, in order, to the sessions they name.
    static void send_group_news(const GroupNews& news);
    /// `line` (with `player_name` in it) for each of `to`.
    static void announce_all(const std::vector<PlayerSession*>& to, group_info::Line line, const std::string& player_name = std::string());
    /// This player has just joined `group` (`group_is_new`: he is the first invited player to accept, so the leader is told of the party too).
    void announce_joined(const PartyGroup& group, bool group_is_new);
    /// What the members read when `who` leaves `group` (collected before `who` is taken out: the group may be erased by it).
    static GroupNews leaving_news(const PartyGroup& group, PlayerSession& who, GroupExit how);
    /// The invitation of `group` for `name` is over: it goes, and a leader still alone with nothing waiting gets the one-member state and
    /// the empty group.
    void expire_invite(PartyGroup& group, const std::string& name);
    /// An invitation that waits for this session ends (a lone leader with nothing left gets the one-member state and the empty group).
    void clear_pending_invitations();
    /// A session that ends leaves its party at once and an invitation waiting for it ends too; the logging-out player is sent nothing.
    void leave_party_on_finish();
    /// A destroyed session is taken out of its group without a frame (the other sessions are ending too); an invitation waiting
    /// for it ends as it does on a logout.
    void forget_party();
    PartyGroup* party_group_ = nullptr;
    size_t      party_logged_ = 0, party_refused_logged_ = 0, party_unreadable_logged_ = 0;
    size_t      group_lines_skipped_ = 0;   // info lines this session missed or dropped: still loading, ended, the queue full, or the session ending with lines waiting
    /// One info line that waits for its turn: plain values taken at the event (the line, with its category, and the name in it), no pointer to a group or a session.
    struct GroupLineWaiting {
        group_info::Line line = group_info::Line::CreateParty;
        std::string      name;
    };
    std::deque<GroupLineWaiting>     group_lines_;
    std::optional<Clock::time_point> last_type4_callout_;   // when the last callout of type 4 was sent to this player (an info line, or the economy's interruption callout)
    static constexpr size_t                    kMaxGroupLinesWaiting = 20;
    static constexpr std::chrono::milliseconds kGroupLineSpacing{1000};
    /// The party's shout setting costs a frame and an update to every member: four calls at once, then two a second.
    RequestBudget party_setting_budget_{4, std::chrono::milliseconds(500)};
public:
    /// The group info lines this session missed (still loading or ended when they went out, or its reply queue was full).
    size_t group_lines_skipped() const { return group_lines_skipped_; }
    /// The group info lines waiting for their turn on this player's screen.
    size_t group_lines_waiting() const { return group_lines_.size(); }
    /// The game's other type-4 callout (an interruption's or the economy's text) raised by hand, for the tests of the group's info lines, which wait for it.
    void economy_callout_for_test(Connection& conn, const std::string& message_key, Clock::time_point now) { send_economy_callout(conn, message_key, now); }
private:
