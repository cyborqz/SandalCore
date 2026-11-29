// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/vendor_window.inc: the members of PlayerSession for the shop windows a conversation opens and for a refused purchase (session/player_vendors.cpp,
//  vendor/shop_window.h)
//  (included at the end of the class by session/members_registered.inc)
// ============================================================================
private:
    /// The shop a conversation line opened last, for the client's own request that follows it (the same opening, answered once).
    vendor::LineOpening vendor_line_opening_;
    /// A refused shop purchase: counted, logged, the bags told again, and the player told why with the message the vendor window shows for that reason.
    void refuse_vendor_purchase(Connection& conn, const char* what, const std::string& why, vendor::PurchaseRefusal reason, Clock::time_point now);
    /// The message of `reason` at the player's screen (a callout of the vendor window's own type), taken off after a few seconds.
    void show_purchase_refusal(Connection& conn, vendor::PurchaseRefusal reason, Clock::time_point now);
public:
    /// How many refused purchases told the player why (a test counts them), and the last message shown.
    size_t vendor_refusals_shown() const { return vendor_refusals_shown_; }
    const std::string& vendor_refusal_last() const { return vendor_refusal_last_; }
private:
    size_t      vendor_refusals_shown_ = 0;
    std::string vendor_refusal_last_;
