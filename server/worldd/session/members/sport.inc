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
    size_t sport_answers_right() const { return sport_right_; }
    size_t sport_answers_wrong() const { return sport_wrong_; }
    size_t sport_landed() const { return sport_landed_; }
    /// The fish's Health in the fight now (what the server holds; 0: no fish on the line), and the registry id of the catch the last landing left (0: none).
    double   sport_fish_health() const { return sport_ && sport_->hooked ? sport_->fight.health() : 0.0; }
    uint64_t sport_last_catch() const { return sport_last_catch_; }
    /// The slots of the fishing rod and the lure cannot be moved while a sport line is out: whether a request that touches `slot` of `container` is refused for that.
    bool   sport_locks_slot(svc::ItemContainer container, int slot) const;
    /// A sport cast is out (before or after its bite).
    bool   sport_active() const { return sport_.has_value(); }
    /// Test only: a sport line is out (true) or not (false), with no sport world behind it: what the other channels (a building site's scaffold) ask is only whether one is out.
    void   set_sport_line_for_test(bool out) {
        if (out) sport_.emplace(SportRun{sportfish::Line(0.0, sportfish::LineConfig{})});
        else sport_.reset();
    }
    /// A fish is on the line.
    bool   sport_hooked() const { return sport_ && sport_->hooked; }
    /// The registry id of the fish on the line (0: none), and the strain the player carries.
    uint64_t sport_fish_actor() const { return sport_ && sport_->hooked ? sport_->fish_actor : 0; }
    int      sport_strain() const { return sport_ && sport_->hooked ? sport_->line.strain() : 0; }
    /// Whether the pawn's CurrentFishingGrounds holds the ground the client was sent (what the client was told, not what the server computes).
    bool   sport_in_ground_shown() const { return !sport_grounds_shown_.empty(); }
    /// Whether the cast's ability item is on the pawn now: from the cast until the fight ends (the client's IsFishing has the cast ability in use as its second route; contract A9).
    bool   sport_cast_item_on() const { return sport_.has_value() && shown_abilities_.count(sport_->instance) != 0; }
    /// How many RequestHitVerification_Server calls for the sport cast's own hit (FISH_Hit_IsFishing) came during a cast: expected, answered with nothing as retail does (contract A9).
    size_t sport_hit_requests() const { return sport_hit_requests_; }

private:
    /// The client's RequestHitVerification_Server for the sport cast's own hit (FISH_Hit_IsFishing) while that cast is out: expected, counted, and answered with nothing as the retail server does (contract A9).
    /// True: it is that request (the caller does not answer it); false: another request, or no sport cast is out.
    bool sport_expects_hit(int64_t ability, int64_t hit);
    /// The bite fills the Fishing action bar as retail's HookFish does (contract A15): each of the five fight abilities that is on no bank goes to the first empty slot of bank 19 (in the bar the session
    /// stores and hands over), and the placed entries are sent in one ClientReceiveActionbarSlotPayload, after the HookedFish update.  Nothing placed, nothing sent.  One log line.
    void sport_fill_fishing_bar(Connection& conn);
    /// While the last catch's loot is open (in the world, something left in it), the fisher's distance to it once a second: information for the first kSportDistanceLogged lines of a session, then debug.
    void sport_catch_distance(double sec);
    static constexpr size_t kSportDistanceLogged = 900, kInteractNoted = 400;
    /// One of the bite's two updates of the cast's ability item (contract A10): `step` 1 shows the Hooked montage, 2 shows none.  Nothing is sent when the fight is over or the item is off the pawn.
    void sport_bite_item(Connection& conn, Clock::time_point now, int step, int64_t instance);
    /// The ServerTriggerAbility of the sport cast or of the chum.  True when sport fishing took the call (it ran it, refused it, or dropped a replay of it); false when the world has no sport
    /// fishing or the call is another ability's.
    bool sport_takes_trigger(Connection& conn, int64_t ability, int32_t client_instance, const std::optional<nav::Vec3>& place, int32_t item_slot, uint32_t item_location, Clock::time_point now);
    bool sport_cast(Connection& conn, int32_t client_instance, const std::optional<nav::Vec3>& place, Clock::time_point now);
    bool sport_chum(Connection& conn, int32_t client_instance, int32_t item_slot, uint32_t item_location, Clock::time_point now);
    /// The fishing ground whose capsule holds the player now (his feet are the capsule's reference); nullptr when he stands in none.
    const sportfish::Ground* sport_ground_here(const sportfish::SportWorld& sw);
    /// Every tick: the ground the player stands in, the line's steps, the branches that end it, and what the pawn shows.
    void run_sport(Connection& conn, Clock::time_point now);
    /// A fish took the lure: it is made, hooked in the ground, and the hook experience is paid.
    void sport_bite(Connection& conn, Clock::time_point now);
    /// The line ends (`why`: the log's words).  A fish that was on it costs one lure (unless the keep roll saves it); a cast no fish took costs none.  `snap`: it is the strain's snap.
    /// `landed`: the fish's Health ran out: it stays as a catch (loot for its fisher, 125 Fishing experience) instead of leaving.
    void sport_end(Connection& conn, Clock::time_point now, const char* why, bool snap, bool landed = false);
    /// The session ends with a line out: the fight ends like any other.
    void end_sport(const char* why);
    /// The pawn's CurrentFishingGrounds and SportFishingData follow what the world says, once the client has the actors they name.
    void sync_sport_pawn(Connection& conn, Clock::time_point now);
    /// One more tick of strain, or its removal (the strain's effect goes when it is 0).
    void sport_strain_to(Connection& conn, Clock::time_point now, int strain, double synced);
    /// The line is advanced to now and its events are carried out (the ticks due before an answer count before it).
    void sport_advance(Connection& conn, Clock::time_point now);
    /// The events of the line: a bite, a move's start or end, a tick of strain, the snap.
    void sport_apply(Connection& conn, Clock::time_point now, const std::vector<sportfish::LineEvent>& events);
    /// An answer to the fish's move (FISHING_PLAYER_*): right or wrong, and the landing when it takes the fish's last Health.  True: sport fishing took it.
    bool sport_answer(Connection& conn, const sportfish::Answer& answer, int32_t client_instance, Clock::time_point now);
    /// FISHING_PLAYER_Release: the fish is let go as in a snap.
    bool sport_release(Connection& conn, int32_t client_instance, Clock::time_point now);
    /// The fish's regeneration up to now, and its Health stat written to the registry (at once for `force`, else every half second when the whole number changed).
    void sport_health_tick(double sec, bool force);
    /// The fish was landed: its kill table is rolled and it stays as a catch the fisher may loot.  False: no catch could be made (the fish is taken out of the world).
    bool sport_catch(Connection& conn, Clock::time_point now, uint64_t fish_actor, int species, int size, double length, double weight);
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
        uint64_t          ground_actor = 0;       // the registry id of the ground he cast in
        std::string       rod_guid;
        std::string       lure_guid;
        int64_t           lure_record = 0;
        const sportfish::Lure* lure = nullptr;
        bool              hooked = false;
        bool              hooked_sent = false;     // SportFishingData.HookedFish named the fish to his client (the fish was open there first)
        double            hooked_sent_at = 0;      // when (the ability clock): the bite's two item updates are timed from it
        bool              hit_logged = false;      // the expected hit request of this cast was logged (at debug, once)
        uint64_t          fish_actor = 0;
        protocol::emit::FIntrepidNetworkGUID fish_guid;
        int               species = 0, size = 0;
        double            length = 0, weight = 0;
        int64_t           fish_move_effect = -1;  // the fish's FISH_Problem_* effect key while a move runs (the key in its own effect array)
        int               fish_effect_next = 1;
        std::map<int64_t, int32_t> fish_effect_ids;
        double            fought_from = 0;
        sportfish::Fight  fight;                   // the fish's Health in the fight
        double            health_written_at = -1, health_written = -1;
        int               answered_move = 0;       // the move (line.move_serial) an answer counted for last
        int               answers_right = 0, answers_wrong = 0;
        int64_t           cautious_effect = -1;    // the fish's FISH_Cautious while it is stunned (the key in its own effect array)
        double            first_answer_at = -1;
    };
    struct SportTimer {
        double  due = 0;
        int     kind = 0;       // 0: the cooldown of the cast ends, 1: the cooldown of the chum ends, 2: the chum's ability item goes, 3: an answer's ability item goes,
                                          // 4 and 5: the bite's first and second update of the cast's item (id: its instance)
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
    size_t                            sport_right_ = 0, sport_wrong_ = 0, sport_landed_ = 0;
    uint64_t                          sport_last_catch_ = 0;
    double                            sport_distance_at_ = 0;      // when the next distance line is due
    size_t                            sport_distance_logged_ = 0, interact_noted_ = 0;
    size_t                            sport_chums_ = 0, sport_casts_ = 0, sport_refused_ = 0, sport_bites_ = 0, sport_snaps_ = 0, sport_ended_ = 0;
    size_t                            sport_hit_requests_ = 0;
