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
    bool   crate_crack_active() const { return crate_channel_.active && crate_channel_.cracking; }
    size_t crate_drops_committed() const { return crate_drops_committed_; }
    size_t crate_pickups_committed() const { return crate_pickups_committed_; }
    size_t crate_pickups_started() const { return crate_pickups_started_; }
    size_t crate_pickups_cancelled() const { return crate_pickups_cancelled_; }
    size_t crate_cracks_started() const { return crate_cracks_started_; }
    size_t crate_cracks_committed() const { return crate_cracks_committed_; }
    size_t crate_cracks_cancelled() const { return crate_cracks_cancelled_; }
    size_t personal_crates_fetched() const { return personal_crates_fetched_; }
    size_t personal_crates_packed() const { return personal_crates_packed_; }
    size_t personal_crates_unpacked() const { return personal_crates_unpacked_; }
    size_t personal_crates_refused() const { return personal_crates_refused_; }

private:
    enum class PersonalFetchPurpose : uint8_t { FetchOnly, Unpack };

    struct CrateChannel {
        bool                                  active = false;
        bool                                  cracking = false;
        uint64_t                              actor_id = 0;
        std::string                           crate_guid;
        protocol::emit::FIntrepidNetworkGUID  actor_guid;
        protocol::emit::FIntrepidNetworkGUID  interactable_guid;
        Clock::time_point                     started{};
        Clock::time_point                     end{};
        double                                start_x = 0.0;
        double                                start_y = 0.0;
        double                                crowbar_loot_pct = 0.0;
    };

    struct PendingCrateOp {
        uint64_t                              ticket = 0;
        world::CrateJobKind                   kind = world::CrateJobKind::Drop;
        svc::WorldCrate                       crate;
        svc::CrateBagsSnapshot                before_bags;
        bool                                  save_before_on_refusal = false;
        bool                                  saved_effects = false;
        bool                                  saved_effects_non_empty = false;
        PersonalFetchPurpose                  fetch_purpose = PersonalFetchPurpose::FetchOnly;
        std::string                           personal_crate_guid;
        int64_t                               personal_crate_record = 0;
        int64_t                               personal_crate_type = 0;
        bool                                  personal_crate_in_warehouse = false;
        warehouse::Key                        personal_crate_wh_key;
        int                                   personal_crate_slot = -1;
        items::Inventory                      planned_inventory;
        warehouse::Storage                    planned_warehouse;
        std::vector<warehouse::Step>          planned_steps;
        bool                                  planned_equipment_changed = false;
        uint64_t                              crack_actor_id = 0;
        double                                crack_loot_pct = 0.0;
    };

    void on_crate_interact(Connection& conn, const world::WorldActor& actor, uint16_t zone, Clock::time_point now);
    void on_fetch_crate_data(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_pack_crate(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    void on_unpack_crate(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now);
    bool on_cracked_crate_loot_request(Connection& conn, const std::vector<repl::ItemStorageEvent>& events, Clock::time_point now);
    bool on_cracked_crate_close_loot(const protocol::emit::FIntrepidNetworkGUID& container);
    void run_crates(Connection& conn, Clock::time_point now);
    void cancel_crate_pickup(Connection* conn, const char* why);
    void leave_crates(const char* why);
    bool crate_defers_hand_over(const char* why, bool periodic);

    int64_t                crate_now_ms() const;
    double                 crowbar_loot_percent() const;
    bool                   can_use_personal_crate_station(std::string& why) const;
    svc::CrateBagsSnapshot capture_crate_bags(const items::Inventory& inv, bool with_effects) const;
    svc::CrateBagsSnapshot capture_crate_bags(const items::Inventory& inv, const warehouse::Storage& wh, bool with_effects) const;
    bool                   bags_drifted_since(const svc::CrateBagsSnapshot& before) const;
    void commit_crate_drop_local(Connection& conn, const svc::WorldCrate& crate, Clock::time_point now,
                                 bool from_db, bool drifted, bool saved_effects, bool saved_effects_non_empty);
    void commit_crate_pickup_local(Connection& conn, const svc::WorldCrate& crate,
                                   Clock::time_point now, bool from_db, bool drifted,
                                   bool saved_effects, bool saved_effects_non_empty);
    void commit_personal_crate_mutation(Connection& conn, bool is_pack, const std::string& crate_guid,
                                        items::Inventory planned_inv, warehouse::Storage planned_wh,
                                        const std::vector<warehouse::Step>& steps, bool equipment_changed,
                                        Clock::time_point now, bool from_db, bool drifted,
                                        bool saved_effects, bool saved_effects_non_empty);
    void send_personal_crate_data(Connection& conn, const std::string& crate_guid, int64_t crate_type,
                                  int64_t item_record, const std::vector<svc::PersonalCrateContent>& contents);
    void begin_unpack_personal_crate_with_contents(Connection& conn, const std::string& crate_guid,
                                                   bool in_warehouse, const warehouse::Key& wh_key, int slot,
                                                   const std::vector<svc::PersonalCrateContent>& contents,
                                                   Clock::time_point now);
    void commit_crate_crack_local(Connection& conn, const svc::WorldCrate& crate, uint64_t actor_id,
                                  double loot_pct, const std::vector<svc::PersonalCrateContent>& personal_contents,
                                  Clock::time_point now);
    void open_cracked_crate_loot(Connection& conn, const world::GroundCrateEntry& entry,
                                 const world::WorldActor& actor, Clock::time_point now);

    CrateChannel                  crate_channel_;
    std::optional<PendingCrateOp> crate_pending_;
    bool                          crate_bag_held_ = false;
    bool                          crate_left_in_flight_ = false;
    bool                          crate_undecided_ = false;
    size_t                        crate_drops_committed_ = 0;
    size_t                        crate_pickups_committed_ = 0;
    size_t                        crate_pickups_started_ = 0;
    size_t                        crate_pickups_cancelled_ = 0;
    size_t                        crate_cracks_started_ = 0;
    size_t                        crate_cracks_committed_ = 0;
    size_t                        crate_cracks_cancelled_ = 0;
    size_t                        personal_crates_fetched_ = 0;
    size_t                        personal_crates_packed_ = 0;
    size_t                        personal_crates_unpacked_ = 0;
    size_t                        personal_crates_refused_ = 0;
    size_t                        crate_logged_ = 0;
private:
