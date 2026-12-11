// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/sites.inc: PlayerSession members for the building sites' scaffolds (session/player_sites.cpp)
//  Included at the end of PlayerSession (session/members_registered.inc); sets its own public: and private:.
// ============================================================================
public:
    /// A use of a scaffold is running (the 4.5 s channel of the crate's contribution).
    bool   site_channel_active() const { return site_channel_.active; }
    /// Uses begun, finished (the crate was offered to the plot), refused for a reason told to the player, and cancelled while they ran.
    size_t site_uses_started() const { return site_uses_started_; }
    size_t site_uses_finished() const { return site_uses_finished_; }
    size_t site_uses_refused() const { return site_uses_refused_; }
    size_t site_uses_cancelled() const { return site_uses_cancelled_; }

private:
    struct SiteChannel {
        bool                                  active = false;
        uint64_t                              actor_id = 0;
        int64_t                               node = 0;
        int64_t                               plot = 0;
        int64_t                               crate_item = 0;   // the crate on his back when the use began
        protocol::emit::FIntrepidNetworkGUID  actor_guid;
        Clock::time_point                     end{};
        double                                start_x = 0.0;
        double                                start_y = 0.0;
    };

    /// A click on a building site's scaffold (ServerInteractWithInteractableComponent on its InteractableComponent): checks the use, and begins the channel.
    void on_site_interact(Connection& conn, const world::WorldActor& actor, Clock::time_point now);
    /// Drives the channel: a step away or another channel cancels it, its end gives the crate to the plot.
    void run_sites(Connection& conn, Clock::time_point now);
    /// Ends a running use with no gift (the client's bar and montage end with the channel); `notice` (may be null) is told to the player.
    void cancel_site_use(Connection* conn, const char* why, const char* notice = nullptr);
    /// Why the character cannot give the crate on his back to the plot now: the line to tell him; null when it can.
    const char* site_refusal(int64_t node, int64_t plot) const;

    SiteChannel site_channel_;
    size_t      site_uses_started_ = 0, site_uses_finished_ = 0, site_uses_refused_ = 0, site_uses_cancelled_ = 0, site_logged_ = 0;
private:
