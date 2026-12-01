// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_fixture.cpp: shared fixture, counters, and helper definitions for test_worldd_combat
// ============================================================================
#include "combat_fixture.h"

int g_pass = 0;
int g_fail = 0;

namespace combat_tests {

Fixture::Fixture() {
    path = real_db_path();
    std::string error;
    db = content::ContentDb::open(path, error);
    if (!db) {
        problem = "content.db: " + error;
        return;
    }
    ctx = &world_stats::of(*db);
    if (!motion.load(NPC_MOTION_PATH, error)) {
        problem = std::string("npc_motion.tsv: ") + error;
        return;
    }
    const auto rows = db->combat_rows(error);
    if (!rows) {
        problem = "the combat tables: " + error;
        return;
    }
    data = combat::CombatData::build(*rows, *ctx->bundle, error);
    if (!data) {
        problem = "the combat data: " + error;
        return;
    }
    catalog = abilities::Catalog::load(path, *ctx->bundle, error);
    if (!catalog) problem = "the ability tables: " + error;
}

std::optional<npc::MotionStats> Fixture::blueprint(const std::string& leaf) const {
    const std::string suffix = "." + std::string("Default__") + leaf;
    for (const auto& [p, row] : motion.rows()) {
        if (p.size() > suffix.size() && p.compare(p.size() - suffix.size(), suffix.size(), suffix) == 0) return row;
    }
    return std::nullopt;
}

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

}  // namespace combat_tests
