// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_ravens_raid_tests.inc
//
//  Registered tests of test_worldd_combat: the raven family's raid ("Divebomb").  A bird more than 12 seconds into a fight hops about 15 m back along the ground, dashes back onto its target in 0.4 s
//  and the raid's hit lands; the next raid waits 15 s.  No creature flies: the bird stays on the ground.  The dash is read from the montage's tables; the other creatures' dashes are not played.
//  (included by the test program through its registered list; every test registers itself, see tests/README.md)
// ============================================================================

namespace ravens_raid {

constexpr int64_t kRaidHit = 6064629682997407609LL;   // Raven_Raid_Hit: the raid's hit on its target
constexpr int64_t kPeckHit = 6064628810878025729LL;   // the Raven's Flurrious Peck hit: 0.75 x DamageMod

struct Fight {
    std::vector<LungeSample>         samples;
    std::vector<combat::IncomingHit> got;
    std::vector<double>              raids;   // when each raid began
};

/// The sample nearest to `t` seconds into the fight.
inline const LungeSample* sample_at(const std::vector<LungeSample>& samples, double t) {
    const LungeSample* best = nullptr;
    for (const LungeSample& s : samples) {
        if (!best || std::fabs(s.t - t) < std::fabs(best->t - t)) best = &s;
    }
    return best;
}

/// A fight of the creature of `leaf`'s Blueprint against a player who stands still 5 m from it, for `seconds`; `gone_after` (>= 0) takes the player out of the world that many seconds into the first raid.
/// `keep_low` hurts the bird to a fifth of its health at the start: the tree's flap back and orbit (a fight 10 s old, health not under a quarter) come before the raid in its tree and would take a fight's
/// time, so the fights that are about the raid keep the bird under it (the flap back's own tests are in combat_ravens_flap_back_tests.inc, and the Hawk's fight lets it come).
inline bool run(Fixture& f, const combat::NpcAbilityData& tables, const char* leaf, const char* raid_name, double seconds, double gone_after, Fight& out, bool steered = true, double stand_cm = 500.0, bool keep_low = true) {
    const std::string path = creature_path(f, leaf);
    const abilities::AbilityDef* raid = f.catalog->ability_named(raid_name);
    CHECK(!path.empty() && f.motion.find(path) && tables.abilities_of(path) && raid, "the Blueprint table has the bird, the creature tables list its abilities and the ability data has its raid");
    if (path.empty() || !f.motion.find(path) || !tables.abilities_of(path) || !raid) return false;
    BanditOpen made;
    CHECKF(make_bandit_open(f, tables, path, made), "the world makes an open for the bird (verdict: %s)", spawns::verdict_name(made.why));
    if (!made.open) return false;
    double began = -1;
    bool removed = false, hurt_done = false;
    const LungeStep step = [&](LungeStepContext& c) {
        if (keep_low && !c.after && !hurt_done && c.now >= 0.5 && c.world.max_health_of(c.creature) > 0) {
            hurt_done = true;
            combat::Resolved r;
            r.mods.push_back({1, content::kGuidHealth, -c.world.max_health_of(c.creature) * 0.8});
            c.world.apply_hit_to_npc(c.creature, c.player.actor_id(), r, c.now);
        }
        if (gone_after < 0 || removed) return;
        if (c.after && c.sample && c.sample->cast_began && c.sample->ability == raid->row.guid && began < 0) began = c.sample->t;
        if (!c.after && began >= 0 && c.now >= began + gone_after) {
            removed = true;
            c.world.remove_player(&c.player);
        }
    };
    // The bird's pecks carry it through the player and leave it at his feet, where the raid's hop does not begin (a body in the box ahead of it holds it).  So when a raid is due (the fight is 12 s old, or
    // the 15 s since the last raid have passed) and the bird is between two moves, the player stands 5 m in front of it, and stays where he is while the raid plays.
    double due = 11.9;
    const LungeSteer steer = [&](double now, const LungeSample* prev, double& px, double& py, const world::WorldActor& creature) {
        if (prev && prev->cast_began && prev->ability == raid->row.guid) due = prev->t + 15.2;
        if (!prev || prev->montage != 0 || now < due) return false;
        due = now + 3.0;   // (once: a bird that does not raid within 3 s is set up again)
        const double yaw = creature.yaw_degrees * 3.14159265358979323846 / 180.0;
        px = creature.x + stand_cm * std::cos(yaw);
        py = creature.y + stand_cm * std::sin(yaw);
        return true;
    };
    if (!run_lunge_fight(f, tables, path, seconds, 0, 500, steered ? steer : LungeSteer(), out.samples, &out.got, false, -1, nullptr, 40000.0, made.open, 0, 0, step)) return false;
    out.raids = mob_clock::cast_times(out.samples, raid->row.guid);
    return true;
}

inline double health_of(const combat::IncomingHit& h) {
    for (const combat::ResolvedMod& m : h.mods) {
        if (m.stat_guid == content::kGuidHealth) return m.value;
    }
    return 0;
}

inline size_t raid_hits(const Fight& fight) {
    size_t n = 0;
    for (const combat::IncomingHit& h : fight.got) n += h.hit_guid == kRaidHit ? 1 : 0;
    return n;
}

}  // namespace ravens_raid

// The table: only the raids' montages carry a dash.  The wolf's pounce has one in the game too, which the world does not play yet: its montage's dashes cell is empty.
void test_only_the_raids_carry_a_dash_in_the_montage_table(Fixture& f) {
    std::printf("the montage table carries a dash for the raids' montages and the Ocular's four blinks and for no other: the wolf's pounce, whose game montage has one, has an empty cell\n");
    (void)f;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::ifstream in(dir + "npc_montages.tsv", std::ios::binary);
    std::string line;
    std::getline(in, line);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    CHECK(line.size() > 6 && line.compare(line.size() - 6, 6, "dashes") == 0, "the table's last column is the dashes");
    size_t rows = 0, with = 0;
    std::string raid_cell, wolf_cell;
    std::set<std::string> carrying;   // the montages that carry a dash (their names, without the folder)
    bool wolf_row = false;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        ++rows;
        const size_t tab = line.find_last_of('\t');
        const std::string cell = tab == std::string::npos ? std::string() : line.substr(tab + 1);
        const std::string name = line.substr(0, line.find('\t'));
        if (!cell.empty()) {
            ++with;
            const std::string leaf = name.substr(name.find_last_of('/') + 1);   // ("Name.Name": the asset's own name is before the dot)
            carrying.insert(leaf.substr(0, leaf.find('.')));
        }
        if (name.find("/Raven_Atck_Corvid_Raid_Montage.") != std::string::npos) raid_cell = cell;
        if (name.find("/Wolf_Pounce.") != std::string::npos) wolf_row = true, wolf_cell = cell;
    }
    CHECKF(rows > 1000, "the table has its montages (%zu)", rows);
    CHECKF(raid_cell == "1.9666667:2.3666663:4000:50:relative_target:1:1", "the raid's montage carries the asset's dash: from 1.9667 s to 2.3667 s, 4000 cm/s, arrive 50, onto the target, in the state's own time, facing it (%s)", raid_cell.c_str());
    CHECK(wolf_row && wolf_cell.empty(), "the wolf's pounce montage is in the table with an empty dashes cell");
    const std::set<std::string> expected = {"Raven_Atck_Corvid_Raid_Montage", "GreenbillTukana_TukanosRaid", "Ocular_Blink_Close", "Ocular_Blink_FarA", "Ocular_Blink_FarB", "Ocular_Blink_FarC"};
    CHECKF(with == 6 && carrying == expected, "only the raven's and the tukana's raid montages and the Ocular's four blinks carry a dash (%zu do)", with);
}

AOC_REGISTER_TEST(test_only_the_raids_carry_a_dash_in_the_montage_table);

// A Raven against a player who stands still 5 m from it: no raid before the fight is 12 s old, then the raid: the bird hops about 15 m back on the ground, dashes back onto its target in 0.4 s and the raid's
// hit lands; the next raid is at least 15 s later.
void test_raven_raid_hops_back_and_dashes_onto_its_target(Fixture& f) {
    std::printf("a Raven against a player 5 m away raids only once its fight is 12 s old: it hops about 14 m back along the ground, is back on its target by the hit at 2.43 s and the hit lands; the next raid is 15 s later or more\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    ravens_raid::Fight fight;
    if (!ravens_raid::run(f, tables, "/Beast/Bird/Raven/Raven.Default__Raven_C", "Raven_Raid", 60.0, -1, fight)) return;
    std::printf("  raids began at:");
    for (const double t : fight.raids) std::printf(" %.2f", t);
    std::printf(" s; %zu raid hits reached the player\n", ravens_raid::raid_hits(fight));
    size_t casts = 0, kinds = 0;
    {
        std::set<int64_t> seen;
        for (const LungeSample& s : fight.samples) {
            if (!s.cast_began) continue;
            ++casts;
            kinds += seen.insert(s.ability).second ? 1 : 0;
        }
    }
    char tail[200];
    {
        const LungeSample& e = fight.samples.back();
        std::snprintf(tail, sizeof(tail), "bird %.0f,%.0f yaw %.0f player %.0f,%.0f montage %llu", e.wx, e.wy, e.yaw, e.px, e.py, static_cast<unsigned long long>(e.montage));
    }
    CHECKF(fight.raids.size() >= 2, "the raven raids in a 60 s fight (%zu raids, the first at %.2f s; %zu casts of %zu moves; end %s)", fight.raids.size(), fight.raids.empty() ? -1.0 : fight.raids.front(), casts, kinds, tail);
    if (fight.raids.size() < 2) return;
    CHECKF(fight.raids.front() >= 12.0, "... and never before the fight is 12 s old (the first at %.2f s)", fight.raids.front());
    CHECKF(fight.raids[1] - fight.raids[0] >= 15.0 - 1e-6, "... the next raid waits at least 15 s (%.2f s apart)", fight.raids[1] - fight.raids[0]);
    size_t landed = 0;
    for (const double t0 : fight.raids) {
        const LungeSample* start = ravens_raid::sample_at(fight.samples, t0);
        const LungeSample* back = ravens_raid::sample_at(fight.samples, t0 + 1.9);
        const LungeSample* hit = ravens_raid::sample_at(fight.samples, t0 + 2.45);
        if (!start || !back || !hit) continue;
        const double hopped = std::hypot(back->wx - start->wx, back->wy - start->wy);
        const double reach = std::hypot(hit->wx - hit->px, hit->wy - hit->py);
        std::printf("  raid at %.2f s: %.0f cm from where it began at 1.9 s, %.0f cm from its target at 2.45 s\n", t0, hopped, reach);
        CHECKF(hopped > 1300.0 && hopped < 1600.0, "at 1.9 s into the raid the bird is about 14 m from where it began (%.0f cm)", hopped);
        CHECKF(reach <= 125.0 + 250.0 + 34.0, "by the hit at 2.43 s the bird is within the hit's reach of the player (%.0f cm: the sphere's 125 cm ahead and 250 cm wide, and the player's 34)", reach);
        ++landed;
    }
    const size_t hits = ravens_raid::raid_hits(fight);
    CHECKF(landed >= 2 && hits >= landed, "the raid's hit lands every time (%zu hits for %zu raids)", hits, landed);
    // the formula's damage: (4.2 + 0.5 x Stonefeather Wings stacks) x DamageMod; the raven has no such wings, so every hit takes the same loss
    double first = 0;
    bool same = true, loss = true;
    for (const combat::IncomingHit& h : fight.got) {
        if (h.hit_guid != ravens_raid::kRaidHit) continue;
        const double v = ravens_raid::health_of(h);
        if (first == 0) first = v;
        same = same && std::fabs(v - first) < 1e-6;
        loss = loss && v < 0;
    }
    CHECKF(loss && same, "each raid hit takes the same health off the player (%.3f)", first);
    // the bird follows the ground the whole fight: its height above the floor under it never changes
    double offset = 0, worst = 0;
    bool have = false, grounded = true;
    for (const LungeSample& s : fight.samples) {
        double gz = 0;
        if (!navfix::shared_nav().ground_height(s.wx, s.wy, s.wz, &gz, 400.0, 400.0)) continue;
        if (!have) {
            offset = s.wz - gz;
            have = true;
        }
        worst = std::max(worst, std::fabs(s.wz - gz - offset));
        grounded = grounded && std::fabs(s.wz - gz - offset) < 2.0;
    }
    CHECKF(have && grounded, "the bird's height follows the ground in every update, raids included (at most %.2f cm off)", worst);
}

AOC_REGISTER_TEST(test_raven_raid_hops_back_and_dashes_onto_its_target);

// The raid with its target gone before the dash: the bird has nowhere to dash to, so it stays where the hop left it and nothing lands.
void test_raven_raid_with_the_target_gone_does_not_dash(Fixture& f) {
    std::printf("a Raven whose target leaves the world 1.6 s into the raid has no dash: it stays far from where it began\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    ravens_raid::Fight fight;
    if (!ravens_raid::run(f, tables, "/Beast/Bird/Raven/Raven.Default__Raven_C", "Raven_Raid", 20.0, 1.6, fight)) return;
    CHECKF(!fight.raids.empty(), "the raven raids in the fight (%zu raids)", fight.raids.size());
    if (fight.raids.empty()) return;
    const double t0 = fight.raids.front();
    const LungeSample* start = ravens_raid::sample_at(fight.samples, t0);
    const LungeSample* late = ravens_raid::sample_at(fight.samples, t0 + 2.45);
    if (!start || !late) return;
    const double away = std::hypot(late->wx - start->wx, late->wy - start->wy);
    std::printf("  raid at %.2f s: %.0f cm from where it began at 2.45 s\n", t0, away);
    CHECKF(away > 1000.0, "with no target at the dash the bird is still far from where it began (%.0f cm)", away);
    CHECKF(ravens_raid::raid_hits(fight) == 0, "no raid hit reaches anyone (%zu)", ravens_raid::raid_hits(fight));
}

AOC_REGISTER_TEST(test_raven_raid_with_the_target_gone_does_not_dash);

// A Hawk shares the move: the same hop, the same dash and the same hit.
void test_hawk_raid_hops_back_and_dashes_onto_its_target(Fixture& f) {
    std::printf("a Hawk against a player 5 m away plays the same raid: about 14 m back at 1.9 s, within reach of the player at 2.43 s, and the hit lands\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    ravens_raid::Fight fight;
    if (!ravens_raid::run(f, tables, "/Beast/Bird/Raven/Hawk.Default__Hawk_C", "Hawk_Raid", 40.0, -1, fight, true, 500.0, false)) return;   // (the hawk keeps its health: its flap back and orbit come first, and the raid after them)
    CHECKF(!fight.raids.empty() && fight.raids.front() >= 12.0, "the hawk raids once its fight is 12 s old (%zu raids, the first at %.2f s)", fight.raids.size(), fight.raids.empty() ? -1.0 : fight.raids.front());
    if (fight.raids.empty()) return;
    const double t0 = fight.raids.front();
    const LungeSample* start = ravens_raid::sample_at(fight.samples, t0);
    const LungeSample* back = ravens_raid::sample_at(fight.samples, t0 + 1.9);
    const LungeSample* hit = ravens_raid::sample_at(fight.samples, t0 + 2.45);
    if (!start || !back || !hit) return;
    const double hopped = std::hypot(back->wx - start->wx, back->wy - start->wy);
    const double reach = std::hypot(hit->wx - hit->px, hit->wy - hit->py);
    std::printf("  raid at %.2f s: %.0f cm back at 1.9 s, %.0f cm from its target at 2.45 s; raid hits:", t0, hopped, reach);
    for (const combat::IncomingHit& h : fight.got) {
        if (h.hit_guid == ravens_raid::kRaidHit) std::printf(" %.3f", ravens_raid::health_of(h));
    }
    std::printf("\n");
    CHECKF(hopped > 1300.0 && hopped < 1600.0, "at 1.9 s the hawk is about 14 m from where it began (%.0f cm)", hopped);
    CHECKF(reach <= 125.0 + 250.0 + 34.0, "by the hit it is within reach of the player (%.0f cm)", reach);
    CHECKF(ravens_raid::raid_hits(fight) >= 1, "the raid's hit lands (%zu)", ravens_raid::raid_hits(fight));
}

AOC_REGISTER_TEST(test_hawk_raid_hops_back_and_dashes_onto_its_target);

// The owner's own fight, nobody steering: a Raven against a player who stands still.  Its pecks leave it touching him, and the raid's hop still begins (the game judges contact along the way the bird
// moves, which is backwards), the bird is back on him at the hit and the hit lands.  The raid's hit is worth 4.2 x DamageMod and a peck 0.75 x DamageMod, so a raid hit is 5.6 times a peck.
void test_raven_raid_in_melee_with_nobody_steering_still_hops(Fixture& f) {
    std::printf("a Raven that fights a player who stands still, touching him, still hops more than 13 m back when it raids, and the raid's hit lands for 4.2 x DamageMod\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    ravens_raid::Fight fight;
    if (!ravens_raid::run(f, tables, "/Beast/Bird/Raven/Raven.Default__Raven_C", "Raven_Raid", 30.0, -1, fight, false)) return;
    CHECKF(!fight.raids.empty() && fight.raids.front() >= 12.0, "the raven raids once its fight is 12 s old (%zu raids)", fight.raids.size());
    if (fight.raids.empty()) return;
    const double t0 = fight.raids.front();
    const LungeSample* start = ravens_raid::sample_at(fight.samples, t0);
    const LungeSample* back = ravens_raid::sample_at(fight.samples, t0 + 1.9);
    const LungeSample* hit = ravens_raid::sample_at(fight.samples, t0 + 2.45);
    if (!start || !back || !hit) return;
    const double at_start = std::hypot(start->wx - start->px, start->wy - start->py);
    const double hopped = std::hypot(back->wx - start->wx, back->wy - start->wy);
    const double reach = std::hypot(hit->wx - hit->px, hit->wy - hit->py);
    std::printf("  the raid began with the bird %.0f cm from the player\n", at_start);
    CHECKF(hopped > 1300.0, "at 1.9 s into the raid it is more than 13 m from where it began (%.0f cm)", hopped);
    CHECKF(reach <= 125.0 + 250.0 + 34.0, "by the hit it is back within the hit's reach of the player (%.0f cm)", reach);
    CHECKF(ravens_raid::raid_hits(fight) >= 1, "the raid's hit lands (%zu)", ravens_raid::raid_hits(fight));
    double raid = 0, peck = 0;
    for (const combat::IncomingHit& h : fight.got) {
        if (h.flags != 0) continue;   // (a miss, a block or a critical hit is not the formula's plain value)
        if (h.hit_guid == ravens_raid::kRaidHit && raid == 0) raid = ravens_raid::health_of(h);
        if (h.hit_guid == ravens_raid::kPeckHit && peck == 0) peck = ravens_raid::health_of(h);
    }
    CHECKF(raid < 0 && peck < 0 && std::fabs(raid - 5.6 * peck) < 1e-6 * std::fabs(raid) + 1e-9, "a raid hit takes 4.2 / 0.75 = 5.6 times what a peck takes (raid %.4f, peck %.4f)", raid, peck);
}

AOC_REGISTER_TEST(test_raven_raid_in_melee_with_nobody_steering_still_hops);

// The forward lunges keep the box ahead of the creature's facing: a Wolf's Bite still pauses at the pause distance from a player who stands still.
void test_wolf_lunge_still_pauses_ahead_of_its_facing(Fixture& f) {
    std::printf("a Wolf's lunge is still held ahead of the player at its pause distance\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const std::string wolf_path = creature_path(f, "/Beast/Canine/Wolf.Default__Wolf_C");
    const auto bp = f.motion.find(wolf_path);
    const abilities::AbilityDef* bite = f.catalog->ability_named("Wolf_Bite");
    if (wolf_path.empty() || !bp || !tables.abilities_of(wolf_path) || !bite) return;
    const combat::RootMotionFreezeRule* freeze = tables.freeze_of(bite->row.guid);
    CHECK(freeze && freeze->kind == combat::RootMotionFreezeRule::Kind::Pause && freeze->distance > 0, "the Bite's ability record pauses its lunge on contact");
    if (!freeze) return;
    std::vector<LungeSample> stand;
    CHECK(run_lunge_fight(f, tables, wolf_path, 20.0, 0, 800, nullptr, stand), "a fight against a player who stands still runs");
    const std::vector<LungeRun> runs = lunge_runs(stand, bite->row.guid);
    size_t held = 0;
    double closest = 1e9, farthest = 0;
    for (const LungeRun& r : runs) {
        for (size_t i = r.first; i <= r.last; ++i) {
            if (stand[i].obstructed != 1) continue;
            ++held;
            const double gap = std::hypot(stand[i].wx - stand[i].px, stand[i].wy - stand[i].py) - bp->radius - 34.0;
            closest = std::min(closest, gap);
            farthest = std::max(farthest, gap);
        }
    }
    CHECKF(runs.size() >= 3 && held > 0, "its lunges are held by the player (%zu lunges, %zu held ticks)", runs.size(), held);
    CHECKF(closest >= freeze->distance - 2.0 && farthest <= freeze->distance + 0.5, "... at the pause distance, as before (%.1f to %.1f cm of surface for %.0f)", closest, farthest, freeze->distance);
}

AOC_REGISTER_TEST(test_wolf_lunge_still_pauses_ahead_of_its_facing);

// The raid at contact range: the player stands 60 cm in front of the bird when the raid is due, inside the freeze box measured ahead of the bird's facing.  The game judges contact along the way the bird
// moves, and the raid's hop goes backwards, so the bird still hops and dashes back, and the hit lands.
void test_raven_raid_at_contact_range_still_hops(Fixture& f) {
    std::printf("a Raven whose target stands 60 cm in front of it when the raid begins still hops more than 13 m back, dashes back onto him and the hit lands\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    ravens_raid::Fight fight;
    if (!ravens_raid::run(f, tables, "/Beast/Bird/Raven/Raven.Default__Raven_C", "Raven_Raid", 30.0, -1, fight, true, 60.0)) return;
    CHECKF(!fight.raids.empty(), "the raven raids (%zu raids)", fight.raids.size());
    if (fight.raids.empty()) return;
    const double t0 = fight.raids.front();
    const LungeSample* start = ravens_raid::sample_at(fight.samples, t0);
    const LungeSample* back = ravens_raid::sample_at(fight.samples, t0 + 1.9);
    const LungeSample* hit = ravens_raid::sample_at(fight.samples, t0 + 2.45);
    if (!start || !back || !hit) return;
    const double at_start = std::hypot(start->wx - start->px, start->wy - start->py);
    const double hopped = std::hypot(back->wx - start->wx, back->wy - start->wy);
    const double reach = std::hypot(hit->wx - hit->px, hit->wy - hit->py);
    CHECKF(at_start < 100.0, "the player is within 82 cm of the bird's centre plus his own radius when the raid begins (%.0f cm apart)", at_start);
    CHECKF(hopped > 1300.0, "at 1.9 s into the raid the bird is more than 13 m from where it began (%.0f cm)", hopped);
    CHECKF(reach <= 125.0 + 250.0 + 34.0, "by the hit it is back within the hit's reach of the player (%.0f cm)", reach);
    CHECKF(ravens_raid::raid_hits(fight) >= 1, "the raid's hit lands (%zu)", ravens_raid::raid_hits(fight));
}

AOC_REGISTER_TEST(test_raven_raid_at_contact_range_still_hops);
