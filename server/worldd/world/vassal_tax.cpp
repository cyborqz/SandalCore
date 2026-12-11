// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/vassal_tax.cpp (see vassal_tax.h)
// ============================================================================
#include "world/vassal_tax.h"

#include "world/node_constants.h"

#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace aoc::worldd::world {

namespace {
struct Db {
    sqlite3* db = nullptr;
    ~Db() {
        if (db) sqlite3_close(db);
    }
};
struct Stmt {
    sqlite3_stmt* s = nullptr;
    ~Stmt() {
        if (s) sqlite3_finalize(s);
    }
};
constexpr uint32_t kWhole = 1'000'000;   // parts per million
}  // namespace

std::optional<VassalshipRules> VassalshipRules::load(const std::string& content_db_path, std::string& error) {
    Db db;
    if (sqlite3_open_v2(content_db_path.c_str(), &db.db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        error = "cannot open " + content_db_path + ": " + (db.db ? sqlite3_errmsg(db.db) : "out of memory");
        return std::nullopt;
    }
    Stmt st;
    if (sqlite3_prepare_v2(db.db, "SELECT tax_percentage, tax_frequency_secs FROM vassalship_def WHERE guid = ?1", -1, &st.s, nullptr) != SQLITE_OK) {
        error = content_db_path + " has no vassalship_def table (" + sqlite3_errmsg(db.db) + ")";
        return std::nullopt;
    }
    sqlite3_bind_int64(st.s, 1, node_constants::kVassalshipDefinitionGuid);
    if (sqlite3_step(st.s) != SQLITE_ROW) {
        error = content_db_path + "'s vassalship_def has no row for the definition the game uses (" + std::to_string(node_constants::kVassalshipDefinitionGuid) + ")";
        return std::nullopt;
    }
    const double percentage = sqlite3_column_double(st.s, 0);
    const int64_t period = sqlite3_column_int64(st.s, 1);
    if (!(percentage > 0.0 && percentage <= 1.0)) {
        error = "the vassalship definition's tax percentage " + std::to_string(percentage) + " is no share of a treasury (it is above 0 and at most 1)";
        return std::nullopt;
    }
    if (period < 1 || period > std::numeric_limits<int64_t>::max() / 4000) {
        error = "the vassalship definition's tax period " + std::to_string(period) + " s is no period";
        return std::nullopt;
    }
    VassalshipRules r;
    r.rate_ppm = static_cast<uint32_t>(std::clamp<int64_t>(std::llround(percentage * kWhole), 1, kWhole));
    r.period_secs = period;
    return r;
}

std::optional<VassalTaxSetup> make_vassal_tax_setup(svc::VassalTaxApi* api, const VassalshipRules& rules, int64_t seconds_setting, std::string& error) {
    if (seconds_setting < 0 || seconds_setting > rules.period_secs) {
        error = "the vassal tax period is " + std::to_string(seconds_setting) + " s: it is 0 (the data's " + std::to_string(rules.period_secs) + " s) or 1 to " +
                std::to_string(rules.period_secs) + " s";
        return std::nullopt;
    }
    VassalTaxSetup s;
    s.api = api;
    s.rate_ppm = rules.rate_ppm;
    s.period_ms = (seconds_setting == 0 ? rules.period_secs : seconds_setting) * 1000;
    return s;
}

std::vector<svc::VassalLink> vassal_links(const CityNodes& nodes) {
    std::vector<svc::VassalLink> out;
    for (const LiveNode& l : nodes.live()) {
        if (l.guid == 0) continue;
        const bool lord_is_a_node = l.parent_guid != 0 && l.parent_guid != l.guid && nodes.by_guid(l.parent_guid) != nullptr;
        out.push_back(svc::VassalLink{l.guid, lord_is_a_node ? l.parent_guid : 0});
    }
    std::sort(out.begin(), out.end(), [](const svc::VassalLink& a, const svc::VassalLink& b) { return a.node < b.node; });
    return out;
}

std::vector<int64_t> vassal_money_nodes(const std::vector<svc::VassalLink>& links) {
    std::vector<int64_t> out;
    for (const svc::VassalLink& l : links) {
        if (l.lord == 0) continue;
        out.push_back(l.node);
        out.push_back(l.lord);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::vector<VassalPayment> vassal_payments(const svc::VassalTaxResult& result) {
    std::vector<VassalPayment> out;
    if (result.status != svc::CallStatus::Ok) return out;
    for (const svc::VassalTaxState& s : result.states) {
        if (s.amount > 0) out.push_back(VassalPayment{s.node, s.lord, s.amount, s.node_treasury, s.lord_treasury, s.due_ms});
    }
    return out;
}

}  // namespace aoc::worldd::world
