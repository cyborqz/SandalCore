// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  vendor/crate_pricing.h
//
//  Pure C++ pricing, vendor-routing, and economic-region rules for selling
//  trade (commodity) crates. Construction crates are strictly for building
//  construction and are refused on all sale paths. Both the crate sell
//  window preview (ClientOpenCrateSellWindow) and actual crate sales
//  (ServerHandleVendorTransaction) call quote_crate_sale() so preview and
//  payout agree to the unit.
// ============================================================================
#pragma once

#include "content/content_db.h"
#include "items/currency.h"
#include "protocol/repl/codecs/commodity_codec.h"
#include "stats/stat_program.h"
#include "svc/services.h"
#include "vendor/sell_rules.h"
#include "world/city_nodes.h"

#include <cstdint>
#include <functional>
#include <map>
#include <set>
#include <string>

namespace aoc::worldd::vendor {

/// VendorDef Guids for construction, commodity, and sportfishing crate vendors.
inline constexpr int64_t kVendorConstructionCrates = 6064634121637789864ll;
inline constexpr int64_t kVendorMarketCommodities = 6064630016858259465ll;
inline constexpr int64_t kVendorCitizenCommodities = 6064633895717502981ll;
inline constexpr int64_t kVendorGuildCommodities = 6064632982834118659ll;
inline constexpr int64_t kVendorNodeCommodities = 6064633895722090503ll;
inline constexpr int64_t kVendorHarborCommodities = 6064633895724384265ll;
inline constexpr int64_t kVendorSmugglersCommodities = 6064633895726874635ll;
inline constexpr int64_t kVendorStarterCommodities = 6064634551788830721ll;
inline constexpr int64_t kVendorHarborSportfishing = 6064634522702905374ll;
inline constexpr int64_t kVendorHarborSportfishingLures = 6064634527711821826ll;

/// Dedicated InteractableComponentDef Guids for Construction Crate Vendor, Storage Clerk, and Harbor Sportfishing Vendor.
/// Storage Clerks (Node_Storage_NPC) only open warehouse/dialogue and are NOT crate vendors.
inline constexpr int64_t kIcdConstructionCrateVendor = 6064634121653977259ll;
inline constexpr int64_t kIcdStorageClerk = 6064633962143219773ll;
inline constexpr int64_t kIcdHarborSportfishing = 6064634522695893019ll;
inline constexpr int64_t kPidHarborSportfishingSell = 6064634522698383388ll;
inline constexpr int64_t kPidHarborSportfishingLures = 6064634527709003776ll;

/// Full per-ICD metadata for the 7 three-input Commodity Vendors ([0] Sell Crate, [1] Inventory, [2] OpenDialogueV2)
/// and the 2-input Harbor Sportfishing Vendor ([0] Sell Crate, [1] Harbor_Sportfishing_Lures, has_dialogue = false).
struct CrateVendorIcdInfo {
    int64_t icd = 0;
    int64_t sell_pid = 0;
    int64_t inventory_pid = 0;
    int64_t vendor = 0;       // OpenCrateSellWindow VendorDef (zone 0)
    int64_t shop_vendor = 0;  // OpenCustomVendorWindow VendorDef (zone 1)
    bool    has_dialogue = true;
};

/// EconomicRegionTableRecordBase Guids (Verra's five regions + Playground regions).
inline constexpr int64_t kRegionAnvils = 6064633894854918144ll;
inline constexpr int64_t kRegionJungle = 6064633895159791616ll;
inline constexpr int64_t kRegionRiverlands = 6064633895160512513ll;
inline constexpr int64_t kRegionSandsquall = 6064633895160840194ll;
inline constexpr int64_t kRegionTurquoiseSea = 6064633895232077828ll;
inline constexpr int64_t kRegionBucktown = 6064632428007260180ll;
inline constexpr int64_t kRegionJustopolis = 6064632428004311059ll;

/// Equation record Guids referenced by commodity vendor price modifiers.
inline constexpr int64_t kEqCommoditySellPriceMult = 6064633985267335174ll;
inline constexpr int64_t kEqStarterCommoditySellPriceMult = 6064634692817518593ll;

/// True when `vendor_def` is one of the sellable crate buyers (the seven commodity crate buyers plus Harbor_Sportfishing_Vendor).
/// Node_Vendor_ConstructionCrates is NOT sellable; construction crates are for building sites only.
bool is_crate_vendor(int64_t vendor_def);

/// True when `vendor_def` is the legacy Node_Vendor_ConstructionCrates record (refused for sales).
bool is_construction_crate_vendor(int64_t vendor_def);

/// True when `vendor_def` is one of the seven commodity crate buyers (false for Harbor_Sportfishing_Vendor: no commodity_turnins).
bool is_commodity_crate_vendor(int64_t vendor_def);

/// True when `vendor_def` is Harbor_Sportfishing_Vendor (flat 1.0x Copper payout, zero commodity turn-in tracking).
bool is_sportfishing_vendor(int64_t vendor_def);

/// True when the item's lower-case tags identify a sportfish crate (Item.Crate.Sportfish).
bool is_sportfish_crate_tags(const std::set<std::string>& lower_tags);

/// Parses a non-negative plain numeric fish measure (e.g. FishLength = 6 cm, FishWeight = 7 kg) from item custom_data; returns 0.0 when absent or non-numeric.
double parse_fish_custom_data(const std::vector<svc::ItemCustomData>& custom_data, uint8_t type);

/// True when the item's lower-case tags identify a construction crate (not sellable).
bool is_construction_crate_tags(const std::set<std::string>& lower_tags);

/// Returns full ICD metadata for a dedicated crate/commodity vendor ICD, or nullptr for any other ICD (including Storage Clerk).
const CrateVendorIcdInfo* crate_vendor_icd_info(int64_t icd_guid);

/// Returns the dedicated crate/commodity vendor ICD whose Tab 1 shop is `shop_vendor`, or 0 if none.
int64_t crate_vendor_icd_for_shop(int64_t shop_vendor);

/// Returns the Sell-Crate PlayerInteractionDef Guid for a dedicated crate/commodity vendor ICD, or 0 for any other ICD.
int64_t sell_crate_pid_for_icd(int64_t icd_guid);

/// Returns the VendorDef Guid corresponding to a dedicated crate/commodity vendor ICD, or 0 for any other ICD.
int64_t crate_vendor_for_icd(int64_t icd_guid);

/// True when the item's lower-case tags identify a distance-priced commodity crate.
bool is_commodity_crate_tags(const std::set<std::string>& lower_tags);

/// True when the item's lower-case tags identify a starter commodity crate (clamped under Commodity_Sell_PriceMult).
bool is_starter_commodity_tags(const std::set<std::string>& lower_tags);

/// Resolves the crate's selling currency tier Guid from ItemSaleFacts at `quality`
/// (preferring `preferred_tier` when present, else returning the crate's configured selling tier, or 0 if none).
int64_t resolve_crate_currency_tier(const content::ItemSaleFacts& facts, int64_t quality, int64_t preferred_tier = 0);

/// Map from ZOIRecordBase Guid to its EconomicRegionTableRecordBase Guid.
using EconomicRegionMap = std::map<int64_t, int64_t>;

/// Reads ZOIRecordBase -> EconomicRegionTableId.Guid from content.db's `record` table.
/// Returns an empty map when the table is absent (e.g., synthetic test fixtures); region_of_node() falls back to node-name prefixes.
EconomicRegionMap load_economic_regions(const std::string& content_db_path);

/// Resolves a CityNode's economic region Guid via `regions` (by ZOI Guid), falling back to standard Verra/Playground node-name prefixes.
int64_t region_of_node(const world::CityNodes* nodes, const EconomicRegionMap* regions, int64_t node_guid);

/// Economic region multiplier between an origin economic region and a destination economic region (1.0 for same or unknown region).
double economic_region_multiplier(int64_t origin_region, int64_t dest_region);

/// Crate_TurnIn_Mult step curve (constant segments):
///   0..25 -> 1.2, 26..100 -> 1.0, 101..250 -> 0.8, 251..500 -> 0.5, 501..1000 -> 0.3, 1001+ -> 0.1.
double turnin_curve_multiplier(int32_t turnin_count);

/// Inputs for pricing one carried crate sale.
struct CrateQuoteInput {
    int64_t                         vendor_def = 0;
    int64_t                         item_record_id = 0;
    int64_t                         quality = 1;
    int64_t                         origin_node_guid = 0;
    int64_t                         dest_node_guid = 0;
    int32_t                         turnin_count = 0;
    int                             character_level = 1;
    int64_t                         currency_tier = 0;   // 0 resolves from ItemSaleFacts at quality
    const world::CityNodes*         nodes = nullptr;
    const EconomicRegionMap*        regions = nullptr;
    double                          fish_weight_kg = 0.0;
    double                          fish_length_cm = 0.0;
    const stats::StatBundle*        stat_bundle = nullptr;
};

/// Evaluates Commodity_Sell_PriceMult (or StarterCommodities variant) directly for the given context.
double commodity_price_multiplier(const CrateQuoteInput& in, const std::set<std::string>& lower_tags, double base_value, int64_t equation_guid);

/// Pure crate sale pricer shared by ClientOpenCrateSellWindow and ServerHandleVendorTransaction (op 2).
/// Validates vendor sell filters and applies the vendor's full modifier chain with ceil(max(v, 0.0)) rounding.
SaleQuote quote_crate_sale(const content::VendorData& vendor_data, const content::ItemSaleFacts& facts, const CrateQuoteInput& in);

/// Builds FPlayerCommodityCostsPerNode across every levelable node (plus `dest_node_guid` if non-levelable)
/// by calling quote_crate_sale() for each node, guaranteeing 1-copper preview/payout parity.
protocol::repl::PlayerCommodityCostsPerNode build_commodity_costs_per_node(
    const content::VendorData& vendor_data,
    const content::ItemSaleFacts* facts,
    const CrateQuoteInput& base_input,
    const std::function<int32_t(int64_t node_guid)>& turnins_at_node);

}  // namespace aoc::worldd::vendor
