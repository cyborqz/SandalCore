// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_ground_helpers.h: ground-zone test helpers from combat_ground_circles_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace ground {

class GivenZone {
public:
    GivenZone() = default;
    explicit GivenZone(content::ZoneRow* row) : row_(row), saved_(*row) {}
    GivenZone(const GivenZone&) = delete;
    GivenZone& operator=(const GivenZone&) = delete;
    GivenZone(GivenZone&& other) noexcept : row_(other.row_), saved_(std::move(other.saved_)) { other.row_ = nullptr; }
    ~GivenZone() {
        if (row_) *row_ = saved_;
    }

private:
    content::ZoneRow* row_ = nullptr;
    content::ZoneRow  saved_;
};

struct Cast {
    bool    cast = false;
    int32_t client_id = 0;
    double  at = 0;
};

[[nodiscard]] GivenZone give_zone(const abilities::Catalog& catalog, int64_t zone, const char* origin, const char* attach, double radius, bool no_first_tick = false);
int64_t zone_of(Fixture& f, const char* ability);
void run(Rig& rig, combat::CombatWorld& world, double from, double to);
Cast cast_zone(Rig& rig, const char* ability, double t, const std::optional<combat::Vec3>& place = std::nullopt, const std::vector<uint64_t>& targets = {});
std::vector<std::string> opened_zones(const Rig& rig);

}  // namespace ground
}  // namespace combat_tests
