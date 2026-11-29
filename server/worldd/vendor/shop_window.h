// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  vendor/shop_window.h  (what the server owes a shop's window beyond the shop's data)
//
//  1. Shops opened by a line of a conversation.  A line that opens a shop opens it every time the player runs it: the client tells the server nothing when it closes a shop's
//     window (its only message about a window is ServerOpenVendor, which the node join dialog's purchase button sends), so the server cannot know the window it opened is gone.
//     The one thing that is the same opening is the client's own ServerOpenVendor for that shop right after the line opened it (the shop's window is answered once).
//     LineOpening remembers the line's opening for a moment, so that one follow-up request is answered silently, and nothing else is.
//
//  2. What a refused purchase shows the player.  The vendor window checks a cart itself before it sends it (UVendorMenu::HandlePurchaseConfirmed): when the check fails it shows a
//     message at the player's screen and sends nothing.  The message is picked by the check's result code: 2 InsufficientFunds, 3 NotEnoughStorageSpace, 4
//     NotEnoughStorageSpaceChange, anything else VendorError.  When the window lets a cart through and the server refuses it, the server shows the same message in the same way:
//     a callout of type 10 (what the window makes its own message as) at the size the window uses.  There is no server-to-client call for it: the client has no vendor result
//     RPC, and a callout is how the server shows a message.
//
//  Pure logic: no session, no sockets.
// ============================================================================
#pragma once

#include <chrono>
#include <cstdint>

namespace aoc::worldd::vendor {


class LineOpening {
public:
    using Clock = std::chrono::steady_clock;

    /// How long after a line opened a shop the client's request for the same shop (same shopkeeper, same shop) still counts as that opening.
    static constexpr std::chrono::milliseconds kFollowUp{2000};

    /// A line of the conversation with `actor` opened the shop `def` at `now`.
    void line_opened(uint64_t actor, int64_t def, Clock::time_point now) {
        actor_ = actor;
        def_ = def;
        at_ = now;
        pending_ = true;
    }

    /// The client asks for the shop `def` of `actor`.  True once, and only when a line opened exactly that shop of that shopkeeper within kFollowUp: the request is the same
    /// opening and is not answered again.  Any request ends the wait, so a second one (the player pressed the purchase button again) opens the shop.
    bool take_follow_up(uint64_t actor, int64_t def, Clock::time_point now) {
        const bool same = pending_ && actor_ == actor && def_ == def && now >= at_ && now - at_ <= kFollowUp;
        pending_ = false;
        return same;
    }

    /// Nothing is waited for any more (another window opened, the character died).
    void clear() { pending_ = false; }

    bool pending() const { return pending_; }

private:
    uint64_t          actor_ = 0;
    int64_t           def_ = 0;
    Clock::time_point at_{};
    bool              pending_ = false;
};



/// The window's result codes for a refused cart (the codes the client's message function reads).
enum class PurchaseRefusal : uint8_t {
    Unknown = 1,                 // VendorError: any reason the player cannot be told more about (the listing is not sold, the shop is not open, ...)
    InsufficientFunds = 2,       // the player cannot pay the cart (money, or Glint)
    NotEnoughStorage = 3,        // the goods do not fit the bags
    NotEnoughStorageForChange = 4,
};

/// The message the client shows for `r`, word for word.
inline const char* purchase_refusal_text(PurchaseRefusal r) {
    switch (r) {
        case PurchaseRefusal::InsufficientFunds: return "You do not have enough currency to purchase this cart.";
        case PurchaseRefusal::NotEnoughStorage: return "You do not have enough storage to purchase this cart.";
        case PurchaseRefusal::NotEnoughStorageForChange: return "You do not have enough storage to hold item currency change.";
        case PurchaseRefusal::Unknown: break;
    }
    return "An unknown error has occurred.";
}

/// The callout type and point size the window makes its own message with (an FCalloutQueueInfo with the type set to 10 and the size left at the default 72).
inline constexpr int32_t kPurchaseRefusalCalloutType = 10;
inline constexpr int32_t kPurchaseRefusalPointSize = 72;

}  // namespace aoc::worldd::vendor
