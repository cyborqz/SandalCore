// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_camp_archers_healers_tests.inc
//
//  Registered tests of test_worldd_combat: the archers and the healers of the bandit camps.  The camps' raiders, captains and arsonists were in the world with their fights; the archers and the
//  healers stand with them now.  An archer keeps its distance (its tree's arrival 3,750 cm, its reach 4,000 cm) and shoots its longbow shot, each arrow leaving at its montage's notify
//  and landing when it arrives, the cast naming the player's collision cylinder in full.  A healer heals a hurt bandit with Relief: the ally its tree's selector picks (the most hurt of the creatures
//  on its side within 25 m and below 60 % of their health) rises by the hit's own Health term, worked out by the resolver every hit goes through, and by no more than it is missing; with no such ally
//  the healer shoots its Radiant Shot at the player.  A heal draws no threat, and it never lands on a player, an enemy of the bandits, or a creature that has died.
//  (included by the test program through its registered list; every test registers itself, see tests/README.md)
// ============================================================================

// These checks print their own passing line too, so a green run quotes the [ok ] line of the check that failed in the red one.
// (One printf for the whole line: the world's log writes to the same console between two calls.)
#define CAMP_CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", msg); std::fflush(stdout); ++g_fail; } \
} while (0)
#define CAMP_CHECKF(cond, ...) do { \
    char camp_line[1024]; \
    std::snprintf(camp_line, sizeof camp_line, __VA_ARGS__); \
    if (cond) { std::printf("  [ok ] %s\n", camp_line); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", camp_line); std::fflush(stdout); ++g_fail; } \
} while (0)

namespace camp_fighters {

/// The Blueprints the camps' archers and healers are made from where a served region places them (by their class names), and the ones of the same families that stay out of the world.
constexpr const char* kArchers[] = {"Bandit_Archer", "Bandit_Archer1", "Bandit_Archer_RareSpawn_FynnScoutMaster", "CSB_Forsaken_Blades_Archer"};
constexpr const char* kHealers[] = {"Bandit_Healer", "Bandit_Healer1", "CSB_Bandit_Healer_StateTree"};
constexpr const char* kLeftOut[] = {"Bandit_Archer2", "Bandit_Archer3", "Bandit_Archer_Dunir", "Bandit_Archer_Pirate", "Bandit_Archer_GCDTest", "Bandit_Healer2", "Bandit_Healer3", "Bandit_Healer_Dunir", "Bandit_Healer_Pirate", "Bandit_Healer_Withered",
                                       "Bandit_Healer_Withered1", "Bandit_Healer_Withered2", "Bandit_Healer_Withered3", "Bandit_Healer_Elite_EventScaled"};

constexpr int64_t kReliefAbility = 6064629217140670466ll;   // Bandit_Healer_ReliefTouch ("Relief")
constexpr int64_t kReliefHit = 6064629217149648901ll;       // ... its hit: Self and Ally, Health 3 x the heal formula (expression 544)
constexpr int64_t kWoundRelief = 6064634093522584268ll;     // ... and the effect it puts on the ally
constexpr int64_t kRadiantShot = 6064629217121271808ll;     // Bandit_Healer_DivineShot ("Radiant Shot")
constexpr double  kDt = 1.0 / 15.0;
/// The levels the heal tests use: the healer's, a raider whose Health is more than the heal (the heal lands whole) and a raider whose Health is less (the heal is capped).
constexpr int     kHealerLevel = 7, kBigAllyLevel = 60, kSmallAllyLevel = 1;

/// The Blueprint of a class name ("Bandit_Archer"): its path in the motion table; empty when the table has none.
inline std::string path_of(Fixture& f, const std::string& leaf) {
    return creature_path(f, ("/" + leaf + ".Default__" + leaf + "_C").c_str());
}

/// A world of one player and the creatures a test puts beside him, driven by the test: the real creature tables, each Blueprint made as the world makes it (a recorded guard's open with the abilities
/// of its tree), and the casts of each creature as the client sees them begin.
struct Scene {
    Fixture&                                            f;
    combat::NpcAbilityData                              tables;
    bool                                                loaded = false;
    Rig                                                 rig;
    combat_rig::World                                   w;
    combat::NpcStatBook                                 book;
    combat::CombatWorld                                 world;
    combat_rig::FakePlayer                              player;
    std::map<std::string, std::unique_ptr<BanditOpen>> opens;
    std::map<uint64_t, pick_tests::PickLog>             logs;

    /// `scan_cm`: how far from a player the world looks at creatures (0: the world's own 35 m).
    explicit Scene(Fixture& fixture, double px = 0, double py = 700, double scan_cm = 0)
        : f(fixture), rig(4, 20, {}), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, config(scan_cm)), player(rig, 77, {px, py, 1098}) {
        loaded = load_creature_tables(tables);
        world.set_ability_data(&tables);
        world.add_player(&player);
    }
    static combat::CombatWorldConfig config(double scan_cm) {
        combat::CombatWorldConfig c;
        c.seed = 5;
        if (scan_cm > 0) c.scan_radius_cm = scan_cm;
        return c;
    }
    bool ok() const { return loaded && rig.ok() && w.problem.empty(); }
    /// Puts the creature of `path` at (x, y).  `timid`: it notices nobody (an ally that stands by).  0 when it cannot be made.
    uint64_t spawn(const std::string& path, double x, double y, int level = 7, bool timid = false, double aggro = 900) {
        const auto bp = f.motion.find(path);
        if (!bp || !loaded) return 0;
        std::unique_ptr<BanditOpen>& slot = opens[path];
        if (!slot) {
            slot = std::make_unique<BanditOpen>();
            if (!make_bandit_open(f, tables, path, *slot)) slot->open = nullptr;   // (a Blueprint the world does not open itself stands in with the recorded Wolf's body)
        }
        const uint64_t id = w.spawn(path, x, y, level, aggro, bp->half_height, slot->open, &*bp);
        if (id == 0) return 0;
        if (timid) w.registry.find(id)->npc.aggro_off = true;
        logs[id];
        return id;
    }
    void tick(double now, bool keep_player_whole = true) {
        if (keep_player_whole) {
            if (const stats::StatValue* max = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max->value);   // (the fight is about the creatures, not the player's life)
        }
        const combat::Vec3 at = player.rig_fighter().position();
        w.npcs->note_player(77, at.x, at.y, now);
        w.npcs->tick(now);
        world.tick(now);
        for (auto& [id, log] : logs) log.look(w.registry, id, now);
    }
    double health(uint64_t actor) {
        combat::Fighter* fighter = world.fighter_of(actor);
        const stats::StatValue* h = fighter ? fighter->stats().find(content::kGuidHealth) : nullptr;
        return h ? h->value : -1.0;
    }
    double max_health(uint64_t actor) {
        combat::Fighter* fighter = world.fighter_of(actor);
        const stats::StatValue* h = fighter ? fighter->stats().find(content::kGuidMaxHealth) : nullptr;
        return h ? h->value : -1.0;
    }
    /// Sets a creature's Health to a share of its maximum, in its stats and in what its clients are shown (its replicated Health item).
    void set_fraction(uint64_t actor, double fraction) {
        combat::Fighter* fighter = world.fighter_of(actor);
        if (!fighter) return;
        const float value = static_cast<float>(max_health(actor) * fraction);
        fighter->stats().set_current(content::kGuidHealth, value);
        combat::write_stat(w.registry, actor, content::kGuidHealth, value);
    }
    /// The Health the clients hold for the creature now (its replicated item), -1 when it has none.
    double shown_health(uint64_t actor) {
        const world::WorldActor* a = w.registry.find(actor);
        float v = -1.0f;
        return a && combat::read_stat(*a, content::kGuidHealth, v) ? static_cast<double>(v) : -1.0;
    }
    int wound_relief_from(uint64_t ally, uint64_t healer) const { return world.effect_stacks_from(ally, kWoundRelief, healer); }
};

/// What Relief's hit gives `healer` on `ally` as the two stand now, worked out by the resolver every hit goes through (the world's own, with its own dice: a heal rolls only the critical).
struct Relief {
    bool        ok = false;
    double      health = 0;   // the Health term of the hit
    uint8_t     flags = 0;
    std::string why;
};

inline Relief resolve_heal(Fixture& f, Scene& s, uint64_t healer, uint64_t ally, int64_t ability_guid, int64_t hit_guid) {
    Relief out;
    const abilities::AbilityDef* ability = f.catalog->ability(ability_guid);
    const abilities::HitDef* hit = f.catalog->hit(hit_guid);
    combat::Fighter* from = s.world.fighter_of(healer);
    combat::Fighter* to = s.world.fighter_of(ally);
    if (!ability || !hit || !from || !to) return out;
    combat::HitResolver probe(*f.catalog, *f.data, 1);
    combat::HitMeta meta;
    meta.source_type = content::kSourceTypeAbility;
    meta.source_guid = ability->row.guid;
    meta.ability_tags = ability->row.tags;
    meta.targets = 1;
    meta.instigator_actor = healer;
    meta.target_actor = ally;
    combat::Resolved r;
    if (!probe.resolve(*from, *to, *hit, meta, r, out.why)) return out;
    out.ok = true;
    out.flags = r.flags;
    for (const combat::ResolvedMod& m : r.mods) {
        if (m.stat_guid == content::kGuidHealth) out.health += m.value;
    }
    return out;
}

inline Relief resolve_relief(Fixture& f, Scene& s, uint64_t healer, uint64_t ally) { return resolve_heal(f, s, healer, ally, kReliefAbility, kReliefHit); }

/// The Health the update of an actor's stats component says (the StatRepInt32EveryoneProxy item of Health in the update the world has pending): none when the update has no such item.
inline std::optional<float> health_in_update(world::WorldActor& actor, aoc::protocol::repl::ActorShadow& shadow) {
    namespace repl = aoc::protocol::repl;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_update_blocks(actor.actor, shadow, blocks)) return std::nullopt;
    std::optional<float> out;
    for (const repl::ContentBlock& b : blocks) {
        if (!b.sub || !b.sub->obj.schema || std::string(b.sub->obj.schema->name) != "UAoCStatsComponent") continue;
        const aoc::protocol::schema::ClassSchema& ss = *b.sub->obj.schema;
        const auto sub_state = repl::load_object_state(ss, b.payload.data(), b.payload.bit_pos(), b.has_rep_layout);   // (a fast array alone says its items with no RepLayout block before them)
        if (!sub_state) continue;
        const repl::FastArrayState* items = const_cast<repl::FastArrays&>(sub_state->arrays).get(ss, "StatRepInt32EveryoneProxy");
        if (!items) continue;
        for (const repl::FastArrayItem& it : items->items()) {
            const auto field = it.values.values.find(1);
            const auto* stat = field == it.values.values.end() ? nullptr : field->second.get_if<repl::StatInt32Inst>();
            if (stat && stat->record == content::kGuidHealth) out = std::bit_cast<float>(stat->value);
        }
    }
    return out;
}

/// A Blueprint of the guards, which the bandits are enemies of (an enemy of the healers' side that stands beside them); empty when the data has none.
inline std::string enemy_of_the_bandits(Fixture& f, const std::string& healer_path) {
    const auto bp = f.motion.find(healer_path);
    if (!bp) return {};
    const std::vector<int64_t> bandit(bp->alignments.begin(), bp->alignments.end());
    for (const auto& [path, row] : f.motion.rows()) {
        if (path.find("/Guards/Guard_Soldier.") == std::string::npos) continue;
        const std::vector<int64_t> other(row.alignments.begin(), row.alignments.end());
        if (f.data->relation(bandit, other) == combat::Relation::Hostile) return path;
    }
    return {};
}

}  // namespace camp_fighters

// R1: the Blueprints of the camps' archers and healers are the world's own now, made with the abilities of their trees, and the ones of the same families that no served region places stay out.
void test_the_camp_archers_and_healers_are_fighting_humanoids(Fixture& f) {
    std::printf("the camp archers and healers: every Blueprint a served region places is a humanoid whose fights are built, with the abilities of its tree in its open; the Withered, the event scaled and the test ones are not\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    for (const bool archer : {true, false}) {
        for (const char* leaf : archer ? std::vector<const char*>(std::begin(camp_fighters::kArchers), std::end(camp_fighters::kArchers))
                                       : std::vector<const char*>(std::begin(camp_fighters::kHealers), std::end(camp_fighters::kHealers))) {
            const std::string path = camp_fighters::path_of(f, leaf);
            const auto bp = path.empty() ? std::nullopt : f.motion.find(path);
            CAMP_CHECKF(bp && tables.abilities_of(path) != nullptr, "the Blueprint table has the %s and the creature tables list its abilities", leaf);
            if (!bp || !tables.abilities_of(path)) continue;
            CAMP_CHECKF(spawns::fighting_humanoid(path), "%s is a hostile humanoid whose fights are built", leaf);
            BanditOpen made;
            CAMP_CHECKF(make_bandit_open(f, tables, path, made), "the world makes an open for the %s (verdict: %s)", leaf, spawns::verdict_name(made.why));
            if (!made.open) continue;
            combat_rig::World probe;
            if (!probe.problem.empty()) return;
            const uint64_t id = probe.spawn(path, 0, 0, 7, 900, bp->half_height, made.open);
            const world::WorldActor* a = probe.registry.find(id);
            size_t listed = 0, wanted = 0;
            std::set<int64_t> seen;
            for (const combat::CreatureAbility& t : *tables.abilities_of(path)) {
                if (!seen.insert(t.ability).second) continue;
                ++wanted;
                if (a && combat::npc_knows_ability(*a, t.ability)) ++listed;
            }
            CAMP_CHECKF(a && wanted >= 5 && listed == wanted, "the %s's open lists the %zu abilities of its tree (%zu listed)", leaf, wanted, listed);
            // what its own tree plays: no row the data switches off or holds
            size_t plays = 0, shut = 0;
            for (const combat::CreatureAbility& t : *tables.abilities_of(path)) {
                if (t.fight && !t.unknown && !t.off) ++plays;
                else if (t.fight) ++shut;
            }
            CAMP_CHECKF(plays >= 2 && shut >= 1, "the %s's tree plays %zu rows and holds or switches off %zu", leaf, plays, shut);
        }
    }
    for (const char* leaf : camp_fighters::kLeftOut) {
        CAMP_CHECKF(!spawns::fighting_humanoid(leaf), "%s stays out of the world", leaf);
    }
}

AOC_REGISTER_TEST(test_the_camp_archers_and_healers_are_fighting_humanoids);

// R2: a plain camp archer against a player 30 m away, and from 55 m.  It shoots its longbow shot, each arrow leaving at its montage's notify and landing when it arrives, and the cast names the player's
// collision cylinder in full; its tree switches Lightning Shot and Airstrike Close off and holds the Celerity Potion, and the Kill Shot row waits on the absence of the potion's effect, which nothing in the
// world can put on it, so the world holds that row too: the archer casts only the longbow shot.  It begins casting once the player is within its reach (4,000 cm), and comes no nearer than its arrival
// distance (3,750 cm).
void test_a_camp_archer_stands_off_and_shoots_at_a_player(Fixture& f) {
    std::printf("a plain camp archer against a player 30 m away: its longbow shot leaves at its notify and lands when it arrives, the casts name the player in full, and it shoots from no nearer than its tree's arrival distance\n");
    constexpr double kSeconds = 60.0;
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const std::string path = camp_fighters::path_of(f, "Bandit_Archer");
    const auto bp = path.empty() ? std::nullopt : f.motion.find(path);
    const std::string name = spawns::blueprint_leaf(path);
    CAMP_CHECKF(bp && tables.abilities_of(path) != nullptr, "the Blueprint table has the %s and the creature tables list its abilities", name.c_str());
    if (!bp || !tables.abilities_of(path)) return;
    BanditOpen made;
    CAMP_CHECKF(make_bandit_open(f, tables, path, made), "the world makes an open for the %s (verdict: %s)", name.c_str(), spawns::verdict_name(made.why));
    if (!made.open) return;
    // the tree: Kill Shot and the longbow shot play; Lightning Shot and Airstrike Close are switched off by the tree, and the Celerity Potion waits for a potion's stat change
    {
        std::map<std::string, std::pair<bool, std::string>> rows;   // ability -> (usable, why)
        for (const combat::CreatureAbility& t : *tables.abilities_of(path)) {
            const abilities::AbilityDef* def = f.catalog->ability(t.ability);
            if (def && t.fight) rows[def->row.name] = {!t.unknown && !t.off, t.why};
        }
        CAMP_CHECK(rows["Bandit_Aerialist_KillShot"].first, "the plain archer's tree can use Kill Shot");
        CAMP_CHECK(rows["Bandit_Aerialist_LongbowShot"].first, "the plain archer's tree can use its longbow shot");
        CAMP_CHECKF(rows.count("Bandit_Aerialist_LightningShot") && !rows["Bandit_Aerialist_LightningShot"].first && rows["Bandit_Aerialist_LightningShot"].second == "off", "its tree switches Lightning Shot off (%s)",
                    rows["Bandit_Aerialist_LightningShot"].second.c_str());
        CAMP_CHECKF(rows.count("Bandit_Aerialist_Airstrike") && !rows["Bandit_Aerialist_Airstrike"].first && rows["Bandit_Aerialist_Airstrike"].second == "off", "its tree switches Airstrike Close off (%s)",
                    rows["Bandit_Aerialist_Airstrike"].second.c_str());
        CAMP_CHECKF(rows.count("Bandit_Aerialist_CelerityPotion") && !rows["Bandit_Aerialist_CelerityPotion"].first && rows["Bandit_Aerialist_CelerityPotion"].second.find("waits for") != std::string::npos,
                    "its Celerity Potion is held (%s)", rows["Bandit_Aerialist_CelerityPotion"].second.c_str());
    }
    std::vector<LungeSample> samples;
    std::vector<combat::IncomingHit> hits;
    CAMP_CHECKF(run_lunge_fight(f, tables, path, kSeconds, 0, 3000, nullptr, samples, &hits, false, 0.5, nullptr, 40000.0, made.open), "a fight of %.0f s against a player who stands 30 m away runs", kSeconds);
    if (samples.empty()) return;
    check_targets_named_in_full(samples, name.c_str(), alert_abilities(f));
    const std::vector<ShotCast> casts = shot_casts(f, samples);
    std::map<std::string, std::vector<double>> by_name;
    for (const ShotCast& c : casts) by_name[c.name].push_back(c.t);
    std::string summary;
    for (const auto& [label, times] : by_name) summary += (summary.empty() ? "" : ", ") + label + " " + std::to_string(times.size());
    std::printf("  %s, %.0f s: %zu casts (%s), %zu hits\n", name.c_str(), kSeconds, casts.size(), summary.c_str(), hits.size());
    const auto count = [&](const char* label) { return by_name.count(label) ? by_name[label].size() : size_t{0}; };
    // (Kill Shot waits for "no Celerity effect" and the Celerity Potion, the one source of that effect, is held: the world holds a row that waits on an effect nothing can put on the creature, so the
    // archer shoots its longbow shot until the potion is built)
    CAMP_CHECKF(count("Bandit_Aerialist_LongbowShot") >= 15, "it shoots its longbow shot over and over (%zu)", count("Bandit_Aerialist_LongbowShot"));
    CAMP_CHECKF(count("Bandit_Aerialist_KillShot") + count("Bandit_Aerialist_LongbowShot") == casts.size(), "it casts only the rows its tree plays: no Lightning Shot, no Airstrike Close, no Celerity Potion (%zu of %zu casts)",
                count("Bandit_Aerialist_KillShot") + count("Bandit_Aerialist_LongbowShot"), casts.size());
    // every arrow leaves at its notify and lands when it arrives; nothing lands that was not shot
    const ShotReport report = shot_report(f, tables, casts, hits, kSeconds, 3.0);
    std::printf("  %zu arrows due, %zu landed, the quickest %.2f s after it left; %zu hits without an arrow, %zu hits not made by a projectile\n", report.due, report.landed, report.earliest_after_launch, report.stray, report.not_projectile);
    CAMP_CHECKF(report.due >= 15 && report.landed == report.due, "every arrow lands (%zu of %zu)", report.landed, report.due);
    CAMP_CHECKF(report.stray == 0 && report.not_projectile == 0, "no hit comes without an arrow, and every hit names its projectile as its source (%zu, %zu)", report.stray, report.not_projectile);
    CAMP_CHECKF(report.earliest_after_launch >= 0.3, "an arrow takes time to arrive (the quickest %.2f s after it left)", report.earliest_after_launch);
    // the player is inside its 37.5 m: it stays where it stands and faces him
    const LungeSample& last = samples.back();
    CAMP_CHECKF(std::hypot(last.wx, last.wy) < 60.0, "it stays where it stood (%.0f cm from its place)", std::hypot(last.wx, last.wy));
    // a player 55 m away, in a world that looks at creatures out to 80 m (its own looks out to 35 m): it begins casting once he is within 40 m, the reach its tree lets its shots go from, and closes in to its
    // arrival distance of 37.5 m between two casts, and no nearer
    {
        camp_fighters::Scene s(f, 0, 5500, 8000);
        CAMP_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
        if (!s.ok()) return;
        const uint64_t archer = s.spawn(path, 0, 0, 7);
        CAMP_CHECK(archer != 0, "the archer is put in the world");
        if (archer == 0) return;
        double first_gap = -1, second_gap = -1, nearest = 1e9;
        size_t seen = 0;
        for (double now = camp_fighters::kDt; now <= 30.0 + 1e-9; now += camp_fighters::kDt) {
            s.world.add_threat(archer, 77, 100.0, now);
            s.tick(now);
            const world::WorldActor* a = s.w.registry.find(archer);
            const double gap = std::hypot(a->x, a->y - 5500.0) - bp->radius - 34.0;
            nearest = std::min(nearest, gap);
            if (s.logs[archer].casts.size() > seen) {
                seen = s.logs[archer].casts.size();
                if (first_gap < 0) first_gap = gap;
                else if (second_gap < 0) second_gap = gap;
            }
        }
        std::printf("  from 55 m: its first cast began %.0f cm from the player's surface, its second %.0f cm, it came as near as %.0f cm\n", first_gap, second_gap, nearest);
        CAMP_CHECKF(first_gap >= 3800.0 && first_gap <= 4005.0, "it begins casting once the player is within 40 m, the reach of its shots (%.0f cm)", first_gap);
        // (its shots follow one another with no wait between them, so it shoots on from where it stands and walks no farther in)
        CAMP_CHECKF(second_gap >= 3650.0 && second_gap <= first_gap + 5.0, "it shoots on from where it stands, no nearer than its tree's arrival distance of 37.5 m (%.0f cm for the second cast)", second_gap);
        CAMP_CHECKF(nearest >= 3650.0, "it does not come nearer than that (%.0f cm)", nearest);
    }
}

AOC_REGISTER_TEST(test_a_camp_archer_stands_off_and_shoots_at_a_player);

// R3: the other archers of the camps play the rows their own trees play (Lightning Shot where the tree switches it on, Airstrike Close where the tree does), nothing the data switches off or holds, at the
// player named in full.
void test_the_other_camp_archers_play_the_rows_of_their_own_trees(Fixture& f) {
    std::printf("the numbered, the Forsaken Blades' and the rare camp archers against a player 30 m away: they cast the rows their own trees play and no row the data switches off or holds\n");
    constexpr double kSeconds = 45.0;
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    for (const char* leaf : camp_fighters::kArchers) {
        if (std::string(leaf) == "Bandit_Archer") continue;   // (the plain one has its own test)
        const std::string path = camp_fighters::path_of(f, leaf);
        const auto bp = path.empty() ? std::nullopt : f.motion.find(path);
        CAMP_CHECKF(bp && tables.abilities_of(path) != nullptr, "the Blueprint table has the %s and the creature tables list its abilities", leaf);
        if (!bp || !tables.abilities_of(path)) continue;
        BanditOpen made;
        CAMP_CHECKF(make_bandit_open(f, tables, path, made), "the world makes an open for the %s (verdict: %s)", leaf, spawns::verdict_name(made.why));
        if (!made.open) continue;
        std::set<int64_t> plays, shut;
        for (const combat::CreatureAbility& t : *tables.abilities_of(path)) {
            if (!t.fight) continue;
            (!t.unknown && !t.off ? plays : shut).insert(t.ability);
        }
        for (const int64_t a : plays) shut.erase(a);   // (an ability one row plays and another row switches off is played)
        std::vector<LungeSample> samples;
        std::vector<combat::IncomingHit> hits;
        CAMP_CHECKF(run_lunge_fight(f, tables, path, kSeconds, 0, 3000, nullptr, samples, &hits, false, 0.5, nullptr, 40000.0, made.open), "a fight of %.0f s against the %s runs", kSeconds, leaf);
        if (samples.empty()) continue;
        check_targets_named_in_full(samples, leaf, alert_abilities(f));
        const std::vector<ShotCast> casts = shot_casts(f, samples);
        std::map<std::string, size_t> by_name;
        size_t outside = 0;
        for (const ShotCast& c : casts) {
            ++by_name[c.name];
            if (plays.count(c.ability) == 0) ++outside;
        }
        std::string summary;
        for (const auto& [label, n] : by_name) summary += (summary.empty() ? "" : ", ") + label + " " + std::to_string(n);
        std::printf("  %s, %.0f s: %zu casts (%s), %zu hits\n", leaf, kSeconds, casts.size(), summary.c_str(), hits.size());
        CAMP_CHECKF(casts.size() >= 12, "it shoots over and over (%zu casts)", casts.size());
        CAMP_CHECKF(outside == 0, "every cast is a row its tree plays (%zu casts of a row it holds or switches off)", outside);
        size_t arrows_hit = 0;
        for (const combat::IncomingHit& h : hits) arrows_hit += h.source_type == content::kSourceTypeProjectile ? 1 : 0;
        CAMP_CHECKF(arrows_hit >= 8, "its arrows reach the player (%zu hits by a projectile)", arrows_hit);
    }
}

AOC_REGISTER_TEST(test_the_other_camp_archers_play_the_rows_of_their_own_trees);

// R4: Relief on a hurt raider.  The healer's tree gates the move on its selector (the creatures on its side within 25 m below 60 % of their Health, the most hurt first); the hit lands at its montage's notify
// on the creature the selector picked, with the hit's own Health term worked out by the resolver every hit goes through, and by no more than the creature is missing; the hit's effect goes on with it.  The
// raider is made to notice no one and the heal is no attack, so nothing in its fight changes: a heal draws no threat.
void test_a_camp_healer_heals_the_hurt_ally_by_the_hits_own_term(Fixture& f) {
    std::printf("a camp healer beside a raider at 30 %% of its Health: Relief raises it at the montage's notify by the hit's own Health term, the effect goes on it, no threat comes of it, and the next heal is 7 s later\n");
    using namespace camp_fighters;
    Scene s(f);
    CAMP_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    const std::string healer_path = path_of(f, "Bandit_Healer"), raider_path = path_of(f, "Bandit_Raider");
    CAMP_CHECK(!healer_path.empty() && !raider_path.empty() && f.catalog->ability(kReliefAbility) && f.catalog->hit(kReliefHit) && f.catalog->effect(kWoundRelief), "the Blueprint table has the healer and the raider, and the ability data has Relief, its hit and its effect");
    if (healer_path.empty() || raider_path.empty()) return;
    const uint64_t healer = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t ally = s.spawn(raider_path, 500, -300, kBigAllyLevel, true);
    CAMP_CHECK(healer != 0 && ally != 0, "the healer and a raider of its camp are put in the world");
    if (healer == 0 || ally == 0) return;
    s.set_fraction(ally, 0.30);
    const double before = s.health(ally), max = s.max_health(ally);
    const Relief heal = resolve_relief(f, s, healer, ally);
    std::printf("  Relief from a healer of level %d on a raider of level %d at %.0f of %.0f Health: %.2f Health (flags %d)\n", kHealerLevel, kBigAllyLevel, before, max, heal.health, heal.flags);
    CAMP_CHECKF(heal.ok && heal.health > 0, "the resolver gives Relief's Health term a number above 0 (%s)", heal.ok ? "it runs" : heal.why.c_str());
    CAMP_CHECKF(heal.ok && heal.health < max - before, "the heal (%.2f) is less than the raider is missing (%.2f): the term itself lands, not the cap", heal.health, max - before);
    double rose_at = -1, after = before, second_at = -1, second_after = before;
    for (double now = kDt; now <= 14.0 + 1e-9; now += kDt) {
        s.world.add_threat(healer, 77, 100.0, now);
        s.tick(now);
        const double h = s.health(ally);
        if (rose_at < 0 && h > before + 1e-6) {
            rose_at = now;
            after = h;
        } else if (rose_at >= 0 && second_at < 0 && h > after + 1e-6) {
            second_at = now;
            second_after = h;
        }
    }
    const pick_tests::PickLog& log = s.logs[healer];
    std::printf("  casts: %s\n", log.text(*f.catalog).c_str());
    const double cast_at = log.first(kReliefAbility);
    CAMP_CHECKF(cast_at >= 0, "the healer plays Relief in a 14 s fight (first at %.2f s)", cast_at);
    CAMP_CHECKF(rose_at >= 0 && cast_at >= 0 && rose_at - cast_at >= 1.2 && rose_at - cast_at <= 1.6, "the raider rises at the montage's hit notify, 1.37 s into the cast (%.2f s)", rose_at - cast_at);
    CAMP_CHECKF(heal.ok && near(after - before, heal.health, 0.01), "it rises by the resolved heal (%.2f of the %.2f the hit's Health term gives: %.2f to %.2f)", after - before, heal.health, before, after);
    CAMP_CHECKF(near(s.shown_health(ally), s.health(ally), 0.01), "the Health its clients are shown is the one it has (%.2f and %.2f)", s.shown_health(ally), s.health(ally));
    CAMP_CHECKF(s.wound_relief_from(ally, healer) > 0, "Relief's effect (Wound Relief) is on the raider, put there by the healer (%d stacks)", s.wound_relief_from(ally, healer));
    CAMP_CHECK(!combat_rig::combat_flag(*s.w.registry.find(ally), "bInCombat"), "a heal draws no threat: the raider that notices no one is not in combat");
    CAMP_CHECKF(near(s.health(healer), s.max_health(healer), 0.01), "the healer's own Health is untouched (%.2f of %.2f)", s.health(healer), s.max_health(healer));
    // the first heal puts the raider above 60 %% of its Health or not; the next comes no sooner than the tree's 7 s heal timer after the first cast's end
    const double fraction = after / max;
    if (fraction >= 0.6) {
        CAMP_CHECKF(log.count(kReliefAbility) == 1 && second_at < 0, "the raider is above 60 %% now (%.0f %%): the selector names it no more and the healer heals it no more (%zu Relief casts)", fraction * 100.0, log.count(kReliefAbility));
        CAMP_CHECKF(log.count(kRadiantShot) >= 1, "with no ally to heal the healer shoots its Radiant Shot at the player (%zu shots)", log.count(kRadiantShot));
    } else if (second_at >= 0) {
        const double next_cast = log.time_of(kReliefAbility, 1);
        CAMP_CHECKF(next_cast - cast_at >= 7.0, "two Relief casts are at least 7 s apart (%.2f s)", next_cast - cast_at);
        CAMP_CHECKF(second_after > after, "the second heal raises the raider again (%.2f to %.2f)", after, second_after);
    }
    // nothing of it reached the player: the Radiant Shot's hits take Health, no heal comes to him
    size_t heals_on_player = 0;
    for (const combat::IncomingHit& h : s.player.hits) {
        for (const combat::ResolvedMod& m : h.mods) heals_on_player += m.stat_guid == content::kGuidHealth && m.value > 0 ? 1 : 0;
    }
    CAMP_CHECKF(heals_on_player == 0 && s.player.ally_lands.empty(), "no heal lands on the player (%zu hits that give Health, %zu ally landings)", heals_on_player, s.player.ally_lands.size());
}

AOC_REGISTER_TEST(test_a_camp_healer_heals_the_hurt_ally_by_the_hits_own_term);

// R5: a heal never takes a creature above its maximum, and two healers on one raider are each capped.
void test_a_camp_healers_heal_is_capped_at_the_maximum(Fixture& f) {
    std::printf("a camp healer's heal is capped at the raider's maximum Health, and two healers that heal one raider at once are each capped\n");
    using namespace camp_fighters;
    Scene s(f);
    CAMP_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    const std::string healer_path = path_of(f, "Bandit_Healer"), raider_path = path_of(f, "Bandit_Raider");
    if (healer_path.empty() || raider_path.empty()) return;
    // a raider that is nearly whole: the heal is more than it is missing
    const uint64_t first = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t second = s.spawn(healer_path, 150, 0, kHealerLevel);
    const uint64_t small = s.spawn(raider_path, 500, -300, kSmallAllyLevel, true);
    CAMP_CHECK(first != 0 && second != 0 && small != 0, "two healers and a low-level raider are put in the world");
    if (first == 0 || second == 0 || small == 0) return;
    s.set_fraction(small, 0.59);
    const double before = s.health(small), max = s.max_health(small);
    const Relief heal = resolve_relief(f, s, first, small);
    std::printf("  Relief from a healer of level %d on a raider of level %d at %.2f of %.2f Health: %.2f Health\n", kHealerLevel, kSmallAllyLevel, before, max, heal.health);
    CAMP_CHECKF(heal.ok && heal.health > max - before, "the heal (%.2f) is more than the raider is missing (%.2f)", heal.health, max - before);
    double highest = before;
    for (double now = kDt; now <= 5.0 + 1e-9; now += kDt) {
        s.world.add_threat(first, 77, 100.0, now);
        s.world.add_threat(second, 77, 100.0, now);
        s.tick(now);
        highest = std::max(highest, s.health(small));
    }
    std::printf("  casts of the first healer: %s\n  casts of the second healer: %s\n", s.logs[first].text(*f.catalog).c_str(), s.logs[second].text(*f.catalog).c_str());
    CAMP_CHECKF(s.logs[first].count(kReliefAbility) >= 1 && s.logs[second].count(kReliefAbility) >= 1, "both healers play Relief on the raider in the first seconds (%zu and %zu casts)", s.logs[first].count(kReliefAbility), s.logs[second].count(kReliefAbility));
    CAMP_CHECKF(near(s.health(small), max, 0.001) && highest <= max + 1e-6, "the raider ends at its maximum, %.2f, and was never above it (the highest %.2f)", s.health(small), highest);
    CAMP_CHECKF(near(s.shown_health(small), max, 0.001), "its clients are shown the maximum too (%.2f)", s.shown_health(small));
}

AOC_REGISTER_TEST(test_a_camp_healers_heal_is_capped_at_the_maximum);

// R6: who is not healed.  A raider at 70 % is not picked (the selector takes the creatures below 60 %); an enemy of the bandits at 30 % beside the healer is not on its side; the healer shoots its Radiant
// Shot at the player instead, and no heal comes to him.
void test_a_camp_healer_heals_neither_a_raider_at_seventy_percent_nor_an_enemy(Fixture& f) {
    std::printf("a camp healer beside a raider at 70 %% and a guard at 30 %%: it plays no Relief, the Radiant Shot goes at the player, and neither of them gains Health\n");
    using namespace camp_fighters;
    Scene s(f);
    CAMP_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    const std::string healer_path = path_of(f, "Bandit_Healer"), raider_path = path_of(f, "Bandit_Raider");
    const std::string guard_path = enemy_of_the_bandits(f, healer_path);
    CAMP_CHECK(!healer_path.empty() && !raider_path.empty() && !guard_path.empty(), "the Blueprint table has the healer, the raider and an enemy of the bandits (a guard)");
    if (healer_path.empty() || raider_path.empty() || guard_path.empty()) return;
    const uint64_t healer = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t raider = s.spawn(raider_path, 500, -300, kBigAllyLevel, true);
    const uint64_t guard = s.spawn(guard_path, -500, -300, kBigAllyLevel, true);
    CAMP_CHECK(healer != 0 && raider != 0 && guard != 0, "the healer, the raider and the guard are put in the world");
    if (healer == 0 || raider == 0 || guard == 0) return;
    s.set_fraction(raider, 0.70);
    s.set_fraction(guard, 0.30);
    const double raider_before = s.health(raider), guard_before = s.health(guard);
    for (double now = kDt; now <= 22.0 + 1e-9; now += kDt) {
        s.world.add_threat(healer, 77, 100.0, now);
        s.tick(now);
    }
    const pick_tests::PickLog& log = s.logs[healer];
    std::printf("  casts: %s\n", log.text(*f.catalog).c_str());
    CAMP_CHECKF(log.count(kReliefAbility) == 0, "no Relief is played with nobody below 60 %% on its side (%zu casts)", log.count(kReliefAbility));
    CAMP_CHECKF(log.count(kRadiantShot) >= 5, "the healer shoots its Radiant Shot at the player instead (%zu shots)", log.count(kRadiantShot));
    CAMP_CHECKF(near(s.health(raider), raider_before, 0.001) && near(s.shown_health(raider), raider_before, 0.01), "the raider at 70 %% gains nothing (%.2f of %.2f)", s.health(raider), raider_before);
    CAMP_CHECKF(near(s.health(guard), guard_before, 0.001), "the guard at 30 %% gains nothing: it is no creature of the healer's side (%.2f of %.2f)", s.health(guard), guard_before);
    CAMP_CHECK(s.wound_relief_from(raider, healer) == 0 && s.wound_relief_from(guard, healer) == 0, "no Wound Relief is on either of them");
    size_t heals_on_player = 0, health_taken = 0;
    for (const combat::IncomingHit& h : s.player.hits) {
        for (const combat::ResolvedMod& m : h.mods) {
            heals_on_player += m.stat_guid == content::kGuidHealth && m.value > 0 ? 1 : 0;
            health_taken += m.stat_guid == content::kGuidHealth && m.value < 0 ? 1 : 0;
        }
    }
    CAMP_CHECKF(health_taken >= 3 && heals_on_player == 0 && s.player.ally_lands.empty(), "the Radiant Shots take Health from the player and no heal comes to him (%zu hits that take Health, %zu that give it)", health_taken, heals_on_player);
}

AOC_REGISTER_TEST(test_a_camp_healer_heals_neither_a_raider_at_seventy_percent_nor_an_enemy);

// R7: a raider that dies between the pick and the landing gets nothing, and the heal does not go to another creature in its place.
void test_a_raider_that_dies_before_the_heal_lands_gets_nothing(Fixture& f) {
    std::printf("a camp healer's Relief at a raider that dies a moment into the cast: the dead raider gets no Health and no effect, and no other raider is healed in its place\n");
    using namespace camp_fighters;
    Scene s(f);
    CAMP_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    const std::string healer_path = path_of(f, "Bandit_Healer"), raider_path = path_of(f, "Bandit_Raider");
    if (healer_path.empty() || raider_path.empty()) return;
    const uint64_t healer = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t doomed = s.spawn(raider_path, 500, -300, kBigAllyLevel, true);
    const uint64_t other = s.spawn(raider_path, -500, -300, kBigAllyLevel, true);
    CAMP_CHECK(healer != 0 && doomed != 0 && other != 0, "the healer and two raiders are put in the world");
    if (healer == 0 || doomed == 0 || other == 0) return;
    s.set_fraction(doomed, 0.20);   // (the most hurt: the selector's pick)
    s.set_fraction(other, 0.50);
    const double other_before = s.health(other);
    double cast_at = -1, killed_at = -1;
    for (double now = kDt; now <= 6.0 + 1e-9; now += kDt) {
        s.world.add_threat(healer, 77, 100.0, now);
        s.tick(now);
        if (cast_at < 0 && s.logs[healer].count(kReliefAbility) > 0) cast_at = s.logs[healer].first(kReliefAbility);
        if (killed_at < 0 && cast_at >= 0 && now >= cast_at + 0.6) {
            std::string why;
            s.world.gm_kill(doomed, now, why);
            killed_at = now;
        }
    }
    std::printf("  casts: %s; the raider died at %.2f s\n", s.logs[healer].text(*f.catalog).c_str(), killed_at);
    CAMP_CHECKF(cast_at >= 0 && killed_at >= 0 && killed_at < cast_at + 1.3, "Relief was cast at the raider at %.2f s and it died at %.2f s, before the hit's notify", cast_at, killed_at);
    CAMP_CHECKF(s.health(doomed) <= 0.0, "the dead raider has no Health (%.2f)", s.health(doomed));
    CAMP_CHECK(s.wound_relief_from(doomed, healer) == 0, "no Wound Relief is on the dead raider");
    CAMP_CHECKF(near(s.health(other), other_before, 0.001) && s.wound_relief_from(other, healer) == 0, "the other raider, at 50 %%, is not healed in its place (%.2f of %.2f)", s.health(other), other_before);
}

AOC_REGISTER_TEST(test_a_raider_that_dies_before_the_heal_lands_gets_nothing);

// R8: the full session.  A player beside a camp healer, a hurt raider and an archer 32 m away: the archer's cast element names the player's collision cylinder in full and his client is sent the hit
// confirmation of every arrow that lands; the raider's Health item in the update its clients are sent rises by exactly what Relief gives.  Then the raider is made whole and a low-level raider, whose
// maximum is less than the heal, is hurt to 50 %: it is raised to its maximum in its clients' update and no further.
void test_a_player_beside_a_healer_a_hurt_raider_and_an_archer(Fixture& f) {
    std::printf("a player's session beside a camp healer, a hurt raider and an archer: the archer's cast and the player's hit confirmations are sent, and a raider's Health item rises by exactly the resolved heal, capped at its maximum\n");
    using namespace camp_fighters;
    namespace repl = aoc::protocol::repl;
    Scene s(f);
    CAMP_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    s.player.pipeline_hits = true;   // his session's path: the hit goes through the pipeline, which confirms it to his client
    combat::WorldHitPort port(s.world, s.w.registry, s.player.fighter());
    s.rig.pipe->set_combat(&port);
    const std::string healer_path = path_of(f, "Bandit_Healer"), raider_path = path_of(f, "Bandit_Raider"), archer_path = path_of(f, "Bandit_Archer");
    if (healer_path.empty() || raider_path.empty() || archer_path.empty()) return;
    const uint64_t healer = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t big = s.spawn(raider_path, 500, -300, kBigAllyLevel, true);
    const uint64_t small = s.spawn(raider_path, -500, -300, kSmallAllyLevel, true);
    const uint64_t archer = s.spawn(archer_path, 0, -2500, 7);
    CAMP_CHECK(healer != 0 && big != 0 && small != 0 && archer != 0, "the healer, two raiders and the archer are put in the world");
    if (healer == 0 || big == 0 || small == 0 || archer == 0) return;
    s.set_fraction(big, 0.40);
    const double big_before = s.health(big), big_max = s.max_health(big), small_max = s.max_health(small), small_hurt = small_max * 0.50;
    const Relief heal_big = resolve_relief(f, s, healer, big), heal_small = resolve_relief(f, s, healer, small);
    std::printf("  Relief on the raider of level %d at %.0f of %.0f: %.2f; on the raider of level %d at %.0f of %.0f: %.2f\n", kBigAllyLevel, big_before, big_max, heal_big.health, kSmallAllyLevel, small_hurt, small_max, heal_small.health);
    CAMP_CHECKF(heal_big.ok && heal_small.ok && heal_big.health < big_max - big_before && heal_small.health > small_max - small_hurt,
                "the heal is less than the first raider is missing (%.2f of %.2f) and more than the second (%.2f of %.2f)", heal_big.health, big_max - big_before, heal_small.health, small_max - small_hurt);
    // the clients' views of the two raiders: each one's updates are read as a client would receive them
    struct View {
        uint64_t                                  id = 0;
        repl::ActorShadow                         shadow;
        std::vector<std::pair<double, float>>     health_updates;   // (when, the Health the update says)
    };
    View views[2];
    views[0].id = big;
    views[1].id = small;
    for (View& v : views) {
        world::WorldActor* a = s.w.registry.find(v.id);
        repl::ExportAcks acks;
        bool failed = false;
        const auto open = repl::open_actor(a->actor, v.shadow, acks, &failed);
        CAMP_CHECK(open.has_value() && !failed, "a raider's open is made for its client's view");
        if (!open.has_value() || failed) return;
    }
    constexpr double kSecondPhase = 3.5;   // (the first heal has landed by then: the first raider is made whole and the second hurt, so that the next Relief is for the second)
    bool second_phase = false;
    size_t cast_ticks = 0, cast_named_in_full = 0;
    double highest_small = 0;
    for (double now = kDt; now <= 26.0 + 1e-9; now += kDt) {
        if (!second_phase && now >= kSecondPhase) {
            second_phase = true;
            s.set_fraction(big, 1.0);
            s.set_fraction(small, 0.50);
        }
        s.world.add_threat(healer, 77, 100.0, now);
        s.world.add_threat(archer, 77, 100.0, now);
        s.tick(now);
        for (View& v : views) {
            if (const auto health = camp_fighters::health_in_update(*s.w.registry.find(v.id), v.shadow)) v.health_updates.emplace_back(now, *health);
        }
        if (second_phase) highest_small = std::max(highest_small, s.health(small));
        const GremCastView view = grem_cast_view(s.w.registry, archer);
        if (view.ability != 0) {
            ++cast_ticks;
            cast_named_in_full += view.target == combat_rig::rig_cylinder_guid(77) ? 1 : 0;
        }
    }
    std::printf("  the healer's casts: %s\n  the archer's casts: %s\n", s.logs[healer].text(*f.catalog).c_str(), s.logs[archer].text(*f.catalog).c_str());
    // the archer: its cast element names the player's collision cylinder in full, and his client is told of each arrow that lands
    CAMP_CHECKF(cast_ticks >= 20 && cast_named_in_full == cast_ticks, "the archer's cast element names the player's collision cylinder in full (%zu of %zu ticks)", cast_named_in_full, cast_ticks);
    size_t by_archer = 0;   // the archer's arrows that hit and take Health
    for (const combat::IncomingHit& h : s.player.hits) {
        bool takes = false;
        for (const combat::ResolvedMod& m : h.mods) takes = takes || (m.stat_guid == content::kGuidHealth && m.value < 0);
        by_archer += h.instigator == archer && takes && (h.flags & stats::kHitMiss) == 0 ? 1 : 0;
    }
    size_t confirmed_loss = 0;   // the hit confirmations his client was sent that take Health
    for (const bootstrap::HitConfirm& c : s.rig.pawn.confirmations) {
        bool takes = false;
        for (const auto& m : c.mods) takes = takes || m.value < 0;
        confirmed_loss += takes ? 1 : 0;
    }
    CAMP_CHECKF(by_archer >= 5, "the archer's arrows reach the player and take his Health (%zu hits)", by_archer);
    CAMP_CHECKF(confirmed_loss >= by_archer && s.rig.pawn.broken.empty(), "his client is sent a hit confirmation that takes Health for each of them, and for the healer's shots too (%zu confirmations for %zu arrows)", confirmed_loss, by_archer);
    // the first raider's Health item, as its clients are told: the first update that raises it says the resolved heal
    double big_rise = 0;
    for (const auto& [when, health] : views[0].health_updates) {
        if (when < kSecondPhase && health > big_before + 0.01) {
            big_rise = health - big_before;
            break;
        }
    }
    CAMP_CHECKF(heal_big.ok && near(big_rise, heal_big.health, 0.01), "the first raider's Health item rises by the resolved heal (%.2f of %.2f)", big_rise, heal_big.health);
    // the second raider, hurt to 50 %: the update after the heal says its maximum, and no update says more
    float last_small = -1, most_small = 0;
    for (const auto& [when, health] : views[1].health_updates) {
        if (when < kSecondPhase) continue;
        last_small = health;
        most_small = std::max(most_small, health);
    }
    CAMP_CHECKF(near(last_small, small_max, 0.01), "the second raider's Health item is raised to its maximum in its clients' update (%.2f of %.2f)", last_small, small_max);
    CAMP_CHECKF(most_small <= small_max + 0.01 && highest_small <= small_max + 1e-6 && near(s.shown_health(small), small_max, 0.01), "...and no further (the highest in an update %.2f, in its stats %.2f, shown %.2f)", most_small, highest_small, s.shown_health(small));
    CAMP_CHECKF(s.logs[healer].count(kReliefAbility) >= 2, "the healer played Relief for each of them (%zu casts)", s.logs[healer].count(kReliefAbility));
}

AOC_REGISTER_TEST(test_a_player_beside_a_healer_a_hurt_raider_and_an_archer);

// R9: the numbered healers' and the Forsaken Blades healer's trees switch Radiant Protection on (the plain healer's tree switches it off): after the fight's 20th second it is the most hurt ally's heal, 12 times
// the heal formula instead of 3, played with the same selector and landed the same way, and Relief is played before it.
void test_a_numbered_camp_healer_plays_radiant_protection_after_twenty_seconds(Fixture& f) {
    std::printf("a numbered camp healer beside a raider at 10 %%: Relief first, then Radiant Protection once its fight is 20 s old, which raises the raider by the resolved 12-fold heal\n");
    using namespace camp_fighters;
    constexpr int64_t kProtection = 6064629217130643457ll, kProtectionHit = 6064629217143750660ll;
    Scene s(f);
    CAMP_CHECKF(s.ok(), "the fight's world is made (%s)", s.ok() ? "yes" : "no");
    if (!s.ok()) return;
    const std::string healer_path = path_of(f, "Bandit_Healer1"), raider_path = path_of(f, "Bandit_Raider");
    CAMP_CHECK(!healer_path.empty() && !raider_path.empty() && f.catalog->ability(kProtection) && f.catalog->hit(kProtectionHit), "the Blueprint table has the healer and the raider and the ability data has Radiant Protection and its hit");
    if (healer_path.empty() || raider_path.empty()) return;
    const uint64_t healer = s.spawn(healer_path, 0, 0, kHealerLevel);
    const uint64_t ally = s.spawn(raider_path, 500, -300, kBigAllyLevel, true);
    CAMP_CHECK(healer != 0 && ally != 0, "the healer and a raider are put in the world");
    if (healer == 0 || ally == 0) return;
    s.set_fraction(ally, 0.10);
    const double max = s.max_health(ally);
    const Relief relief = resolve_heal(f, s, healer, ally, kReliefAbility, kReliefHit);
    const Relief protection = resolve_heal(f, s, healer, ally, kProtection, kProtectionHit);
    std::printf("  from a healer of level %d on a raider of level %d: Relief %.2f, Radiant Protection %.2f\n", kHealerLevel, kBigAllyLevel, relief.health, protection.health);
    CAMP_CHECKF(relief.ok && protection.ok && near(protection.health, relief.health * 4.0, 0.01), "Radiant Protection (12 x the formula) is four times Relief (3 x the formula): %.2f and %.2f", protection.health, relief.health);
    std::vector<std::pair<double, double>> rises;   // (when, how much) each time the raider's Health went up
    double last = s.health(ally);
    for (double now = kDt; now <= 45.0 + 1e-9; now += kDt) {
        s.world.add_threat(healer, 77, 100.0, now);
        s.tick(now);
        const double h = s.health(ally);
        if (h > last + 1e-6) rises.emplace_back(now, h - last);
        last = h;
    }
    const pick_tests::PickLog& log = s.logs[healer];
    std::printf("  casts: %s\n", log.text(*f.catalog).c_str());
    const double first_relief = log.first(kReliefAbility), first_protection = log.first(kProtection);
    CAMP_CHECKF(first_relief >= 0 && first_protection >= 0 && first_relief < first_protection, "Relief is played first (%.2f s) and Radiant Protection after it (%.2f s)", first_relief, first_protection);
    CAMP_CHECKF(first_protection >= 20.0, "Radiant Protection waits for its fight's 20th second (first cast at %.2f s)", first_protection);
    // the heal of Radiant Protection lands during its cast (the montage is 6.7 s long and the Relief timer of 7 s runs from the cast's start): the rise there is its own
    double protection_rise = 0;
    for (const auto& [when, by] : rises) {
        if (when >= first_protection && when <= first_protection + 6.9) protection_rise += by;
    }
    CAMP_CHECKF(protection.ok && near(protection_rise, protection.health, 0.01) && protection_rise < max, "the raider rises by the resolved heal of Radiant Protection (%.2f of %.2f)", protection_rise, protection.health);
}

AOC_REGISTER_TEST(test_a_numbered_camp_healer_plays_radiant_protection_after_twenty_seconds);
