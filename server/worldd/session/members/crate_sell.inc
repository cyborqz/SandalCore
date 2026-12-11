// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/crate_sell.inc: crate sell window & carried-crate sales
//  (included at the end of PlayerSession via session/members_registered.inc)
// ============================================================================
public:
    uint64_t crate_window_opens() const { return crate_window_opens_; }
    uint64_t crate_sales() const { return crate_sales_; }

private:
    int64_t crate_vendor_of(const world::WorldActor& npc) const;
    int64_t crate_node_of(const world::WorldActor& npc) const;
    bool    try_interact_crate_vendor(Connection& conn, const world::WorldActor& npc, uint16_t input_index, Clock::time_point now);
    void    open_crate_sell_window(Connection& conn, const world::WorldActor& npc, int64_t vendor_def, Clock::time_point now);
    void    on_open_crate_sell_window(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    void    sell_carried_crate(Connection& conn, const protocol::repl::VendorTransactionCart& cart, Clock::time_point now);

    uint64_t crate_window_opens_ = 0;
    uint64_t crate_sales_ = 0;
private:
