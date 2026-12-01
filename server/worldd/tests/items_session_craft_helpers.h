// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_craft_helpers.h: tailoring and vendor test helpers shared by registered items-session TUs
// ============================================================================
#pragma once

#include "items_session_ws_helpers.h"
#include "vendor/town_shops.h"

namespace tls {
inline constexpr int64_t kTailoring = 108752746993277ll;
inline constexpr int64_t kT1 = 6064630554067599401ll, kT2 = 6064630554071793706ll;
inline constexpr const char* kTax = "NodeTax.ArtisanTax.TextileMillBaseTax.ServiceTax.TailorStorefrontServiceTax";
inline constexpr int64_t kTextileMill = 6064630643963592743ll, kHideworks = 6064630643946094627ll;
inline constexpr int64_t kTextileMillAsset = 6064630656501743649ll, kHideworksAsset = 6064630656625999876ll;
inline constexpr int64_t kBackRecipe = 6064630990264729600ll, kBackItem = 6064629897568846929ll;
inline constexpr int64_t kBackTeaching = 6064632254745673788ll;
inline constexpr int64_t kChestRecipe = 6064629387023482920ll, kChestItem = 109229507958396ll;
inline constexpr int64_t kScribeRecipe = 6064632236037243106ll, kScribeTeaching = 6064632270186152031ll;
inline constexpr int64_t kArcaneBackRecipe = 6064629387023482924ll;
inline constexpr int64_t kThreadSnowdrop = 6064631879480508420ll, kThreadDaffodil = 6064631879482736645ll, kThreadLinen = 6064630417662279814ll;
inline constexpr int64_t kArtisanShirt = 6064634673789141007ll;
inline constexpr int64_t kSkinGrem = 6064630417661821030ll, kFleshloosenOil = 6064634002516934663ll;
inline constexpr int64_t kLightBack = 6064634087930659117ll, kLightChest = 6064634087927906604ll;
inline constexpr int64_t kSanctusBag = 6064629382556287782ll;
}  // namespace tls

struct TlsVendor {
    uint64_t                     id = 0;
    uint64_t                     component = 0;
    emit::FIntrepidNetworkGUID   guid;
};

svc::Character tls_character(int tier, std::vector<int64_t> taught, std::vector<svc::InventoryItem> items, const char* name = "cyb", int64_t copper = 100000, int level = 1);
void tls_apply_shops(Harness& h);
TlsVendor tls_add_vendor(Harness& h, int64_t asset, const char* name, double dx, double dy);
BunchWriter tls_purchase(const repl::VendorPurchaseCart& cart);
repl::VendorPurchaseCart tls_cart(int64_t shop, std::vector<std::pair<int64_t, int32_t>> items);
std::optional<svc::InventoryItem> tls_in_bag(const PlayerSession& s, int64_t record);
std::optional<svc::InventoryItem> tls_held(const PlayerSession& s, int64_t record);
int64_t tls_total(const PlayerSession& s, int64_t record);
svc::InventoryItem tls_stack(int slot, int64_t record, int quantity);
svc::InventoryItem tls_resource(int slot, int64_t record, int quantity);
WsStation tls_station(Harness& h, int64_t def, const char* name);

std::optional<int64_t> tlr_number(const repl::Value* v, int64_t fallback);
std::optional<repl::UnavailableList> tlr_unavailable_of(const repl::RpcCall& c);
std::vector<std::optional<repl::UnavailableList>> tlr_open_lists(const std::vector<fake::Delivered>& got, size_t from, uint32_t channel);
std::vector<int> tlr_hidden_listings(const std::optional<repl::UnavailableList>& list);
BunchWriter select_reward(int32_t index);
