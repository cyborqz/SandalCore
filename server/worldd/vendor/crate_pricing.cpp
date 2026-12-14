// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  vendor/crate_pricing.cpp
//
//  See crate_pricing.h.
// ============================================================================
#include "vendor/crate_pricing.h"

#include "stats/stat_engine.h"

#include <nlohmann/json.hpp>
#include <sqlite3.h>
#include <zlib.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace aoc::worldd::vendor {

namespace {

constexpr CrateVendorIcdInfo kCrateVendorIcds[] = {
    {6064633962143220779ll, 6064634103419175033ll, 6064634127687352350ll, kVendorMarketCommodities, kVendorMarketCommodities, true},
    {6064633962143220786ll, 6064634103382540406ll, 6064634127567945755ll, kVendorCitizenCommodities, kVendorCitizenCommodities, true},
    {6064633962143220607ll, 6064634103391256695ll, 6064634127623782428ll, kVendorGuildCommodities, kVendorGuildCommodities, true},
    {6064633962143220788ll, 6064634103422255226ll, 6064634127704064031ll, kVendorNodeCommodities, kVendorNodeCommodities, true},
    {6064633962143220784ll, 6064634103400169592ll, 6064634127676080157ll, kVendorHarborCommodities, kVendorHarborCommodities, true},
    {6064633962143220760ll, 6064634103425269883ll, 6064634127708192800ll, kVendorSmugglersCommodities, kVendorSmugglersCommodities, true},
    {6064634556897820845ll, 6064634694382323005ll, 6064634556881961131ll, kVendorStarterCommodities, kVendorStarterCommodities, true},
    {kIcdHarborSportfishing, kPidHarborSportfishingSell, kPidHarborSportfishingLures, kVendorHarborSportfishing, kVendorHarborSportfishingLures, false},
};

class FishCrateExprHost final : public stats::ExprHost {
public:
    double weight_kg = 0.0;
    double length_cm = 0.0;

    double host_fn(int fn, const std::string&, const double*, int) override {
        if (fn == stats::kHostFishWeight) return weight_kg;
        if (fn == stats::kHostFishLength) return length_cm;
        return 0.0;
    }
};

constexpr double kDistanceFactorNumerator = 44.80716915;
constexpr double kDistanceFactorDenominator = 805.1997224;
constexpr double kStarterSofteningThresholdCm = 250000.0;
constexpr double kStarterSofteningSlope = 0.3;

bool gunzip_blob(const unsigned char* data, size_t size, std::string& out) {
    if (!data || size == 0) return false;
    if (size < 2 || data[0] != 0x1f || data[1] != 0x8b) {
        out.assign(reinterpret_cast<const char*>(data), size);
        return true;
    }
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK) return false;
    zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(data));
    zs.avail_in = static_cast<uInt>(size);
    char buf[4096];
    out.clear();
    int rc = Z_OK;
    while (rc == Z_OK) {
        zs.next_out = reinterpret_cast<Bytef*>(buf);
        zs.avail_out = static_cast<uInt>(sizeof(buf));
        rc = inflate(&zs, 0);
        const size_t produced = sizeof(buf) - zs.avail_out;
        if (produced > 0) out.append(buf, produced);
        if (out.size() > 4 * 1024 * 1024) {
            inflateEnd(&zs);
            return false;
        }
    }
    inflateEnd(&zs);
    return rc == Z_STREAM_END;
}

int64_t parse_eval_equation_guid(std::string_view expr) {
    // Expected form: EvalE($#7180619218012719533:6064633985267335174$)
    const size_t colon = expr.find(':');
    if (colon == std::string_view::npos) return 0;
    size_t pos = colon + 1;
    int64_t value = 0;
    bool any = false;
    while (pos < expr.size() && expr[pos] >= '0' && expr[pos] <= '9') {
        any = true;
        value = value * 10 + (expr[pos] - '0');
        ++pos;
    }
    return any ? value : 0;
}

int64_t region_from_name_prefix(const std::string& name) {
    if (name.rfind("Verra_ANV_", 0) == 0) return kRegionAnvils;
    if (name.rfind("Verra_JUN_", 0) == 0) return kRegionJungle;
    if (name.rfind("Verra_RVR_", 0) == 0) return kRegionRiverlands;
    if (name.rfind("Verra_SAN_", 0) == 0) return kRegionSandsquall;
    if (name.rfind("Verra_TUR_", 0) == 0) return kRegionTurquoiseSea;
    if (name.find("Bucktown") != std::string::npos) return kRegionBucktown;
    if (name.find("Justopolis") != std::string::npos) return kRegionJustopolis;
    return 0;
}

}  // namespace

bool is_construction_crate_vendor(int64_t vendor_def) {
    return vendor_def == kVendorConstructionCrates;
}

bool is_commodity_crate_vendor(int64_t vendor_def) {
    switch (vendor_def) {
        case kVendorMarketCommodities:
        case kVendorCitizenCommodities:
        case kVendorGuildCommodities:
        case kVendorNodeCommodities:
        case kVendorHarborCommodities:
        case kVendorSmugglersCommodities:
        case kVendorStarterCommodities:
            return true;
        default:
            return false;
    }
}

bool is_sportfishing_vendor(int64_t vendor_def) {
    return vendor_def == kVendorHarborSportfishing;
}

bool is_crate_vendor(int64_t vendor_def) {
    return is_commodity_crate_vendor(vendor_def) || is_sportfishing_vendor(vendor_def);
}

bool is_sportfish_crate_tags(const std::set<std::string>& lower_tags) {
    return lower_tags.count("item.crate.sportfish") != 0;
}

double parse_fish_custom_data(const std::vector<svc::ItemCustomData>& custom_data, uint8_t type) {
    for (const svc::ItemCustomData& d : custom_data) {
        if (d.type != type) continue;
        size_t first = 0;
        while (first < d.text.size() && std::isspace(static_cast<unsigned char>(d.text[first]))) ++first;
        size_t last = d.text.size();
        while (last > first && std::isspace(static_cast<unsigned char>(d.text[last - 1]))) --last;
        if (first >= last) return 0.0;
        const std::string trimmed = d.text.substr(first, last - first);
        bool saw_digit = false;
        bool saw_dot = false;
        bool valid = true;
        for (const char ch : trimmed) {
            if (ch >= '0' && ch <= '9') {
                saw_digit = true;
            } else if (ch == '.' && !saw_dot) {
                saw_dot = true;
            } else {
                valid = false;
                break;
            }
        }
        if (!valid || !saw_digit) return 0.0;
        char* end = nullptr;
        const double val = std::strtod(trimmed.c_str(), &end);
        if (end != trimmed.c_str() + trimmed.size() || !std::isfinite(val) || val < 0.0) return 0.0;
        return val;
    }
    return 0.0;
}

bool is_construction_crate_tags(const std::set<std::string>& lower_tags) {
    return lower_tags.count("item.crate.construction") != 0 ||
           lower_tags.count("item.crate.commodity.construction") != 0;
}

const CrateVendorIcdInfo* crate_vendor_icd_info(int64_t icd_guid) {
    for (const CrateVendorIcdInfo& e : kCrateVendorIcds) {
        if (e.icd == icd_guid) return &e;
    }
    return nullptr;
}

int64_t crate_vendor_icd_for_shop(int64_t shop_vendor) {
    if (shop_vendor == 0) return 0;
    for (const CrateVendorIcdInfo& e : kCrateVendorIcds) {
        if (e.shop_vendor == shop_vendor) return e.icd;
    }
    return 0;
}

int64_t sell_crate_pid_for_icd(int64_t icd_guid) {
    const CrateVendorIcdInfo* info = crate_vendor_icd_info(icd_guid);
    return info ? info->sell_pid : 0;
}

int64_t crate_vendor_for_icd(int64_t icd_guid) {
    const CrateVendorIcdInfo* info = crate_vendor_icd_info(icd_guid);
    return info ? info->vendor : 0;
}

int64_t resolve_crate_currency_tier(const content::ItemSaleFacts& facts, int64_t quality, int64_t preferred_tier) {
    const int rarity = facts.rarity_of(quality);
    if (preferred_tier > 0 &&
        (facts.values.count({rarity, preferred_tier}) != 0 || facts.value_expr_programs.count({rarity, preferred_tier}) != 0)) {
        return preferred_tier;
    }
    int64_t first = 0;
    for (const auto& [key, price] : facts.values) {
        if (key.first != rarity) continue;
        if (key.second == items::kMoneyTier) return items::kMoneyTier;
        if (first == 0) first = key.second;
    }
    for (const auto& [key, prog] : facts.value_expr_programs) {
        if (key.first != rarity) continue;
        if (key.second == items::kMoneyTier) return items::kMoneyTier;
        if (first == 0) first = key.second;
    }
    return first;
}

bool is_commodity_crate_tags(const std::set<std::string>& lower_tags) {
    static constexpr const char* kCommodityTags[] = {
        "item.crate.commodity.market",
        "item.crate.commodity.node",
        "item.crate.commodity.citizen",
        "item.crate.commodity.guild",
        "item.crate.commodity.harbor",
        "item.crate.commodity.starter",
    };
    for (const char* tag : kCommodityTags) {
        if (lower_tags.count(tag) != 0) return true;
    }
    return false;
}

bool is_starter_commodity_tags(const std::set<std::string>& lower_tags) {
    return lower_tags.count("item.crate.commodity.starter") != 0;
}

EconomicRegionMap load_economic_regions(const std::string& content_db_path) {
    EconomicRegionMap out;
    if (content_db_path.empty()) return out;
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(content_db_path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        return out;
    }
    struct Closer {
        sqlite3* db;
        ~Closer() { sqlite3_close(db); }
    } closer{db};

    sqlite3_stmt* st = nullptr;
    const char* sql = "SELECT guid, data FROM record WHERE schema = 'ZOIRecordBase'";
    if (sqlite3_prepare_v2(db, sql, -1, &st, nullptr) != SQLITE_OK) return out;
    struct StmtCloser {
        sqlite3_stmt* s;
        ~StmtCloser() { sqlite3_finalize(s); }
    } stmt_closer{st};

    while (sqlite3_step(st) == SQLITE_ROW) {
        const int64_t zoi_guid = sqlite3_column_int64(st, 0);
        const void* blob = sqlite3_column_blob(st, 1);
        const int bytes = sqlite3_column_bytes(st, 1);
        if (!blob || bytes <= 0) continue;
        std::string json_text;
        if (!gunzip_blob(static_cast<const unsigned char*>(blob), static_cast<size_t>(bytes), json_text)) continue;
        const auto parsed = nlohmann::json::parse(json_text, nullptr, false);
        if (parsed.is_discarded() || !parsed.is_object()) continue;
        const auto it = parsed.find("EconomicRegionTableId");
        if (it == parsed.end() || !it->is_object()) continue;
        const auto g = it->find("Guid");
        if (g == it->end()) continue;
        int64_t region_guid = 0;
        if (g->is_number_integer()) {
            region_guid = g->get<int64_t>();
        } else if (g->is_string()) {
            try {
                region_guid = std::stoll(g->get<std::string>());
            } catch (...) {
                region_guid = 0;
            }
        }
        if (region_guid > 0) out[zoi_guid] = region_guid;
    }
    return out;
}

int64_t region_of_node(const world::CityNodes* nodes, const EconomicRegionMap* regions, int64_t node_guid) {
    if (!nodes || node_guid <= 0) return 0;
    const world::CityNodeInfo* info = nodes->by_guid(node_guid);
    if (!info) return 0;
    if (regions && info->zoi_guid > 0) {
        if (const auto it = regions->find(info->zoi_guid); it != regions->end()) return it->second;
    }
    return region_from_name_prefix(info->name);
}

double economic_region_multiplier(int64_t origin_region, int64_t dest_region) {
    if (origin_region <= 0 || dest_region <= 0 || origin_region == dest_region) return 1.0;

    // Asymmetric Playground test regions.
    if (origin_region == kRegionBucktown && dest_region == kRegionJustopolis) return 3.0;
    if (origin_region == kRegionJustopolis && dest_region == kRegionBucktown) return 5.0;

    // Symmetric Verra 5x5 regional trade matrix.
    const int64_t a = std::min(origin_region, dest_region);
    const int64_t b = std::max(origin_region, dest_region);
    if (a == kRegionAnvils && b == kRegionJungle) return 1.4;
    if (a == kRegionAnvils && b == kRegionRiverlands) return 1.4;
    if (a == kRegionAnvils && b == kRegionSandsquall) return 1.6;
    if (a == kRegionAnvils && b == kRegionTurquoiseSea) return 1.2;
    if (a == kRegionJungle && b == kRegionRiverlands) return 1.2;
    if (a == kRegionJungle && b == kRegionSandsquall) return 1.4;
    if (a == kRegionJungle && b == kRegionTurquoiseSea) return 1.2;
    if (a == kRegionRiverlands && b == kRegionSandsquall) return 1.2;
    if (a == kRegionRiverlands && b == kRegionTurquoiseSea) return 1.2;
    if (a == kRegionSandsquall && b == kRegionTurquoiseSea) return 1.4;
    return 1.0;
}

double turnin_curve_multiplier(int32_t turnin_count) {
    if (turnin_count <= 25) return 1.2;
    if (turnin_count <= 100) return 1.0;
    if (turnin_count <= 250) return 0.8;
    if (turnin_count <= 500) return 0.5;
    if (turnin_count <= 1000) return 0.3;
    return 0.1;
}

double commodity_price_multiplier(const CrateQuoteInput& in, const std::set<std::string>& lower_tags, double base_value, int64_t equation_guid) {
    const bool is_starter_eq = (equation_guid == kEqStarterCommoditySellPriceMult);
    if (!is_starter_eq && !is_commodity_crate_tags(lower_tags)) return 1.0;

    const world::CityNodeInfo* src = (in.nodes && in.origin_node_guid > 0) ? in.nodes->by_guid(in.origin_node_guid) : nullptr;
    const world::CityNodeInfo* dst = (in.nodes && in.dest_node_guid > 0) ? in.nodes->by_guid(in.dest_node_guid) : nullptr;

    // Same-node turn-in penalty (and safe fallback when origin or destination node cannot be resolved).
    if (!src || !dst || src->guid == dst->guid) {
        return base_value < 10.0 ? 1.0 : 0.1;
    }

    const double dx = dst->x - src->x;
    const double dy = dst->y - src->y;
    const double dz = dst->z - src->z;
    double distance_cm = std::sqrt(dx * dx + dy * dy + dz * dz);

    // Distance softening above 250,000 cm belongs strictly to the dedicated StarterCommodities equation
    // (6064634692817518593); Commodity_Sell_PriceMult (6064633985267335174) uses raw 3D distance directly
    // and clamps starter crates to [1.0, 1.2].
    if (is_starter_eq && distance_cm > kStarterSofteningThresholdCm) {
        distance_cm = ((distance_cm - kStarterSofteningThresholdCm) * kStarterSofteningSlope) + kStarterSofteningThresholdCm;
    }

    const double distance_mult = (distance_cm / 100.0 / 2.0 / 60.0) * kDistanceFactorNumerator / kDistanceFactorDenominator;
    const int64_t origin_region = region_of_node(in.nodes, in.regions, src->guid);
    const int64_t dest_region = region_of_node(in.nodes, in.regions, dst->guid);
    const double region_mult = economic_region_multiplier(origin_region, dest_region);
    const double turnin_mult = turnin_curve_multiplier(in.turnin_count);
    const double raw_mult = distance_mult * region_mult * turnin_mult;

    if (is_starter_eq) return std::clamp(raw_mult, 1.0, 1.5);
    if (is_starter_commodity_tags(lower_tags)) return std::clamp(raw_mult, 1.0, 1.2);
    return raw_mult;
}

SaleQuote quote_crate_sale(const content::VendorData& vendor_data, const content::ItemSaleFacts& facts, const CrateQuoteInput& in) {
    SaleQuote q;
    const auto refuse = [&](std::string why) {
        q.ok = false;
        q.refusal = std::move(why);
        q.unit = q.total = 0;
        return q;
    };
    if (is_construction_crate_vendor(in.vendor_def) || is_construction_crate_tags(facts.tags)) {
        return refuse("construction crates are for building construction and cannot be sold");
    }
    const auto def = vendor_data.defs.find(in.vendor_def);
    if (def == vendor_data.defs.end()) return refuse("the crate vendor " + std::to_string(in.vendor_def) + " is not in the data");
    std::string why;
    if (!is_sellable(vendor_data, def->second, in.item_record_id, facts, why)) return refuse(why);

    const int64_t currency_tier = in.currency_tier > 0 ? in.currency_tier : resolve_crate_currency_tier(facts, in.quality);
    const int rarity = facts.rarity_of(in.quality);
    double v = 0.0;
    if (const auto base = facts.values.find({rarity, currency_tier}); base != facts.values.end()) {
        v = static_cast<double>(base->second);
    } else if (const auto expr_it = facts.value_expr_programs.find({rarity, currency_tier}); expr_it != facts.value_expr_programs.end()) {
        if (!in.stat_bundle) return refuse("the crate pricing program has no stat bundle");
        stats::StatInputs si;
        si.level = std::clamp(in.character_level, 1, stats::kMaxLevel);
        stats::StatState st;
        stats::StatResult sr;
        sr.values.assign(in.stat_bundle->stats.size(), 0.0);
        stats::ExprEvaluator eval(*in.stat_bundle, si, st, sr);
        if (!eval.ok()) return refuse("the crate pricing evaluator failed: " + eval.error());
        FishCrateExprHost host;
        // Narrow parsed fish measures through float32 to match client crate-sell preview arithmetic to the single copper.
        host.weight_kg = (std::isfinite(in.fish_weight_kg) && in.fish_weight_kg >= 0.0)
                             ? static_cast<double>(static_cast<float>(in.fish_weight_kg))
                             : 0.0;
        host.length_cm = (std::isfinite(in.fish_length_cm) && in.fish_length_cm >= 0.0)
                             ? static_cast<double>(static_cast<float>(in.fish_length_cm))
                             : 0.0;
        double raw = 0.0;
        std::string eval_err;
        if (!eval.eval(expr_it->second, host, raw, eval_err)) {
            return refuse("the crate pricing formula failed: " + eval_err);
        }
        if (eval.faults() > 0 || !std::isfinite(raw) || raw < 0.0 || raw > 1e15) {
            return refuse("the crate pricing formula gave no valid price");
        }
        v = std::ceil(raw);
    } else {
        return refuse("the crate has no value in that currency at its rarity");
    }

    PriceFacts f;
    f.rarity = rarity;
    f.quality = in.quality;
    f.character_level = in.character_level;
    f.tags = &facts.tags;
    f.eval_expression = [&](const std::string& expr, double current_value, double& out) -> bool {
        const int64_t eq = parse_eval_equation_guid(expr);
        if (eq == kEqCommoditySellPriceMult || eq == kEqStarterCommoditySellPriceMult) {
            out = commodity_price_multiplier(in, facts.tags, current_value, eq);
            return true;
        }
        return false;
    };

    if (!apply_chain(vendor_data, def->second.modifiers, kSellBit, currency_tier, f, v, why)) return refuse(why);
    const double rounded = std::ceil(std::max(v, 0.0));
    if (!(rounded < 1e15)) return refuse("the crate payout is out of range");
    q.unit = static_cast<int64_t>(rounded);
    q.total = q.unit;
    q.ok = true;
    return q;
}

protocol::repl::PlayerCommodityCostsPerNode build_commodity_costs_per_node(
    const content::VendorData& vendor_data,
    const content::ItemSaleFacts* facts,
    const CrateQuoteInput& base_input,
    const std::function<int32_t(int64_t node_guid)>& turnins_at_node) {
    protocol::repl::PlayerCommodityCostsPerNode out;
    if (!base_input.nodes) return out;

    const int64_t resolved_tier = base_input.currency_tier > 0
                                      ? base_input.currency_tier
                                      : (facts ? resolve_crate_currency_tier(*facts, base_input.quality) : 0);

    bool saw_dest = false;
    auto add_node = [&](int64_t node_guid) {
        if (node_guid == base_input.dest_node_guid) saw_dest = true;
        protocol::repl::NodeCommodityCost entry;
        entry.node_guid = node_guid;
        if (facts && base_input.item_record_id > 0 && resolved_tier > 0) {
            CrateQuoteInput node_in = base_input;
            node_in.currency_tier = resolved_tier;
            node_in.dest_node_guid = node_guid;
            node_in.turnin_count = turnins_at_node ? turnins_at_node(node_guid) : base_input.turnin_count;
            const SaleQuote quote = quote_crate_sale(vendor_data, *facts, node_in);
            if (quote.ok) {
                entry.currencies.push_back({
                    resolved_tier,
                    protocol::repl::kCommodityCurrencyTypeId,
                    quote.total,
                });
            }
        }
        out.nodes.push_back(std::move(entry));
    };

    for (const world::CityNodeInfo& n : base_input.nodes->nodes()) {
        if (n.levelable) add_node(n.guid);
    }
    if (base_input.dest_node_guid > 0 && !saw_dest && base_input.nodes->by_guid(base_input.dest_node_guid)) {
        add_node(base_input.dest_node_guid);
    }
    return out;
}

}  // namespace aoc::worldd::vendor
