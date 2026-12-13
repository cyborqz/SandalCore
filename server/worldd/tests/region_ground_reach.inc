// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/region_ground_reach.inc  (included by test_worldd_region_load.cpp)
//
//  Every creature the data places in the Riverlands, on the real ground, before against after the choice of floor (Mover::walking_floor, in NpcWorld::ground_npc).  A creature that is put on a
//  closed floor (a pocket under the ground, a rock's or a wall's top that is a closed island) with an open floor ABOVE it within 3 m is put on the open one.  A floor below is never taken: it
//  is usually the ground under a floor slab, a wall or a rock that holds the creature's own floor (the first version moved four creatures down, under a ruin's floor and into a rock).  The checks:
//
//    * exactly the 20 creatures below change floor, every one of them up, each from the height and to the height listed; each could not walk 10 m from the old floor and can from the new one; the walk is asked
//      without any limit of the rule (any complete path to the circle of 10 m, in any chunk), as a player would see it;
//    * no other creature changes: every creature that is not on the list either walks from the floor it has, or has no open floor within 3 m;
//    * the creatures that cannot walk at their spawn point: 242 before, 222 after (the others are closed pockets with no open floor near, places with no navmesh and floors many metres away:
//      they need the map's data);
//    * the answer does not depend on the chunks that are loaded: for every creature within 25 m of a chunk's border (and the 24), the choice with only its own chunk loaded is the choice
//      with its neighbours loaded as well;
//    * the time the choice takes while a chunk's creatures are put on the ground (the world's thread).
//
//  The answer is asked at the spawn point (the creature's home), not where it wanders to.
// ============================================================================
#include <iterator>
#include <map>
#include <thread>

#ifndef CHECKF
#define CHECKF(cond, ...) do { char msg_[900]; std::snprintf(msg_, sizeof msg_, __VA_ARGS__); CHECK(cond, msg_); } while (0)
#endif

namespace ground_reach_real {

struct Moved {
    const char* leaf;
    double      x, y, from, to;
};

// the creatures that change floor (name, the data's place, the height of the closed floor they were put on, the height of the open one they stand on now)
constexpr Moved kMoved[] = {
    {"Hoarder", -1247055.4, 572473.1, 6750.0, 6950.1},
    {"Minotaur_Streamweaver", -973459.5, 465547.7, 12262.3, 12433.2},
    {"Goblin_Bonebinder", -849835.5, 574158.7, 18507.5, 18713.2},
    {"Raven", -744524.5, 275843.7, 14257.5, 14532.5},
    {"Rabid", -748153.9, 497765.5, 14561.7, 14767.7},
    {"Goblin_Gravehide", -707310.2, 427230.5, 15913.3, 16150.8},
    {"Wolf", -707402.9, 427138.2, 15902.7, 16147.4},
    {"Bandit_Raider", -689692.0, 529087.8, 15471.6, 15739.5},
    {"Rabid", -693105.9, 601656.7, 14100.2, 14383.9},
    {"Tidebreaker", -657977.8, 563753.0, 12678.0, 12895.0},
    {"Hunting_Otter", -656338.4, 571036.9, 14182.6, 14353.2},
    {"Spider_RareSpawn_Ysshokk", -620215.6, 562506.8, 19327.7, 19505.9},
    {"Goblin_Flayer_Gravehide", -624892.8, 600067.6, 11081.6, 11318.4},
    {"Raven", -630781.6, 657541.2, 13437.5, 13673.3},
    {"Bandit_Raider", -572821.8, 505711.2, 10937.2, 11115.8},
    {"Goblin_Seer_Gravehide", -601522.0, 638377.5, 15350.0, 15639.6},
    {"Raven", -534311.0, 408908.0, 12230.2, 12421.0},
    {"Raven", -514755.2, 588677.1, 13479.7, 13739.0},
    {"Zombie_Disease_Scholar2", -496706.7, 414735.3, 15853.2, 16142.9},
    {"Node_Merchant_M", -438220.0, 457383.5, 15395.9, 15629.8},
};

/// A player's look at the walk: a complete path from the creature's feet to a navmesh point of a circle of 10 m, in any of 16 directions, with no limit on the length or the chunk.
static bool walks_at_all(const nav::AreaNav& n, const nav::Vec3& g) {
    for (int k = 0; k < 16; ++k) {
        const double ang = k * 3.14159265358979323846 / 8.0;
        const double x = g.x + 1000.0 * std::cos(ang), y = g.y + 1000.0 * std::sin(ang);
        double z = 0;
        if (!n.ground_height(x, y, g.z, &z, 600, 600)) continue;
        nav::Vec3 w{};
        if (!n.nearest_point(nav::Vec3{x, y, z}, 150, 300, &w) || std::hypot(w.x - x, w.y - y) > 60) continue;
        if (n.find_path(g, w, 200, 400, npc::Mover::search_iterations(std::hypot(g.x - w.x, g.y - w.y))).complete) return true;
    }
    return false;
}

static void settle_window(PlayerWorld& pw, double x, double y, double& now) {
    bool ready = false;
    for (int i = 0; i < 1500; ++i) {
        pw.note_player(9, x, y);
        now += 0.05;
        pw.tick_world(now);
        ready = pw.nav()->ready_at(x, y) && !pw.nav()->loading();
        if (ready) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    for (int i = 0; i < 12; ++i) {
        pw.note_player(9, x, y);
        now += 0.05;
        pw.tick_world(now);
    }
}

}  // namespace ground_reach_real

static void ground_reach_checks(PlayerWorld& pw, const std::string& nav_path) {
    using namespace ground_reach_real;
    std::printf("the real Riverlands: the creatures put on a closed floor take the open one beside it, and nobody else changes\n");
    const auto begin = Wall::now();
    double now = 9000.0;
    const nav::AreaNav& n = *pw.nav();
    struct C {
        uint64_t id;
        double   x, y;
        int      kx, ky;
    };
    std::vector<C> list;
    pw.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || a.npc.source != world::Source::Data) return;
        const nav::ChunkKey k = n.chunk_at(a.x, a.y);
        list.push_back({a.id, a.x, a.y, k.x, k.y});
    });
    std::sort(list.begin(), list.end(), [](const C& a, const C& b) { return a.kx != b.kx ? a.kx < b.kx : a.ky != b.ky ? a.ky < b.ky : a.id < b.id; });
    struct Seen {
        std::string leaf;
        nav::Vec3   spawn;
        bool        swapped = false;
        double      from = 0, to = 0;
        double      chosen = 0;   // the floor the data's height picked (before the choice)
        bool        layered = false, chosen_walks = false, any_other_walks = false;
        bool        walks_now = false, walked_before = false;   // from the floor it stands on now, and (for a creature that changed floor) from the one it was put on first
        bool        near_border = false;
    };
    std::vector<Seen> seen;
    size_t no_mover = 0;
    size_t i = 0;
    while (i < list.size()) {
        size_t j = i;
        while (j < list.size() && list[j].kx == list[i].kx && list[j].ky == list[i].ky) ++j;
        settle_window(pw, list[i].x, list[i].y, now);
        for (size_t k = i; k < j; ++k) {
            nav::Vec3 sp{}, ai{};
            if (!pw.npcs()->spawn_point(list[k].id, &sp, &ai)) {
                ++no_mover;
                continue;
            }
            const world::WorldActor* a = pw.registry().find(list[k].id);
            Seen s;
            std::string leaf = a->npc.archetype.substr(a->npc.archetype.rfind('/') + 1);
            const size_t dot = leaf.find('.');
            s.leaf = dot == std::string::npos ? leaf : leaf.substr(0, dot);
            s.spawn = sp;
            s.swapped = pw.npcs()->floor_swap_of(list[k].id, &s.from, &s.to);
            s.chosen = s.swapped ? s.from : sp.z;
            s.walks_now = walks_at_all(n, sp);
            s.walked_before = s.swapped ? walks_at_all(n, nav::Vec3{sp.x, sp.y, s.from}) : s.walks_now;
            const std::vector<double> floors = n.floors_at(sp.x, sp.y, s.chosen - 300, s.chosen + 300);
            s.layered = floors.size() > 1;
            if (s.layered) {
                s.chosen_walks = walks_at_all(n, nav::Vec3{sp.x, sp.y, s.chosen});
                for (const double f : floors) {
                    if (f < s.chosen + 30) continue;   // (only a floor above counts: a floor below is usually the ground under the one the creature stands on)
                    s.any_other_walks = s.any_other_walks || walks_at_all(n, nav::Vec3{sp.x, sp.y, f});
                }
                for (const double d : {-2500.0, 2500.0}) {
                    s.near_border = s.near_border || n.chunk_at(sp.x + d, sp.y) != n.chunk_at(sp.x, sp.y) || n.chunk_at(sp.x, sp.y + d) != n.chunk_at(sp.x, sp.y);
                }
            }
            seen.push_back(std::move(s));
        }
        i = j;
    }
    const double wall_s = since_ms(begin) / 1000.0;
    CHECKF(no_mover == 0 && seen.size() > 11000, "every creature of the data is held by the NPC world (%zu looked at, %zu without; %.0f s)", seen.size(), no_mover, wall_s);
    // ---- who changed floor
    size_t swapped = 0, layered = 0, walkers_moved = 0, left_stuck_with_way = 0;
    for (const Seen& s : seen) {
        layered += s.layered;
        swapped += s.swapped;
        walkers_moved += s.swapped && s.chosen_walks;
        left_stuck_with_way += s.layered && !s.swapped && !s.chosen_walks && s.any_other_walks;
    }
    CHECKF(layered == 366, "366 creatures stand where the ground has a second floor within 3 m (%zu)", layered);
    CHECKF(swapped == std::size(kMoved), "exactly %zu creatures change floor (%zu)", std::size(kMoved), swapped);
    size_t listed = 0;
    for (const Moved& m : kMoved) {
        bool found = false;
        for (const Seen& s : seen) {
            if (!s.swapped || s.leaf != m.leaf || std::fabs(s.spawn.x - m.x) > 0.3 || std::fabs(s.spawn.y - m.y) > 0.3) continue;
            found = true;
            CHECKF(std::fabs(s.from - m.from) < 0.3 && std::fabs(s.to - m.to) < 0.3 && std::fabs(s.spawn.z - m.to) < 0.3, "%s at (%.1f, %.1f) goes from %.1f to %.1f (it was put on %.1f, stands on %.1f)", m.leaf, m.x, m.y, m.from, m.to, s.from, s.spawn.z);
            CHECKF(s.to > s.from + 30.0, "...%s at (%.1f, %.1f) moved UP, by %.1f cm", m.leaf, m.x, m.y, s.to - s.from);
            CHECKF(!s.walked_before && s.walks_now, "...%s at (%.1f, %.1f) could not walk 10 m from the closed floor and can from the open one", m.leaf, m.x, m.y);
            break;
        }
        listed += found;
        CHECKF(found, "%s at (%.1f, %.1f) is among the creatures that changed floor", m.leaf, m.x, m.y);
    }
    CHECKF(listed == std::size(kMoved) && walkers_moved == 0, "none of the creatures that changed floor could walk before (%zu of them could)", walkers_moved);
    CHECKF(left_stuck_with_way == 0, "no other creature is left on a closed floor that has an open floor above it within 3 m (%zu are)", left_stuck_with_way);
    // ---- the creatures that cannot walk 10 m from their spawn point, before and after
    size_t stuck_after = 0, stuck_before = 0;
    for (const Seen& s : seen) {
        stuck_after += !s.walks_now;
        stuck_before += !s.walked_before;
    }
    std::printf("    the creatures that cannot walk 10 m from their spawn point: %zu before, %zu after (of %zu)\n", stuck_before, stuck_after, seen.size());
    CHECKF(stuck_before == 242 && stuck_after == 222, "242 cannot walk 10 m from their spawn point before the choice of floor, 222 after it (%zu, %zu)", stuck_before, stuck_after);
    // ---- the time
    const double ms = pw.npcs()->stats().max_chunk_ground_ms;
    std::printf("    the longest time the choice of floor took for the creatures of one chunk: %.3f ms\n", ms);
    CHECKF(ms < 12.0, "the choice of floor costs a chunk's creatures less than 12 ms (three times the 4 ms the milestone accepts; the printed time is the measure): %.3f ms", ms);
    // ---- only the chunk of the creature is loaded: the same answer
    std::string error;
    auto alone = nav::AreaNav::load(nav_path, &error);
    CHECKF(alone && alone->windowed(), "(a second copy of the ground, to load one chunk alone: %s)", error.c_str());
    if (!alone) return;
    size_t asked = 0, differs = 0, border_cases = 0;
    std::string differ_text;
    for (const Seen& s : seen) {
        if (!s.layered || !(s.swapped || s.near_border)) continue;
        ++asked;
        border_cases += s.near_border;
        alone->load_around(s.spawn.x, s.spawn.y, 0, 60);
        double z0 = 0;
        const bool own = npc::Mover::walking_floor(*alone, s.spawn.x, s.spawn.y, s.chosen, &z0);
        alone->load_around(s.spawn.x, s.spawn.y, 1, 60);
        double z1 = 0;
        const bool with_neighbours = npc::Mover::walking_floor(*alone, s.spawn.x, s.spawn.y, s.chosen, &z1);
        if (own != with_neighbours || (own && std::fabs(z0 - z1) > 0.01) || own != s.swapped || (own && std::fabs(z0 - s.spawn.z) > 0.01)) {
            ++differs;
            char one[200];
            std::snprintf(one, sizeof one, " %s (%.1f, %.1f: alone %d, with neighbours %d, in the world %d);", s.leaf.c_str(), s.spawn.x, s.spawn.y, own, with_neighbours, s.swapped);
            differ_text += one;
        }
    }
    std::printf("    %zu creatures asked with their own chunk alone and with the chunks round it (%zu of them within 25 m of a border)\n", asked, border_cases);
    CHECKF(asked >= std::size(kMoved) && differs == 0, "the choice of floor is the same with only the creature's own chunk loaded as with its neighbours, and the world's (%zu differ:%s)", differs, differ_text.c_str());
}
