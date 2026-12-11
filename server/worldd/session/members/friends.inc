// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// ============================================================================
//  session/members/friends.inc: the members of the friends list (social, step 7; session/player_friends.inc)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
// ============================================================================
public:
    /// The friends and the pending friend requests the character has, as the session keeps them: each list in the order the character service sent it (oldest first).
    const std::vector<svc::Friend>& friends() const { return friends_; }
    const std::vector<svc::FriendRequest>& friend_requests() const { return friend_requests_; }
    /// Total friend lookups currently pending for this session (join refresh, queued/in-flight mutations, and name checks).
    size_t friend_lookups_pending() const { return (friend_join_ticket_ != 0 ? 1u : 0u) + friend_ops_.size() + friend_checks_.size(); }

private:
    static constexpr size_t kMaxPendingFriendOps = 64;
    static constexpr size_t kMaxPendingFriendChecks = 64;

    /// One side of a friend call: this session or the character's own session in this world (then `session`), or the character service's record when it has no
    /// session here (then the lists are saved whole).  Load, change, store.
    struct FriendSide {
        PlayerSession*                  session = nullptr;
        std::string                     id, name;
        int32_t                         level = 0, class_id = 0;
        std::vector<svc::Friend>        friends;
        std::vector<svc::FriendRequest> requests;
    };
    /// One async friend mutation waiting on the lookup worker or an offline per-target lock.
    struct PendingFriendOp {
        enum class Kind {
            SendByName,
            SendById,
            AcceptById,
            RemoveById,
        };
        Kind        kind = Kind::SendByName;
        uint64_t    ticket = 0;         // 0 while waiting to acquire the offline target lock before submitting by_id
        std::string target_name;        // SendByName: RecipientCharacterName; AcceptById: SenderCharacterName
        std::string target_id;          // SendById / AcceptById / RemoveById: 32-char lowercase hex GUID
        bool        target_locked = false;
    };
    /// The join: the friends and the pending requests the character saved.  A request at or past its expiry is left out, and a list over its cap is cut, so that the session
    /// saves back only what the rules allow.  The lists go to the SocialComponent's first block (the online flags as the sessions of this world are now) and the session's
    /// friend GUIDs into the reverse index.  When no unsaved lists sit in the sink, one async by-id refresh runs off the network thread.
    void init_friends(const svc::Character& character);
    /// Applies expiry and cap rules to `src_friends` / `src_requests`, storing them into `friends_` / `friend_requests_`.
    void apply_friend_lists(const std::vector<svc::Friend>& src_friends, const std::vector<svc::FriendRequest>& src_requests, bool log_trim);
    /// Merges the async join-refresh record from the character service with any mutations already applied in this session, then updates wire/index and persists.
    void merge_friend_join_refresh(const svc::Character& from_db, Connection& conn);
    /// The session of the player with this character GUID in this world, or nullptr (the chat directory's rule: in the world now).
    PlayerSession* friend_session_of(const std::array<uint32_t, 4>& guid) const;
    /// True when a session of this world has the character now: what the online flag means.
    bool friend_online(const std::array<uint32_t, 4>& guid) const;
    /// The two lists as the SocialComponent carries them (the online flag from this world, the expiry in Unix seconds); sets them on the bootstrap.
    void refresh_friend_wire();
    /// Sends the SocialComponent's change, if any (nothing when the arrays are as the connection has them).
    void send_friend_update(Connection& conn);
    /// The reverse index (friend GUID -> the sessions whose FriendsList names it) loses this session's old keys and gains its current friends'.  Called whenever the
    /// list changes and once at the end of the session.
    void friends_index_refresh();
    /// Tells every session of this world whose FriendsList names this character that its online state changed; each refreshes its wire lists and is sent the change.
    void announce_friends_online(bool online);
    /// Every tick: drains finished friend lookups/ops/checks, and on the first tick after phase-in announces this session as online and refreshes online flags.
    void run_friends(Connection& conn, Clock::time_point now);
    /// The session is over: announces offline, flushes any deferred list save, cancels pending lookups, and releases offline target locks.
    void leave_friends(const char* why);
    /// The destructor: cancels any remaining lookups/locks and takes this session out of the reverse index.
    void forget_friends();
    /// Cancels every pending friend lookup ticket on the world's worker and releases every offline target lock held by this session.
    void cancel_pending_friend_work();
    /// Drains the async join refresh and queued/in-flight friend operations; called every tick (whatever the phase-in).
    void drain_friend_ops(Connection& conn);
    /// Queues the answers of the name checks the lookup worker has finished; called every tick (whatever the phase-in).
    void drain_friend_checks(Connection& conn);
    /// The two sides of a call, loaded and stored (online/joining session in memory, or offline record from the lookup worker).
    bool friend_load_self(FriendSide& side);
    bool friend_load_online_other(const std::array<uint32_t, 4>& guid, FriendSide& side);
    bool friend_store(FriendSide& side, Connection* self_conn, const char* why);
    void finish_send_by_name(Connection& conn, const std::string& target_name, const svc::CharacterResult& found, PendingFriendOp* next_offline_op);
    void complete_send_request(Connection& conn, FriendSide& theirs);
    void complete_accept_request(Connection& conn, const std::string& sender_name_arg, FriendSide& theirs);
    void complete_remove_friend(Connection& conn, const std::string& hex, FriendSide& theirs);
    /// ServerSendFriendRequest(RecipientCharacterName), ServerAcceptFriendRequest(SenderCharacterName), ServerDeclineFriendRequest(SenderCharacterName),
    /// ServerRemoveFriend(FriendToRemoveGuid) and ServerCheckIfCharacterNameExistsRequest(CharacterNameToCheck).
    void on_send_friend_request(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_accept_friend_request(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_decline_friend_request(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_remove_friend(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void on_check_character_name(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    std::vector<svc::Friend>        friends_;
    std::vector<svc::FriendRequest> friend_requests_;
    /// The friend GUIDs this session is registered under in the reverse index.
    std::vector<std::array<uint32_t, 4>> friend_index_keys_;
    bool   friends_online_announced_ = false;   // the phase-in told the sessions that list this character (once per session)
    size_t friend_logged_ = 0, friend_refused_logged_ = 0, friend_unreadable_logged_ = 0;
    size_t friend_lines_dropped_ = 0;   // unknown-name lines dropped when the reply queue was full (the first is logged)
    /// Async join-time friend list refresh (0 when none is pending).  While !friend_join_ready_ && !friends_mutated_, build_progress omits replacing friend lists.
    uint64_t              friend_join_ticket_ = 0;
    bool                  friend_join_ready_ = true;
    bool                  friends_mutated_ = false;
    bool                  friend_lists_dirty_ = false;   // deferred lists-only save while friend_join_ticket_ is still in flight
    std::set<std::string> friend_join_initial_friends_;
    std::set<std::string> friend_join_initial_requests_;
    std::set<std::string> friend_join_added_friends_;
    /// Async friend mutations waiting on the lookup worker or an offline per-target lock, capped at kMaxPendingFriendOps.
    std::deque<PendingFriendOp> friend_ops_;
    size_t                      friend_ops_dropped_ = 0;
    /// The name checks the lookup worker is doing, oldest first: its ticket and the name the client sent.  Drained every tick by drain_friend_checks.
    std::deque<std::pair<uint64_t, std::string>> friend_checks_;
    size_t friend_checks_dropped_ = 0;   // checks over kMaxPendingFriendChecks answered false immediately (the first is logged)
