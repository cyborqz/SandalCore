// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/sport.inc: the members of PlayerSession that sport fishing (session/player_sport.cpp) added
//  (included at the end of the class by session/members_registered.inc)
// ============================================================================
public:
    /// What sport fishing did in this session, for the log and the tests.
    size_t sport_chums() const { return sport_chums_; }
    size_t sport_casts() const { return sport_casts_; }
    size_t sport_refused() const { return sport_refused_; }
    size_t sport_bites() const { return sport_bites_; }
    size_t sport_snaps() const { return sport_snaps_; }
    size_t sport_fights_ended() const { return sport_ended_; }
    /// A sport cast is out (before or after its bite).
    bool   sport_active() const { return sport_.has_value(); }
    /// A fish is on the line.
    bool   sport_hooked() const { return sport_ && sport_->hooked; }
    /// The registry id of the fish on the line (0: none), and the strain the player carries.
    uint64_t sport_fish_actor() const { return sport_ && sport_->hooked ? sport_->fish_actor : 0; }
    int      sport_strain() const { return sport_ && sport_->hooked ? sport_->line.strain() : 0; }
    /// Whether the pawn's CurrentFishingGrounds holds the ground the client was sent (what the client was told, not what the server computes).
    bool   sport_in_ground_shown() const { return !sport_grounds_shown_.empty(); }

private:
    /// The ServerTriggerAbility of the sport cast or of the chum.  True when sport fishing took the call (it ran it, refused it, or dropped a replay of it); false when the world has no sport
    /// fishing or the call is another ability's.
    bool sport_takes_trigger(Connection& conn, int64_t ability, int32_t client_instance, const std::optional<nav::Vec3>& place, int32_t item_slot, uint32_t item_location, Clock::time_point now);
    bool sport_cast(Connection& conn, int32_t client_instance, const std::optional<nav::Vec3>& place, Clock::time_point now);
    bool sport_chum(Connection& conn, int32_t client_instance, int32_t item_slot, uint32_t item_location, Clock::time_point now);
    /// Every tick: the ground the player stands in, the line's steps, the branches that end it, and what the pawn shows.
    void run_sport(Connection& conn, Clock::time_point now);
    /// A fish took the lure: it is made, hooked in the ground, and the hook experience is paid.
    void sport_bite(Connection& conn, Clock::time_point now);
    /// The line ends (`why`: the log's words).  A fish that was on it costs one lure (unless the keep roll saves it); a cast no fish took costs none.  `snap`: it is the strain's snap.
    void sport_end(Connection& conn, Clock::time_point now, const char* why, bool snap);
    /// The session ends with a line out: the fight ends like any other.
    void end_sport(const char* why);
    /// The pawn's CurrentFishingGrounds and SportFishingData follow what the world says, once the client has the actors they name.
    void sync_sport_pawn(Connection& conn, Clock::time_point now);
    /// One more tick of strain, or its removal.
    void sport_strain_to(Connection& conn, Clock::time_point now, int strain, double synced);
    /// The experience of a profession paid by the world (the hook's 75).
    void grant_profession_xp(Connection& conn, Clock::time_point now, int64_t profession, int64_t amount, const char* why);

    struct SportRun {
        sportfish::Line   line;
        int32_t           client_id = 0;
        int64_t           instance = -1;          // the ServerInstanceId of the cast's ability item
        int64_t           fishing_effect = -1;    // FISH_Player_IsFishing's EffectId
        int64_t           strain_effect = -1;     // FISH_Strain's EffectId (the stacks)
        int32_t           animation_counter = 0;
        double            cast_x = 0, cast_y = 0, cast_z = 0;
        double            start_x = 0, start_y = 0;
        uint64_t          ground_generation = 0;
        std::string       rod_guid;
        std::string       lure_guid;
        int64_t           lure_record = 0;
        const sportfish::Lure* lure = nullptr;
        bool              hooked = false;
        uint64_t          fish_actor = 0;
        protocol::emit::FIntrepidNetworkGUID fish_guid;
        int               species = 0, size = 0;
        double            length = 0, weight = 0;
        int64_t           fish_move_effect = -1;  // the fish's FISH_Problem_* effect key while a move runs (the key in its own effect array)
        int               fish_effect_next = 1;
        std::map<int64_t, int32_t> fish_effect_ids;
        double            fought_from = 0;
    };
    struct SportTimer {
        double  due = 0;
        int     kind = 0;       // 0: the cooldown of the cast ends, 1: the cooldown of the chum ends, 2: the chum's ability item goes
        int64_t id = 0;
    };
    std::optional<SportRun>           sport_;
    std::deque<int32_t>               sport_recent_;
    double                            sport_cast_cooldown_until_ = -1, sport_chum_cooldown_until_ = -1;
    std::vector<SportTimer>           sport_timers_;
    int64_t                           sport_chum_item_ = -1;       // the chum's ability item on the pawn (removed by its timer)
    int64_t                           sport_cast_item_ = -1;       // the sport cast's, left by the last cast until the next replaces it or the timer takes it
    std::vector<protocol::emit::FIntrepidNetworkGUID> sport_grounds_shown_;   // CurrentFishingGrounds as the client was last told
    protocol::emit::FIntrepidNetworkGUID              sport_hooked_shown_;    // SportFishingData.HookedFish as the client was last told
    bool                              sport_fishing_shown_ = false;           // ... and bIsSportFishing
    bool                              sport_shown_known_ = false;
    bool                              sport_first_call_logged_ = false;
    size_t                            sport_logged_ = 0;
    size_t                            sport_chums_ = 0, sport_casts_ = 0, sport_refused_ = 0, sport_bites_ = 0, sport_snaps_ = 0, sport_ended_ = 0;
