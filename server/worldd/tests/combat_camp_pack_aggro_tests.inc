// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_camp_pack_aggro_tests.inc
//
//  Registered tests of test_worldd_combat: pack aggro.  When a creature goes from idle to fighting because it noticed a player or was hurt by one, the creatures of its side within its link radius
//  (the senses table's own value for its Blueprint: 600 cm for the bandits and goblins) join the fight at once: they are told of the player with the small threat a first notice adds and start their
//  own fights in the same step, so their CombatInfo names him in the same tick as the noticer's.  It is one hop (a creature that joined pulls no one), it fires once for a fight the creature began
//  itself (not for a fight it was pulled into, not again while it keeps fighting), and only creatures that are Friendly to the noticer, alive, idle and aggressive by their own data join.
//  (included by the test program through its registered list; every test registers itself, see tests/README.md.  The CAMP_CHECK macros are the archers' and healers' file's.)
// ============================================================================

namespace camp_pack {

using camp_fighters::kDt;
constexpr uint64_t kPlayer = 77;

/// The text of a one-row senses table for `archetype` whose link radius cell is `link` ("" is a blank cell: the row has no link): the numbers are the bandits' own, so the creature notices as it does.
inline std::string senses_text(const std::string& archetype, const std::string& link) {
    return "archetype\taggro_radius\taggro_curve\tlink_radius\tsight\tsight_radius\tsight_vertical\tsight_cone\thearing\thearing_radius\thearing_vertical\tthreat_cooldown\tpc_interval\tleash_distance\tdetect_players\tleash_anchor\n" +
           archetype + "\t2000\t\t" + link + "\t1\t2000\t650\t\t1\t800\t425\t2\t\t14000\t\tcombat_start\n";
}

/// The leaf of a Blueprint path ("Bandit_Raider" for ".../Bandit_Raider.Default__Bandit_Raider_C").
inline std::string leaf_of(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    const std::string tail = slash == std::string::npos ? path : path.substr(slash + 1);
    return tail.substr(0, tail.find('.'));
}

/// The world of the camp tests: one player, who stands where the test puts him, and the creatures a test puts beside one another, with the data's own senses table (or the one-row table of a case that
/// changes the link) so that a creature notices, hears and links as its Blueprint says.  The tests drive the clock themselves.
struct PackScene : camp_fighters::Scene {
    npc::SensesTable senses;
    bool             senses_ok = false;
    std::string      raider_path;
    double           now = 0;

    /// `table`: the text of a senses table to use in place of the data's (null: the data's).
    PackScene(Fixture& fixture, double px, double py, const std::string* table = nullptr) : camp_fighters::Scene(fixture, px, py, 9000.0) {
        std::string error;
        if (table) {
            senses_ok = senses.parse(*table, std::string(), error);
        } else {
            std::string dir = NPC_MOTION_PATH;
            dir.erase(dir.find_last_of("/\\") + 1);
            senses_ok = senses.load(dir + "npc_senses.tsv", dir + "npc_aggro_curves.tsv", error);
        }
        if (senses_ok) world.set_senses_data(&senses);
        raider_path = camp_fighters::path_of(f, "Bandit_Raider");
    }
    bool ready() { return ok() && senses_ok && !raider_path.empty(); }

    /// A raider of the camp (level 7) at (x, y).  `timid`: its data switches its aggro off.
    uint64_t raider(double x, double y, bool timid = false) { return spawn(raider_path, x, y, 7, timid); }
    void place_player(double x, double y) { player.rig_fighter().move_to({x, y, 1098.0}); }
    void run(double seconds) {
        const double end = now + seconds;
        while (now < end - 1e-9) {
            now += kDt;
            tick(now);
        }
    }
    /// The player hits a creature for `amount` of Health (a hit that lethal for the creature kills it).
    combat::Delivery hit(uint64_t npc_id, double amount = 50.0) {
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -amount});
        r.threat = amount;
        return world.apply_hit_to_npc(npc_id, kPlayer, r, now);
    }
    std::optional<npc::ai::State> state(uint64_t id) const { return world.ai_state(id); }
    bool fighting(uint64_t id) const {
        const auto st = state(id);
        return st && (*st == npc::ai::State::Chase || *st == npc::ai::State::Attack);
    }
    bool idle(uint64_t id) const {
        const auto st = state(id);
        return st && *st == npc::ai::State::Idle;
    }
    const char* state_name(uint64_t id) const {
        const auto st = state(id);
        return st ? npc::ai::state_name(*st) : "none";
    }
    /// Who the creature's CombatInfo names as its target now (0: nobody), as the client reads it.
    uint64_t target_of(uint64_t id) {
        const world::WorldActor* a = w.registry.find(id);
        return a ? combat_rig::active_target(*a) : 0;
    }
    double threat_on(uint64_t id, uint64_t who) const {
        const npc::ai::NpcAi* ai = world.ai_of(id);
        return ai ? ai->threat().of(who) : -1.0;
    }
    double flat(uint64_t a, uint64_t b) {
        const world::WorldActor* x = w.registry.find(a);
        const world::WorldActor* y = w.registry.find(b);
        return x && y ? std::hypot(x->x - y->x, x->y - y->y) : -1.0;
    }
    double dist3(uint64_t a, uint64_t b) {
        const world::WorldActor* x = w.registry.find(a);
        const world::WorldActor* y = w.registry.find(b);
        return x && y ? std::sqrt((x->x - y->x) * (x->x - y->x) + (x->y - y->y) * (x->y - y->y) + (x->z - y->z) * (x->z - y->z)) : -1.0;
    }
    /// Lifts a creature `dz` above where it stands (its origin), where it stays.
    bool lift(uint64_t id, double dz) {
        const world::WorldActor* a = w.registry.find(id);
        if (!a) return false;
        return w.npcs->relocate(id, a->x, a->y, a->z + dz, true).status == npc::NpcWorld::Relocated::Ok;
    }
    /// Moves a creature to (x, y) at once, as a walk of its own would have (its home with it).
    bool walk_to(uint64_t id, double x, double y) {
        const world::WorldActor* a = w.registry.find(id);
        return a && w.npcs->relocate(id, x, y, a->z, true).status == npc::NpcWorld::Relocated::Ok;
    }
};

/// The creatures of the data that are hostile to players, aggressive (a notice radius and a switch that is on) and linking, whose side is Neutral to the raiders (not Friendly, not Hostile): the golems and the
/// animated armour.  The first ones in the table's order; the test takes the first that the world makes a fighter of.
inline std::vector<std::string> neutral_to_the_raiders(Fixture& f, const npc::SensesTable& senses, const std::string& raider_path) {
    std::vector<std::string> out;
    const auto bp = f.motion.find(raider_path);
    if (!bp) return out;
    const std::vector<int64_t> bandit(bp->alignments.begin(), bp->alignments.end());
    for (const auto& [path, row] : f.motion.rows()) {
        const std::string leaf = leaf_of(path);
        if (leaf.find("Test") != std::string::npos || leaf.rfind("RVR_", 0) == 0 || leaf.rfind("Pet_", 0) == 0) continue;
        const std::vector<int64_t> other(row.alignments.begin(), row.alignments.end());
        if (f.data->relation(bandit, other) != combat::Relation::Neutral) continue;
        if (f.data->relation(other, combat::CombatData::player_alignments()) != combat::Relation::Hostile) continue;
        const npc::SensesRow* s = senses.find(path);
        if (!s || s->aggro_radius <= 0 || s->detect_players == 0 || s->link_radius <= 0) continue;
        out.push_back(path);
    }
    return out;
}

/// A creature of the data that is hostile to players, aggressive, linking and Friendly to the creature of `path` (a goblin beside a goblin): the first ones in the table's order.
inline std::vector<std::string> friends_of(Fixture& f, const npc::SensesTable& senses, const std::string& path, const char* leaf_prefix) {
    std::vector<std::string> out;
    const auto bp = f.motion.find(path);
    if (!bp) return out;
    const std::vector<int64_t> side(bp->alignments.begin(), bp->alignments.end());
    for (const auto& [other_path, row] : f.motion.rows()) {
        const std::string leaf = leaf_of(other_path);
        if (leaf.rfind(leaf_prefix, 0) != 0 || leaf.find("Test") != std::string::npos) continue;
        const std::vector<int64_t> other(row.alignments.begin(), row.alignments.end());
        if (f.data->relation(side, other) != combat::Relation::Friendly) continue;
        if (f.data->relation(other, combat::CombatData::player_alignments()) != combat::Relation::Hostile) continue;
        const npc::SensesRow* s = senses.find(other_path);
        if (!s || s->aggro_radius <= 0 || s->detect_players == 0 || s->link_radius <= 0) continue;
        out.push_back(other_path);
    }
    return out;
}

}  // namespace camp_pack

// P1: the data.  Every bandit and goblin Blueprint the senses table lists reads a link radius of 600 cm, except the Languid Goblin, which reads none (0); the world takes the number from the noticer's own row.
void test_the_camp_creatures_read_their_link_radius_from_the_senses_table(Fixture& f) {
    std::printf("the link radius: the bandit and goblin Blueprints read 600 cm from the senses table, the Languid Goblin 0\n");
    npc::SensesTable senses;
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::string error;
    const bool loaded = senses.load(dir + "npc_senses.tsv", dir + "npc_aggro_curves.tsv", error);
    CAMP_CHECKF(loaded, "the senses table loads (%s)", loaded ? "yes" : error.c_str());
    if (!loaded) return;
    size_t bandits = 0, bandits_600 = 0, goblins = 0, goblins_600 = 0, goblins_none = 0;
    std::string odd;
    for (const auto& [path, row] : f.motion.rows()) {
        const std::string leaf = camp_pack::leaf_of(path);
        const bool bandit = leaf.rfind("Bandit", 0) == 0 || leaf.rfind("CSB_", 0) == 0;
        const bool goblin = leaf.rfind("Goblin", 0) == 0;
        if (!bandit && !goblin) continue;
        const npc::SensesRow* s = senses.find(path);
        if (!s) continue;
        if (bandit) {
            ++bandits;
            bandits_600 += s->link_radius == 600.0 ? 1 : 0;
        } else if (s->link_radius == 600.0) {
            ++goblins;
            ++goblins_600;
        } else {
            ++goblins;
            ++goblins_none;
            odd += (odd.empty() ? "" : ", ") + leaf + " " + std::to_string(static_cast<int>(s->link_radius));
        }
        if (bandit && s->link_radius != 600.0) odd += (odd.empty() ? "" : ", ") + leaf + " " + std::to_string(static_cast<int>(s->link_radius));
    }
    std::printf("  bandit Blueprints with a senses row: %zu, reading 600: %zu; goblin Blueprints: %zu, reading 600: %zu, reading another number: %zu (%s)\n", bandits, bandits_600, goblins, goblins_600, goblins_none,
                odd.c_str());
    CAMP_CHECKF(bandits >= 100 && bandits_600 == bandits, "every bandit Blueprint with a senses row reads a link radius of 600 cm (%zu of %zu)", bandits_600, bandits);
    CAMP_CHECKF(goblins >= 50 && goblins_600 + goblins_none == goblins && goblins_none <= 1, "every goblin Blueprint with a senses row but one reads 600 cm (%zu of %zu)", goblins_600, goblins);
    for (const char* leaf : {"Bandit_Raider", "Bandit_Captain", "Bandit_Archer", "Bandit_Healer"}) {
        const std::string path = camp_fighters::path_of(f, leaf);
        const npc::SensesRow* s = path.empty() ? nullptr : senses.find(path);
        CAMP_CHECKF(s && s->link_radius == 600.0, "the %s reads a link radius of 600 cm (%.0f)", leaf, s ? s->link_radius : -1.0);
    }
    for (const char* leaf : {"Goblin_Shaman", "Goblin_Flayer"}) {
        const std::string path = camp_fighters::path_of(f, leaf);
        const npc::SensesRow* s = path.empty() ? nullptr : senses.find(path);
        CAMP_CHECKF(s && s->link_radius == 600.0, "the %s reads a link radius of 600 cm (%.0f)", leaf, s ? s->link_radius : -1.0);
    }
    const std::string languid = camp_fighters::path_of(f, "Goblin_LanguidGoblin");
    const npc::SensesRow* l = languid.empty() ? nullptr : senses.find(languid);
    CAMP_CHECKF(l && l->link_radius == 0.0, "the Languid Goblin's row has no link: it reads %.0f", l ? l->link_radius : -1.0);
}

AOC_REGISTER_TEST(test_the_camp_creatures_read_their_link_radius_from_the_senses_table);

// P2: a hit.  Three raiders stand in a line, A, B 500 cm from A and C 900 cm from A; the player, 50 m away, hits A.  A's fight begins in the hit's own step, and B's with it: B's CombatInfo names the player
// before the hit has returned, with the first-notice threat on its table; C, 900 cm from A, stays where it is until it notices him itself.
void test_a_hit_on_one_raider_brings_in_the_raiders_within_its_link_radius(Fixture& f) {
    std::printf("a hit on one raider: the raider 500 cm from it joins in the same step, the raider 900 cm from it does not, and notices him itself when he comes near\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const npc::SensesRow* row = s.senses.find(s.raider_path);
    CAMP_CHECKF(row && row->link_radius == 600.0, "the raider's senses row reads a link radius of %.0f cm", row ? row->link_radius : -1.0);
    const uint64_t a = s.raider(0, 0), b = s.raider(-500, 0), c = s.raider(-900, 0);
    CAMP_CHECK(a != 0 && b != 0 && c != 0, "three raiders are put in the world");
    if (a == 0 || b == 0 || c == 0) return;
    s.run(1.0);
    CAMP_CHECKF(s.idle(a) && s.idle(b) && s.idle(c) && s.target_of(a) == 0 && s.target_of(b) == 0 && s.target_of(c) == 0, "before the hit all three stand idle with no target (%s, %s, %s)", s.state_name(a), s.state_name(b),
                s.state_name(c));
    std::printf("  B is %.0f cm from A, C is %.0f cm from A and %.0f cm from B\n", s.dist3(a, b), s.dist3(a, c), s.dist3(b, c));
    const uint64_t joins_before = s.world.stats().pack_joins;
    s.hit(a);
    // (no tick has run since the hit: whatever the creatures do now is done in the hit's own step)
    std::printf("  hit A: A %s (target %llu), B %s (target %llu), C %s (target %llu)\n", s.state_name(a), static_cast<unsigned long long>(s.target_of(a)), s.state_name(b), static_cast<unsigned long long>(s.target_of(b)),
                s.state_name(c), static_cast<unsigned long long>(s.target_of(c)));
    CAMP_CHECKF(s.fighting(a) && s.target_of(a) == kPlayer, "the hit starts A's fight and its CombatInfo names the player (%s)", s.state_name(a));
    CAMP_CHECKF(s.fighting(b) && s.target_of(b) == kPlayer, "B, 500 cm from A, is in the fight in the same step and its CombatInfo names the player (%s, target %llu)", s.state_name(b),
                static_cast<unsigned long long>(s.target_of(b)));
    CAMP_CHECKF(s.idle(c) && s.target_of(c) == 0, "C, 900 cm from A, stands idle with no target (%s)", s.state_name(c));
    const npc::ai::NpcAi* b_ai = s.world.ai_of(b);
    CAMP_CHECKF(b_ai && s.threat_on(b, kPlayer) == b_ai->params().proximity_threat && s.threat_on(b, kPlayer) > 0, "B's threat on the player is the first-notice threat (%.2f; A's is %.2f)", s.threat_on(b, kPlayer),
                s.threat_on(a, kPlayer));
    CAMP_CHECKF(s.world.stats().pack_joins - joins_before == 1, "one creature joined through a link (%llu)", static_cast<unsigned long long>(s.world.stats().pack_joins - joins_before));
    // it goes on: B keeps fighting and C stays out of it while the player is 50 m away
    s.run(3.0);
    CAMP_CHECKF(s.fighting(a) && s.fighting(b) && s.idle(c) && s.target_of(c) == 0, "three seconds later A and B are still fighting and C is still idle (%s, %s, %s)", s.state_name(a), s.state_name(b), s.state_name(c));
    // C notices him itself when he comes within its hearing: that is no join
    s.place_player(-900, 700);
    s.run(3.0);
    CAMP_CHECKF(s.fighting(c) && s.target_of(c) == kPlayer, "C notices the player by itself when he stands 7 m from it (%s)", s.state_name(c));
    CAMP_CHECKF(s.world.stats().pack_joins - joins_before == 1, "...and that was no join through a link (%llu)", static_cast<unsigned long long>(s.world.stats().pack_joins - joins_before));
}

AOC_REGISTER_TEST(test_a_hit_on_one_raider_brings_in_the_raiders_within_its_link_radius);

// P3: a notice.  The player stands 8.5 m from A, in front of it, where only A can see him; B (500 cm behind A) and C (900 cm) are 13.5 m and 17.5 m from him, beyond what they notice.  A notices him at its look
// and B joins in the same tick: both names show the player in the same tick, in either order of the two actors' ids (the world looks at creatures in the order of their ids).  C notices him itself later.
void test_a_raider_that_notices_the_player_brings_in_its_neighbours_in_the_same_tick(Fixture& f) {
    std::printf("a raider that notices the player: the raider beside it names him in the same tick, whichever of the two is looked at first, and the one 900 cm away does not\n");
    using namespace camp_pack;
    for (const bool a_first : {true, false}) {
        std::printf(" (A is put in the world %s)\n", a_first ? "before B and C" : "after B and C");
        PackScene s(f, 5000, 0);
        CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
        if (!s.ready()) return;
        uint64_t a = 0, b = 0, c = 0;
        if (a_first) {
            a = s.raider(0, 0);
            b = s.raider(-500, 0);
            c = s.raider(-900, 0);
        } else {
            c = s.raider(-900, 0);
            b = s.raider(-500, 0);
            a = s.raider(0, 0);
        }
        CAMP_CHECK(a != 0 && b != 0 && c != 0, "three raiders are put in the world");
        if (a == 0 || b == 0 || c == 0) return;
        s.w.registry.modify(a, ::aoc::worldd::world::Change::State, [](::aoc::worldd::world::WorldActor& x) { x.yaw_degrees = 0; });   // (facing +X: the player at +x is in front of it)
        s.run(1.5);
        CAMP_CHECKF(s.idle(a) && s.idle(b) && s.idle(c), "the player is 50 m away: all three stand idle (%s, %s, %s)", s.state_name(a), s.state_name(b), s.state_name(c));
        s.place_player(850, 0);
        double first[3] = {-1, -1, -1};   // when each creature's CombatInfo first named the player
        const uint64_t ids[3] = {a, b, c};
        const double moved_at = s.now;
        for (int i = 0; i < 90 && first[0] < 0; ++i) {   // (up to 6 s: a creature looks for players every 2 s)
            s.run(kDt);
            for (int k = 0; k < 3; ++k) {
                if (first[k] < 0 && s.target_of(ids[k]) == kPlayer) first[k] = s.now;
            }
        }
        const npc::ai::NpcAi* b_ai = s.world.ai_of(b);
        std::printf("  the player moved to 8.5 m from A at t=%.3f; A named him at t=%.3f, B at t=%.3f, C at t=%.3f (-1: not yet); B is 1,350 cm and C 1,750 cm from him, B's notice radius is %.0f cm\n", moved_at, first[0], first[1],
                    first[2], b_ai ? b_ai->params().aggro_radius_cm : -1.0);
        CAMP_CHECKF(first[0] > moved_at, "A notices the player at one of its looks (t=%.3f)", first[0]);
        CAMP_CHECKF(first[1] == first[0], "B names the player in the same tick as A (A t=%.3f, B t=%.3f)", first[0], first[1]);
        CAMP_CHECKF(b_ai && 1350.0 > b_ai->params().aggro_radius_cm, "B could not have noticed him itself: he is 1,350 cm from it and its notice radius is %.0f cm", b_ai ? b_ai->params().aggro_radius_cm : -1.0);
        CAMP_CHECKF(first[2] < 0 && s.idle(c), "C, 900 cm from A, has not named him (%s)", s.state_name(c));
        CAMP_CHECKF(s.world.stats().pack_joins == 1, "one creature joined through a link (%llu)", static_cast<unsigned long long>(s.world.stats().pack_joins));
        // C notices him by itself later, as it does without the link
        s.place_player(-900, 700);
        s.run(3.0);
        CAMP_CHECKF(s.fighting(c) && s.target_of(c) == kPlayer && s.world.stats().pack_joins == 1, "C notices the player by itself when he stands 7 m from it, and that is no join (%s, %llu joins)", s.state_name(c),
                    static_cast<unsigned long long>(s.world.stats().pack_joins));
    }
}

AOC_REGISTER_TEST(test_a_raider_that_notices_the_player_brings_in_its_neighbours_in_the_same_tick);

// P4: one hop.  B is 500 cm from A and C is 500 cm from B but 900 cm from A: A's fight pulls B and B pulls no one, even when B is hurt in its turn.  A fight B begins itself pulls C (the marker of the link
// clears when B resets: reset B at once, hit it, and C, which stands 500 cm from it, joins).
void test_a_raider_that_joined_pulls_no_one_further(Fixture& f) {
    std::printf("one hop: the raider that joined pulls no one, but it pulls its neighbours for a fight it begins itself after a reset\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const uint64_t a = s.raider(0, 0), b = s.raider(-500, 0), c = s.raider(-810, 392);
    CAMP_CHECK(a != 0 && b != 0 && c != 0, "three raiders are put in the world");
    if (a == 0 || b == 0 || c == 0) return;
    s.run(1.0);
    std::printf("  B is %.0f cm from A, C is %.0f cm from B and %.0f cm from A\n", s.dist3(a, b), s.dist3(b, c), s.dist3(a, c));
    CAMP_CHECKF(s.dist3(a, b) < 600 && s.dist3(b, c) < 600 && s.dist3(a, c) > 600, "the layout is the contract's: C is within 600 cm of B and farther than 600 cm from A (%.0f, %.0f, %.0f)", s.dist3(a, b), s.dist3(b, c),
                s.dist3(a, c));
    s.hit(a);
    CAMP_CHECKF(s.fighting(a) && s.fighting(b) && s.target_of(b) == kPlayer, "the hit on A starts A's fight and pulls B (%s, %s)", s.state_name(a), s.state_name(b));
    CAMP_CHECKF(s.idle(c) && s.target_of(c) == 0, "C, 500 cm from B and 900 cm from A, is not pulled: B pulls no one (%s, target %llu)", s.state_name(c), static_cast<unsigned long long>(s.target_of(c)));
    s.run(3.0);
    CAMP_CHECKF(s.idle(c) && s.target_of(c) == 0, "three seconds on, C is still idle (%s)", s.state_name(c));
    // B is hurt in its turn: it is already fighting, so nothing begins and nothing links
    s.hit(b);
    s.run(1.0);
    CAMP_CHECKF(s.idle(c) && s.world.stats().pack_joins == 1, "B is hit while it fights: C is still idle and only B has joined (%s, %llu joins)", s.state_name(c), static_cast<unsigned long long>(s.world.stats().pack_joins));
    // a fresh world: B is reset at once and begins a fight of its own
    PackScene t(f, 5000, 0);
    CAMP_CHECK(t.ready(), "a second world is made");
    if (!t.ready()) return;
    const uint64_t a2 = t.raider(0, 0), b2 = t.raider(-500, 0), c2 = t.raider(-810, 392);
    if (a2 == 0 || b2 == 0 || c2 == 0) return;
    t.run(1.0);
    t.hit(a2);
    CAMP_CHECKF(t.fighting(b2) && t.idle(c2), "the hit on A pulls B and not C (%s, %s)", t.state_name(b2), t.state_name(c2));
    t.world.gm_reset(b2, t.now);   // (its fight is over as after a broken leash)
    t.run(0.5);
    CAMP_CHECKF(t.idle(b2) && t.target_of(b2) == 0, "B is reset and idle again, with no target (%s)", t.state_name(b2));
    t.hit(b2);
    CAMP_CHECKF(t.fighting(b2) && t.fighting(c2) && t.target_of(c2) == kPlayer, "hit on its own now, B begins a fight of its own and pulls C, 500 cm from it (%s, %s)", t.state_name(b2), t.state_name(c2));
    CAMP_CHECKF(t.world.stats().pack_joins == 2, "two joins in all: B through A's link and C through B's (%llu)", static_cast<unsigned long long>(t.world.stats().pack_joins));
}

AOC_REGISTER_TEST(test_a_raider_that_joined_pulls_no_one_further);

// P5: the distance is the full 3D distance between the two creatures, and the radius is the noticer's own 600 cm: a raider 450 cm away on the ground but 450 cm up (636 cm) does not join, one 400 cm away and
// 300 cm up (500 cm) does; 590 cm joins and 610 cm does not.
void test_the_link_reaches_by_the_full_distance_within_the_radius(Fixture& f) {
    std::printf("the link's reach: 3D distance, 600 cm: 590 cm joins and 610 cm does not; 450 cm along and 450 cm up (636 cm) does not, 400 along and 300 up (500 cm) does\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const uint64_t a = s.raider(0, 0);
    const uint64_t in = s.raider(-590, 0), out = s.raider(0, 610), high = s.raider(0, -450), near_up = s.raider(400, 0);
    // (the two above-ground ones are raised once they stand)
    CAMP_CHECK(a != 0 && in != 0 && out != 0 && high != 0 && near_up != 0, "five raiders are put in the world");
    if (a == 0 || in == 0 || out == 0 || high == 0 || near_up == 0) return;
    s.run(1.0);
    // `high` is 450 cm south of A: it is raised 450 cm; `near_up` is 400 cm east of A: raised 300 cm
    CAMP_CHECK(s.lift(high, 450.0) && s.lift(near_up, 300.0), "the two raiders are raised above the ground");
    s.run(0.5);
    std::printf("  from A: 590 cm west %.0f (on the ground %.0f), 610 cm north %.0f, 450 cm south raised %.0f (on the ground %.0f), 400 cm east raised %.0f (on the ground %.0f)\n", s.dist3(a, in), s.flat(a, in), s.dist3(a, out),
                s.dist3(a, high), s.flat(a, high), s.dist3(a, near_up), s.flat(a, near_up));
    CAMP_CHECKF(s.dist3(a, in) < 600 && s.dist3(a, out) > 600 && s.dist3(a, high) > 600 && s.flat(a, high) < 600 && s.dist3(a, near_up) < 600, "the layout holds after the raise (%.0f, %.0f, %.0f, %.0f)", s.dist3(a, in), s.dist3(a, out),
                s.dist3(a, high), s.dist3(a, near_up));
    s.hit(a);
    CAMP_CHECKF(s.fighting(in) && s.target_of(in) == kPlayer, "the raider at 590 cm joins (%s)", s.state_name(in));
    CAMP_CHECKF(s.idle(out), "the raider at 610 cm does not (%s)", s.state_name(out));
    CAMP_CHECKF(s.idle(high), "the raider 450 cm along and 450 cm up, 636 cm away, does not join though it is within 600 cm on the ground (%s)", s.state_name(high));
    CAMP_CHECKF(s.fighting(near_up), "the raider 400 cm along and 300 cm up, 500 cm away, joins (%s)", s.state_name(near_up));
}

AOC_REGISTER_TEST(test_the_link_reaches_by_the_full_distance_within_the_radius);

// P6: who joins.  Beside A: a raider (joins), a raider whose data switches its aggro off (does not), and a creature of a Neutral side that is aggressive and hostile to players (does not; the same creature
// does fight the player when he comes near it).
void test_only_a_friendly_aggressive_creature_joins_the_fight(Fixture& f) {
    std::printf("who joins: the Friendly aggressive raider does; the raider that never starts a fight and the Neutral aggressive creature do not\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const std::vector<std::string> candidates = neutral_to_the_raiders(f, s.senses, s.raider_path);
    CAMP_CHECKF(!candidates.empty(), "the data has aggressive creatures hostile to players whose side is Neutral to the raiders (%zu)", candidates.size());
    const uint64_t a = s.raider(0, 0), friend_id = s.raider(300, 0), timid = s.raider(0, -300, true);
    CAMP_CHECK(a != 0 && friend_id != 0 && timid != 0, "A, a raider beside it and a raider that never starts a fight are put in the world");
    if (a == 0 || friend_id == 0 || timid == 0 || candidates.empty()) return;
    uint64_t neutral = 0;
    std::string neutral_leaf;
    for (const std::string& path : candidates) {
        const uint64_t id = s.spawn(path, 0, 300, 7);
        if (id == 0) continue;
        s.run(0.3);
        const bool fighter = s.world.fighter_of(id) != nullptr;   // (it becomes a combatant, when its stats run)
        const npc::ai::NpcAi* ai = s.world.ai_of(id);
        if (fighter && ai && ai->params().proximity_aggro) {
            neutral = id;
            neutral_leaf = leaf_of(path);
            break;
        }
    }
    CAMP_CHECKF(neutral != 0, "one of them is a fighter of the world that starts fights by noticing (%s)", neutral_leaf.c_str());
    if (neutral == 0) return;
    s.run(0.7);
    const npc::ai::NpcAi* t_ai = s.world.ai_of(timid);
    CAMP_CHECKF(t_ai && !t_ai->params().proximity_aggro, "the raider whose data switches its aggro off starts no fight by noticing");
    const auto bp = f.motion.find(s.raider_path);
    const auto nbp = f.motion.find(s.w.registry.find(neutral)->npc.archetype);
    const std::vector<int64_t> raider_side(bp->alignments.begin(), bp->alignments.end()), neutral_side(nbp->alignments.begin(), nbp->alignments.end());
    CAMP_CHECK(f.data->relation(raider_side, neutral_side) == combat::Relation::Neutral && f.data->relation(neutral_side, combat::CombatData::player_alignments()) == combat::Relation::Hostile,
               "the creature's side is Neutral to the raiders and hostile to players");
    std::printf("  beside A: a raider at %.0f cm, a raider that never starts a fight at %.0f cm, the %s (Neutral to the raiders) at %.0f cm\n", s.dist3(a, friend_id), s.dist3(a, timid), neutral_leaf.c_str(), s.dist3(a, neutral));
    CAMP_CHECKF(s.idle(a) && s.idle(friend_id) && s.idle(timid) && s.idle(neutral), "all four stand idle before the hit (%s, %s, %s, %s)", s.state_name(a), s.state_name(friend_id), s.state_name(timid), s.state_name(neutral));
    s.hit(a);
    CAMP_CHECKF(s.fighting(friend_id) && s.target_of(friend_id) == kPlayer, "the raider beside A joins (%s)", s.state_name(friend_id));
    CAMP_CHECKF(s.idle(timid) && s.target_of(timid) == 0, "the raider that never starts a fight does not (%s)", s.state_name(timid));
    CAMP_CHECKF(s.idle(neutral) && s.target_of(neutral) == 0, "the Neutral creature does not (%s)", s.state_name(neutral));
    s.run(1.0);
    CAMP_CHECKF(s.idle(timid) && s.idle(neutral), "a second later they are still idle (%s, %s)", s.state_name(timid), s.state_name(neutral));
    CAMP_CHECKF(s.world.stats().pack_joins == 1, "one creature joined through a link (%llu)", static_cast<unsigned long long>(s.world.stats().pack_joins));
    // they are fighters all the same: the Neutral creature fights the player when he comes near it, and the quiet raider fights back when it is hurt
    s.hit(timid);
    CAMP_CHECKF(s.fighting(timid), "the raider that never starts a fight does fight back when it is hurt (%s)", s.state_name(timid));
    s.place_player(0, 900);
    s.run(3.0);
    CAMP_CHECKF(s.fighting(neutral), "the Neutral creature notices the player by itself when he stands 6 m from it (%s)", s.state_name(neutral));
}

AOC_REGISTER_TEST(test_only_a_friendly_aggressive_creature_joins_the_fight);

// P7: a creature that is resetting does not join, and neither does one that is dead.  E stands 300 cm from A and is sent home (reset) from 45 m away at the moment A is hit; a dead raider lies 300 cm from A.
void test_a_resetting_creature_and_a_dead_one_do_not_join(Fixture& f) {
    std::printf("who does not join: a raider that is resetting (walking home), a raider that is dead; a raider beside them joins\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 4500);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const uint64_t e = s.raider(0, 0), a = s.raider(300, 4500), live = s.raider(300, 4800), dead = s.raider(300, 4200);
    CAMP_CHECK(e != 0 && a != 0 && live != 0 && dead != 0, "four raiders are put in the world");
    if (e == 0 || a == 0 || live == 0 || dead == 0) return;
    s.run(1.0);
    s.hit(dead, 1.0e9);
    CAMP_CHECKF(s.state(dead) && *s.state(dead) == npc::ai::State::Dead, "a raider is killed by a hit (%s)", s.state_name(dead));
    // E is put 45 m from its home, 300 cm from A, and sent walking home
    CAMP_CHECK(s.walk_to(e, 0, 4500), "E is put 45 m from its home");
    s.w.npcs->restore_home(e, nullptr);
    const combat::CombatWorld::GmReset reset = s.world.gm_reset(e, s.now);
    CAMP_CHECKF(reset == combat::CombatWorld::GmReset::Walking && s.state(e) && *s.state(e) == npc::ai::State::Reset, "E is resetting, walking home (%s)", s.state_name(e));
    std::printf("  beside A: E resetting at %.0f cm, a dead raider at %.0f cm, a living raider at %.0f cm\n", s.dist3(a, e), s.dist3(a, dead), s.dist3(a, live));
    s.hit(a);
    CAMP_CHECKF(s.fighting(live) && s.target_of(live) == kPlayer, "the living raider beside A joins (%s)", s.state_name(live));
    CAMP_CHECKF(s.state(e) && *s.state(e) == npc::ai::State::Reset && s.target_of(e) == 0, "E, resetting, does not join and goes on walking home (%s, target %llu)", s.state_name(e), static_cast<unsigned long long>(s.target_of(e)));
    CAMP_CHECKF(s.state(dead) && *s.state(dead) == npc::ai::State::Dead && s.target_of(dead) == 0, "the dead raider does not join and stays dead (%s)", s.state_name(dead));
    s.run(1.0);
    CAMP_CHECKF(s.state(e) && *s.state(e) == npc::ai::State::Reset && s.state(dead) && *s.state(dead) == npc::ai::State::Dead, "a second later E is still walking home and the dead raider is still dead (%s, %s)", s.state_name(e),
                s.state_name(dead));
    CAMP_CHECKF(s.world.stats().pack_joins == 1, "one creature joined through a link (%llu)", static_cast<unsigned long long>(s.world.stats().pack_joins));
}

AOC_REGISTER_TEST(test_a_resetting_creature_and_a_dead_one_do_not_join);

// P8: a creature that is already fighting links nobody new.  A's fight began with no one beside it; a raider then walks up to 300 cm from it and the player hits A again (twice): the raider stays idle.  A fight A
// begins again after a reset links it.
void test_a_creature_that_keeps_fighting_links_nobody_new(Fixture& f) {
    std::printf("a creature that keeps fighting links nobody: hit again with a raider beside it, nothing joins; its next fight after a reset does link\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const uint64_t a = s.raider(0, 0), d = s.raider(0, 1500);
    CAMP_CHECK(a != 0 && d != 0, "A and a raider 1,500 cm from it are put in the world");
    if (a == 0 || d == 0) return;
    s.run(1.0);
    s.hit(a);
    CAMP_CHECKF(s.fighting(a) && s.idle(d) && s.world.stats().pack_joins == 0, "A's fight begins with no one within its link radius: the raider 1,500 cm away stays idle (%s, %s, %llu joins)", s.state_name(a), s.state_name(d),
                static_cast<unsigned long long>(s.world.stats().pack_joins));
    CAMP_CHECK(s.walk_to(d, 0, 300), "the raider walks up to A");   // (A stands where its fight began: it has not moved yet)
    s.hit(a);
    s.run(0.5);
    s.hit(a);
    const double gap = s.dist3(a, d);
    s.run(1.0);
    std::printf("  A has moved on; at the second hit the raider was %.0f cm from it\n", gap);
    CAMP_CHECKF(s.idle(d) && s.target_of(d) == 0 && s.world.stats().pack_joins == 0, "A hit twice more while it fights: the raider stays idle and nothing joined (%s, %llu joins)", s.state_name(d),
                static_cast<unsigned long long>(s.world.stats().pack_joins));
    // a fight A begins again after a reset links
    PackScene t(f, 5000, 0);
    CAMP_CHECK(t.ready(), "a second world is made");
    if (!t.ready()) return;
    const uint64_t a2 = t.raider(0, 0), d2 = t.raider(0, 300);
    if (a2 == 0 || d2 == 0) return;
    t.run(1.0);
    t.hit(a2);
    CAMP_CHECKF(t.fighting(a2) && t.fighting(d2), "the first hit pulls the raider 300 cm away (%s, %s)", t.state_name(a2), t.state_name(d2));
    t.world.gm_reset(a2, t.now);
    t.world.gm_reset(d2, t.now);
    t.run(0.5);
    CAMP_CHECKF(t.idle(a2) && t.idle(d2), "both are reset and idle again (%s, %s)", t.state_name(a2), t.state_name(d2));
    t.hit(a2);
    CAMP_CHECKF(t.fighting(a2) && t.fighting(d2) && t.world.stats().pack_joins == 2, "hit again after the reset, A's new fight pulls the raider again (%s, %s, %llu joins)", t.state_name(a2), t.state_name(d2),
                static_cast<unsigned long long>(t.world.stats().pack_joins));
}

AOC_REGISTER_TEST(test_a_creature_that_keeps_fighting_links_nobody_new);

// P9: a noticer that dies in the hit that would have started its fight links no one.
void test_a_noticer_that_dies_links_no_one(Fixture& f) {
    std::printf("a raider killed by the hit that would have started its fight pulls no one\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const uint64_t a = s.raider(0, 0), b = s.raider(-300, 0);
    if (a == 0 || b == 0) return;
    s.run(1.0);
    s.hit(a, 1.0e9);
    CAMP_CHECKF(s.state(a) && *s.state(a) == npc::ai::State::Dead, "A dies of the hit (%s)", s.state_name(a));
    s.run(1.0);
    CAMP_CHECKF(s.idle(b) && s.target_of(b) == 0 && s.world.stats().pack_joins == 0, "the raider 300 cm from it stays idle (%s, %llu joins)", s.state_name(b), static_cast<unsigned long long>(s.world.stats().pack_joins));
}

AOC_REGISTER_TEST(test_a_noticer_that_dies_links_no_one);

// P10: what a joined creature already fights keeps the lead.  B has another player on its table (50 threat, told of him in the same step) when A's fight pulls it: it fights him, with the first player on its table
// at the first-notice threat only.
void test_a_creature_that_joins_keeps_the_lead_of_what_it_already_fights(Fixture& f) {
    std::printf("a raider with a larger threat on its table than the link gives keeps its target when it is pulled in\n");
    using namespace camp_pack;
    ability_rig::Rig rig2(4, 20, {});
    CAMP_CHECK(rig2.ok(), "a second player's rig is made");
    if (!rig2.ok()) return;
    combat_rig::FakePlayer other(rig2, 78, {5000, 500, 1098});
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    s.world.add_player(&other);
    const uint64_t a = s.raider(0, 0), b = s.raider(-400, 0);
    if (a == 0 || b == 0) return;
    s.run(1.0);
    s.world.add_threat(b, 78, 50.0, s.now);   // (the second player hurt B this step: it has not looked yet)
    CAMP_CHECKF(s.idle(b), "B has the second player on its table and has not begun its fight (%s)", s.state_name(b));
    s.hit(a);
    std::printf("  B: %s, target %llu, threat on the first player %.2f, on the second %.2f\n", s.state_name(b), static_cast<unsigned long long>(s.target_of(b)), s.threat_on(b, kPlayer), s.threat_on(b, 78));
    CAMP_CHECKF(s.fighting(b) && s.target_of(b) == 78, "A's hit pulls B in and B keeps fighting the second player (%s, target %llu)", s.state_name(b), static_cast<unsigned long long>(s.target_of(b)));
    const npc::ai::NpcAi* b_ai = s.world.ai_of(b);
    CAMP_CHECKF(b_ai && s.threat_on(b, kPlayer) == b_ai->params().proximity_threat && s.threat_on(b, 78) == 50.0, "...with the first player on its table at the first-notice threat (%.2f) and the second at 50", s.threat_on(b, kPlayer));
    CAMP_CHECKF(s.fighting(a) && s.target_of(a) == kPlayer, "A fights the first player (%s)", s.state_name(a));
}

AOC_REGISTER_TEST(test_a_creature_that_joins_keeps_the_lead_of_what_it_already_fights);

// P11: the radius is the noticer's own row.  With the raider's row at 600 a neighbour 250, 400 and 590 cm away joins; at 300 only the one at 250; with a blank link or 0 none; a creature no senses row lists links
// no one.  (The table of each world is one row for the raiders, with the same numbers as the data's.)
void test_the_radius_is_the_noticers_own_row_and_a_creature_with_none_links_no_one(Fixture& f) {
    std::printf("the radius is the noticer's own row: 600 joins 250, 400 and 590 cm; 300 joins only 250 cm; a blank cell, 0 and no row link no one\n");
    using namespace camp_pack;
    const std::string raider_path = camp_fighters::path_of(f, "Bandit_Raider");
    CAMP_CHECK(!raider_path.empty(), "the Blueprint table has the raider");
    if (raider_path.empty()) return;
    struct Case {
        const char* label;
        std::string table;
        bool        expect[3];
    };
    const Case cases[] = {
        {"link 600", senses_text(raider_path, "600"), {true, true, true}},
        {"link 300", senses_text(raider_path, "300"), {true, false, false}},
        {"link 0", senses_text(raider_path, "0"), {false, false, false}},
        {"blank link", senses_text(raider_path, ""), {false, false, false}},
        {"no row", senses_text("/Game/Nothing/Nobody.Default__Nobody_C", "600"), {false, false, false}},
    };
    for (const Case& c : cases) {
        PackScene s(f, 5000, 0, &c.table);
        CAMP_CHECKF(s.ready(), "[%s] the camp's world is made (%s)", c.label, s.ready() ? "yes" : "no");
        if (!s.ready()) return;
        const uint64_t a = s.raider(0, 0), n[3] = {s.raider(-250, 0), s.raider(0, -400), s.raider(590, 0)};
        if (a == 0 || n[0] == 0 || n[1] == 0 || n[2] == 0) return;
        s.run(1.0);
        s.hit(a);
        std::string joined;
        for (int i = 0; i < 3; ++i) joined += s.fighting(n[i]) ? "J" : "-";
        std::printf("  [%s] A %s; the neighbours at 250, 400 and 590 cm: %s\n", c.label, s.state_name(a), joined.c_str());
        CAMP_CHECKF(s.fighting(a), "[%s] the hit starts A's fight (%s)", c.label, s.state_name(a));
        for (int i = 0; i < 3; ++i) {
            const double at[3] = {250, 400, 590};
            CAMP_CHECKF(s.fighting(n[i]) == c.expect[i], "[%s] the neighbour at %.0f cm %s", c.label, at[i], c.expect[i] ? "joins" : "stays idle");
        }
    }
}

AOC_REGISTER_TEST(test_the_radius_is_the_noticers_own_row_and_a_creature_with_none_links_no_one);

// P12: the real Blueprint with no link.  The Languid Goblin's row reads 0: hurt, it fights, and a goblin beside it does not join; the same goblin beside a goblin that does link joins.
void test_a_languid_goblin_that_is_hurt_links_no_one(Fixture& f) {
    std::printf("the Languid Goblin (its row has no link): hurt, it fights back and a goblin 300 cm from it stays idle; a goblin hurt beside another goblin pulls it\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const std::string languid = camp_fighters::path_of(f, "Goblin_LanguidGoblin");
    const npc::SensesRow* row = languid.empty() ? nullptr : s.senses.find(languid);
    CAMP_CHECKF(row && row->link_radius == 0.0, "the Languid Goblin's row reads a link radius of %.0f", row ? row->link_radius : -1.0);
    if (!row) return;
    const std::vector<std::string> friends = friends_of(f, s.senses, languid, "Goblin_");
    CAMP_CHECKF(!friends.empty(), "the data has aggressive goblins hostile to players that are Friendly to the Languid Goblin (%zu)", friends.size());
    if (friends.empty()) return;
    const std::string friend_leaf = leaf_of(friends.front());
    const uint64_t l = s.spawn(languid, 0, 0, 7), buddy = s.spawn(friends.front(), 300, 0, 7), g1 = s.spawn(friends.front(), 0, 3000, 7), g2 = s.spawn(friends.front(), 300, 3000, 7);
    CAMP_CHECK(l != 0 && buddy != 0 && g1 != 0 && g2 != 0, "the Languid Goblin and goblins beside it and beside each other are put in the world");
    if (l == 0 || buddy == 0 || g1 == 0 || g2 == 0) return;
    s.run(1.0);
    const npc::ai::NpcAi* g_ai = s.world.ai_of(g1);
    CAMP_CHECKF(g_ai && g_ai->params().proximity_aggro && s.world.fighter_of(buddy) != nullptr, "the %s is an aggressive fighter of the world", friend_leaf.c_str());
    s.hit(l);
    CAMP_CHECKF(s.fighting(l), "hurt, the Languid Goblin fights back (%s)", s.state_name(l));
    CAMP_CHECKF(s.idle(buddy) && s.target_of(buddy) == 0, "the %s 300 cm from it does not join: its row has no link (%s)", friend_leaf.c_str(), s.state_name(buddy));
    s.hit(g1);
    CAMP_CHECKF(s.fighting(g1) && s.fighting(g2) && s.target_of(g2) == kPlayer, "a %s hurt beside another %s pulls it: the same pair, with a row that links (%s, %s)", friend_leaf.c_str(), friend_leaf.c_str(), s.state_name(g1), s.state_name(g2));
}

AOC_REGISTER_TEST(test_a_languid_goblin_that_is_hurt_links_no_one);
