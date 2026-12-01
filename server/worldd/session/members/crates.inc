// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/crates.inc: PlayerSession members for ground crates (session/player_crates.cpp)
//  Included at the end of PlayerSession (session/members_registered.inc); sets its own public: and private:.
// ============================================================================
public:
    bool        crate_op_pending() const;
    bool        bags_commit_pending() const;
    bool        world_bags_saving() const;
    const char* bags_commit_refusal() const;
    const char* bags_committing_reason() const;
    bool        crate_undecided() const { return crate_undecided_; }
    bool   crate_channel_active() const { return crate_channel_.active; }
    size_t crate_drops_committed() const { return crate_drops_committed_; }
    size_t crate_pickups_committed() const { return crate_pickups_committed_; }
    size_t crate_pickups_started() const { return crate_pickups_started_; }
    size_t crate_pickups_cancelled() const { return crate_pickups_cancelled_; }

private:
    struct CrateChannel {
        bool                                  active = false;
        uint64_t                              actor_id = 0;
        std::string                           crate_guid;
        protocol::emit::FIntrepidNetworkGUID  actor_guid;
        protocol::emit::FIntrepidNetworkGUID  interactable_guid;
        Clock::time_point                     started{};
        Clock::time_point                     end{};
        double                                start_x = 0.0;
        double                                start_y = 0.0;
    };

    struct PendingCrateOp {
        uint64_t                              ticket = 0;
        world::CrateJobKind                   kind = world::CrateJobKind::Drop;
        svc::WorldCrate                       crate;
        svc::CrateBagsSnapshot                before_bags;
        bool                                  save_before_on_refusal = false;
        bool                                  saved_effects = false;
        bool                                  saved_effects_non_empty = false;
    };

    void on_crate_interact(Connection& conn, const world::WorldActor& actor, Clock::time_point now);
    void run_crates(Connection& conn, Clock::time_point now);
    void cancel_crate_pickup(Connection* conn, const char* why);
    void leave_crates(const char* why);
    bool crate_defers_hand_over(const char* why, bool periodic);

    int64_t                crate_now_ms() const;
    svc::CrateBagsSnapshot capture_crate_bags(const items::Inventory& inv, bool with_effects) const;
    bool                   bags_drifted_since(const svc::CrateBagsSnapshot& before) const;
    void commit_crate_drop_local(Connection& conn, const svc::WorldCrate& crate, Clock::time_point now,
                                 bool from_db, bool drifted, bool saved_effects, bool saved_effects_non_empty);
    void commit_crate_pickup_local(Connection& conn, const svc::WorldCrate& crate,
                                   Clock::time_point now, bool from_db, bool drifted,
                                   bool saved_effects, bool saved_effects_non_empty);

    CrateChannel                  crate_channel_;
    std::optional<PendingCrateOp> crate_pending_;
    bool                          crate_bag_held_ = false;
    bool                          crate_left_in_flight_ = false;
    bool                          crate_undecided_ = false;
    size_t                        crate_drops_committed_ = 0;
    size_t                        crate_pickups_committed_ = 0;
    size_t                        crate_pickups_started_ = 0;
    size_t                        crate_pickups_cancelled_ = 0;
    size_t                        crate_logged_ = 0;
private:
