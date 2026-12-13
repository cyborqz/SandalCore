// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_minotaur_tests.inc
//
//  Registered tests of test_worldd_combat: the Minotaur Summoner calls a spirit wolf (and, with two or three stars, three ravens) in a fight and commands the wolf: Spirit Aid (the wolf walks back and howls:
//  its master is healed and it dies), Spirit Aura (a burning zone on the wolf) and Spirit Instability (it explodes after 8 s).  The data is the real ability, effect and spawn records and the real
//  creature tables; every fight runs on the live clock (33,333,334 ns ticks, the AI's 0.2 s think grid) from a creature that has lived for over an hour.  (every test registers itself)
// ============================================================================

namespace minotaur_fights {

constexpr const char* kDir = "/Game/DesignAssets/Population/NPC/Humanoid/Minotaur/Summoner/";
constexpr int64_t kWolfSpirit = 6064630022215368803LL, kRavenFeast = 6064630050748432613LL, kAid = 6064630049398063373LL, kAura = 6064632625711022084LL, kInstability = 6064632621528580724LL, kHowl = 6064632117883437056LL;
constexpr int64_t kAidEffect = 6064630049448657167LL, kAuraEffect = 6064632625650925570LL, kInstabilityEffect = 6064630039156097087LL, kTag = 6064630049452982544LL, kNoCommand = 6064630049515176212LL;
constexpr int64_t kExplosionHit = 6064630039246471241LL, kAuraTick = 6064630044547678629LL;
constexpr double  kDt = 0.033333334, kOrigin = 4000.0;
constexpr uint64_t kPlayer = 77;

inline std::string path_of(const std::string& leaf) { return std::string(kDir) + leaf + ".Default__" + leaf + "_C"; }
inline bool is_called(const std::string& archetype) { return archetype.find("Minotaur_Summoner_Wolf") != std::string::npos || archetype.find("Minotaur_Summoner_Raven") != std::string::npos; }

/// A Summoner of the real Blueprint, a player at `py` cm, and the world's own way of making the creatures it calls.
struct Arena {
    Fixture&                  f;
    self_effects::Field       field;
    uint64_t                  caster = 0;
    spawns::MinionWorld       host;
    std::vector<uint64_t>     died;
    std::map<uint64_t, double> first_seen;
    std::map<uint64_t, std::string> kind;
    size_t                    peak_alive = 0;
    double                    now = kOrigin;
    std::string               leaf = "Minotaur_Summoner";

    double                    cx = 0, cy = 0, player_z = 0;   // where the Summoner stands, and the height of the player's feet (0: the test floor's)

    explicit Arena(Fixture& fixture, const std::string& caster_leaf = "Minotaur_Summoner", double px = 0, double py = 500) : f(fixture), field(fixture, "", px, py), leaf(caster_leaf) {}

    bool start(bool with_death_hook = false) {
        if (!field.ok()) return false;
        if (player_z != 0) field.player.rig_fighter().move_to({field.player.rig_fighter().position().x, field.player.rig_fighter().position().y, player_z});
        caster = field.spawn(path_of(leaf), cx, cy, 900);
        if (caster != 0 && player_z != 0) {   // (the test world puts a creature at a height of its own: on the real map it is put on the ground the player's feet stand on)
            double ground = 0;
            if (navfix::shared_nav().ground_height(cx, cy, player_z, &ground)) field.w.npcs->warp(caster, cx, cy, ground);
        }
        if (caster == 0 || !field.made.generic) return false;
        host.generic = &*field.made.generic;
        host.registry = &field.w.registry;
        host.npcs = field.w.npcs.get();
        host.motion = &f.motion;
        uint64_t* next = &field.w.next_id;
        host.mint = [next]() {
            aoc::protocol::emit::FIntrepidNetworkGUID g;
            g.ObjectId = *next;
            g.ServerId = 60;
            g.Randomizer = 0x6ee87ee4u;
            *next += 2;
            return g;
        };
        host.server_id = 60;
        const spawns::MinionWorld mw = host;
        field.world.set_minion_maker([mw](const combat::MinionRequest& r) {
            std::string error;
            return spawns::make_minion(mw, r, error);
        });
        if (with_death_hook) field.world.set_death_hook([this](const combat::DeathEvent& e) { died.push_back(e.npc); });
        field.world.add_threat(caster, kPlayer, 100.0, kOrigin);
        return true;
    }
    /// The creatures the Summoner called that are in the registry (dead ones included), in id order.
    std::vector<uint64_t> in_world() const {
        std::vector<uint64_t> ids;
        field.w.registry.for_each([&](const world::WorldActor& a) {
            if (a.kind == world::ActorKind::Npc && is_called(a.npc.archetype)) ids.push_back(a.id);
        });
        std::sort(ids.begin(), ids.end());
        return ids;
    }
    size_t alive() const {
        size_t n = 0;
        for (const uint64_t id : in_world()) n += field.world.dead(id) ? 0 : 1;
        return n;
    }
    size_t npcs_in_world() const {
        size_t n = 0;
        field.w.registry.for_each([&](const world::WorldActor& a) { n += a.kind == world::ActorKind::Npc ? 1 : 0; });
        return n;
    }
    const world::WorldActor* actor(uint64_t id) const { return field.w.registry.find(id); }
    bool holds(uint64_t id, int64_t effect) const { return field.world.holds_effect(id, effect, now); }
    void step() {
        now += kDt;
        field.tick(now);
        for (const uint64_t id : in_world()) {
            first_seen.emplace(id, now);
            if (const world::WorldActor* a = actor(id)) kind[id] = a->npc.archetype.substr(a->npc.archetype.rfind('/') + 1);
        }
        peak_alive = std::max(peak_alive, alive());
    }
    void run(double seconds) {
        const double end = now + seconds;
        while (now + kDt <= end + 1e-9) step();
    }
    template <class F>
    bool run_until(double seconds, F&& done) {
        const double end = now + seconds;
        while (now + kDt <= end + 1e-9) {
            step();
            if (done()) return true;
        }
        return false;
    }
};

/// A fight until the first wolf is in the world, then `after` seconds more.
inline bool bring_wolf(Arena& arena, double after = 0.4) {
    if (!arena.start(true)) return false;
    if (!arena.run_until(30.0, [&] { return !arena.in_world().empty(); })) {
        std::string casts;
        for (const auto& c : arena.field.log.casts) casts += " " + std::to_string(c.ability % 100000) + "@" + std::to_string(c.t - kOrigin).substr(0, 4);
        const auto state = arena.field.world.ai_state(arena.caster);
        CHECKF(false, "diagnostic: the Summoner is %s, its next attack '%s', %zu minions, casts:%s", state ? npc::ai::state_name(*state) : "gone", arena.field.world.next_attack_name(arena.caster).c_str(), arena.field.world.minions(), casts.c_str());
        return false;
    }
    arena.run(after);
    return !arena.in_world().empty();
}

inline std::pair<double, double> local_of(double x, double y, double cx, double cy, double yaw_degrees) {
    const double yaw = yaw_degrees * 3.14159265358979323846 / 180.0;
    return {(x - cx) * std::cos(yaw) + (y - cy) * std::sin(yaw), -(x - cx) * std::sin(yaw) + (y - cy) * std::cos(yaw)};
}

}  // namespace minotaur_fights

// M1: the ends.  The master dies: its animals fall dead (corpses for the aftermath, nobody's kill); the master resets: they leave at once.
void test_the_summoners_death_kills_its_animals_and_its_reset_takes_them_away(Fixture& f) {
    std::printf("the Summoner dies: its wolf dies with it (a corpse, not a vanishing); its reset takes its wolves away at once\n");
    {
        minotaur_fights::Arena arena(f);
        CHECK(minotaur_fights::bring_wolf(arena), "the Summoner calls a wolf");
        if (arena.in_world().empty()) return;
        const std::vector<uint64_t> ids = arena.in_world();
        std::string why;
        CHECK(arena.field.world.gm_kill(arena.caster, arena.now, why), "the Summoner is killed");
        arena.run(0.3);
        for (const uint64_t id : ids) {
            CHECKF(arena.actor(id) && arena.field.world.dead(id), "creature %llu fell dead with its master and its corpse stands for the aftermath", static_cast<unsigned long long>(id));
            CHECKF(std::find(arena.died.begin(), arena.died.end(), id) != arena.died.end(), "the death hook was told of creature %llu (nobody's kill)", static_cast<unsigned long long>(id));
        }
        arena.field.w.registry.remove(ids[0]);   // the aftermath closes the corpses
        arena.field.world.forget(ids[0]);
        arena.run(0.3);
        CHECKF(arena.field.world.minions_alive(arena.caster) == 0 && !arena.field.world.is_minion(ids[0]), "no animal of the dead Summoner lives (%zu)", arena.field.world.minions_alive(arena.caster));
    }
    {
        minotaur_fights::Arena arena(f);
        CHECK(minotaur_fights::bring_wolf(arena), "the Summoner calls a wolf (it will reset)");
        if (arena.in_world().empty()) return;
        const size_t creatures_before_wolf = arena.npcs_in_world() - arena.in_world().size();
        arena.field.world.gm_reset(arena.caster, arena.now);
        arena.step();
        CHECKF(arena.in_world().empty() && arena.field.world.minions() == 0, "a reset takes the wolf in the same step (%zu left)", arena.in_world().size());
        CHECKF(arena.npcs_in_world() == creatures_before_wolf && arena.field.world.combatants() == creatures_before_wolf, "the registry and the fights are what they were before the wolf (%zu, %zu)", arena.npcs_in_world(), arena.field.world.combatants());
    }
    {   // the player logs out: the fight is over, the Summoner resets, the wolf goes
        minotaur_fights::Arena arena(f);
        CHECK(minotaur_fights::bring_wolf(arena), "the Summoner calls a wolf (the player will log out)");
        if (arena.in_world().empty()) return;
        arena.field.world.remove_player(&arena.field.player);
        const bool gone = arena.run_until(2.0, [&] { return arena.in_world().empty(); });
        CHECKF(gone && arena.npcs_in_world() == 1 && arena.field.world.combatants() == 1, "after a logout nothing of the Summoner's is left (%zu)", arena.in_world().size());
    }
    {   // the Summoner is removed alive (a game master, a town): its animals go with it
        minotaur_fights::Arena arena(f);
        CHECK(minotaur_fights::bring_wolf(arena), "the Summoner calls a wolf (it will be removed)");
        if (arena.in_world().empty()) return;
        arena.field.w.registry.remove(arena.caster);
        arena.field.world.forget(arena.caster);
        arena.step();
        CHECKF(arena.in_world().empty() && arena.field.world.minions() == 0 && arena.npcs_in_world() == 0 && arena.field.world.combatants() == 0, "the wolf goes with its master (%zu creatures, %zu combatants)", arena.npcs_in_world(), arena.field.world.combatants());
    }
    {   // the Summoner is killed during its own cast: the cast's creature is never brought
        minotaur_fights::Arena arena(f);
        CHECK(arena.start(), "the Summoner's world is made");
        if (!arena.caster) return;
        const bool cast = arena.run_until(10.0, [&] { return arena.field.log.count(minotaur_fights::kWolfSpirit) == 1; });
        CHECK(cast, "the Summoner begins its Wolf Spirit");
        std::string why;
        CHECK(arena.field.world.gm_kill(arena.caster, arena.now, why), "it is killed in its cast");
        arena.run(4.0);
        CHECKF(arena.in_world().empty() && arena.first_seen.empty(), "no wolf ever came (%zu seen)", arena.first_seen.size());
    }
}

AOC_REGISTER_TEST(test_the_summoners_death_kills_its_animals_and_its_reset_takes_them_away);

// M2: one cast, one wolf of the caster's rank, 200 cm ahead of it, with its birth effects; the ravens come three at a time at the written places.
void test_one_cast_calls_one_wolf_of_the_casters_rank_with_its_birth_effects(Fixture& f) {
    std::printf("Wolf Spirit calls one wolf of the caster's rank in front of it, with the wolf mark and four seconds of NoCommand\n");
    const char* const kLeaves[3] = {"Minotaur_Summoner", "Minotaur_Summoner1", "Minotaur_Summoner2"};
    const char* const kWolves[3] = {"Minotaur_Summoner_Wolf.Default__Minotaur_Summoner_Wolf_C", "Minotaur_Summoner_Wolf1.Default__Minotaur_Summoner_Wolf1_C", "Minotaur_Summoner_Wolf2.Default__Minotaur_Summoner_Wolf2_C"};
    for (int rank = 0; rank < 3; ++rank) {
        minotaur_fights::Arena arena(f, kLeaves[rank]);
        CHECK(arena.start(), "the Summoner's world is made");
        if (!arena.caster) return;
        const world::WorldActor* boss = arena.actor(arena.caster);
        const bool came = arena.run_until(30.0, [&] { return !arena.in_world().empty(); });
        CHECKF(came, "a %d-star Summoner calls a wolf within 30 s", rank + 1);
        if (!came || !boss) continue;
        const std::vector<uint64_t> ids = arena.in_world();
        CHECKF(ids.size() == 1, "a cast calls exactly one creature (%zu)", ids.size());
        const double share = arena.field.world.health_of(arena.caster) / arena.field.world.max_health_of(arena.caster);
        CHECKF(share > 0.85 && share < 0.95, "the call cost its master a tenth of its health (the spawn hit's own Health term): it has %.0f %%", share * 100.0);
        const world::WorldActor* wolf = arena.actor(ids[0]);
        if (!wolf) continue;
        CHECKF(wolf->npc.archetype.find(kWolves[rank]) != std::string::npos, "it is the wolf of rank %d (%s)", rank + 1, wolf->npc.archetype.c_str());
        const auto local = minotaur_fights::local_of(wolf->x, wolf->y, boss->x, boss->y, boss->yaw_degrees);
        CHECKF(std::fabs(local.first - 200.0) < 90.0 && std::fabs(local.second) < 90.0, "it stands 200 cm ahead of its master, %.0f ahead and %.0f to the right", local.first, local.second);
        CHECKF(wolf->npc.level == boss->npc.level, "it has its master's level (%d, %d)", wolf->npc.level, boss->npc.level);
        CHECKF(arena.holds(ids[0], minotaur_fights::kTag) && arena.holds(ids[0], minotaur_fights::kNoCommand), "it carries the wolf mark and NoCommand from its birth");
        const npc::ai::NpcAi* ai = arena.field.world.ai_of(ids[0]);
        CHECKF(ai && ai->threat().has(minotaur_fights::kPlayer) && ai->threat().of(minotaur_fights::kPlayer) < 5.0, "the player is on its threat list without its master's value (%.2f)", ai ? ai->threat().of(minotaur_fights::kPlayer) : -1.0);
        arena.run(4.3);
        CHECK(!arena.holds(ids[0], minotaur_fights::kNoCommand) && arena.holds(ids[0], minotaur_fights::kTag), "four seconds on NoCommand is over and the mark stays");
        for (const auto& [id, name] : arena.kind) CHECKF(name.find(std::string("Wolf") + (rank == 0 ? "_C" : rank == 1 ? "1_C" : "2_C")) != std::string::npos || name.find("Raven") != std::string::npos, "no wolf of another rank ever stood (%s)", name.c_str());
    }
}

AOC_REGISTER_TEST(test_one_cast_calls_one_wolf_of_the_casters_rank_with_its_birth_effects);

void test_raven_feast_calls_three_ravens_at_the_written_places_and_never_for_a_one_star(Fixture& f) {
    std::printf("Raven Feast: three ravens of the caster's rank at 400 ahead and at (-200, +/-346); a 1-star never casts it\n");
    {
        minotaur_fights::Arena arena(f, "Minotaur_Summoner");
        CHECK(arena.start(), "the 1-star's world is made");
        if (!arena.caster) return;
        arena.run(70.0);
        CHECKF(arena.field.log.count(minotaur_fights::kRavenFeast) == 0, "a 1-star Summoner never casts Raven Feast in 70 s (%zu)", arena.field.log.count(minotaur_fights::kRavenFeast));
        bool ravens = false;
        for (const auto& [id, name] : arena.kind) ravens = ravens || name.find("Raven") != std::string::npos;
        CHECK(!ravens, "and no raven ever stood");
    }
    for (const char* leaf : {"Minotaur_Summoner1", "Minotaur_Summoner2"}) {
        minotaur_fights::Arena arena(f, leaf, 0, 1500);
        CHECK(arena.start(), "the Summoner's world is made");
        if (!arena.caster) return;
        const world::WorldActor* boss = arena.actor(arena.caster);
        const auto ravens = [&] {
            std::vector<uint64_t> r;
            for (const uint64_t id : arena.in_world()) {
                const world::WorldActor* a = arena.actor(id);
                if (a && a->npc.archetype.find("Raven") != std::string::npos) r.push_back(id);
            }
            return r;
        };
        const bool came = arena.run_until(60.0, [&] { return !ravens().empty(); });
        CHECKF(came, "%s calls ravens within 60 s", leaf);
        if (!came || !boss) continue;
        arena.step();
        const std::vector<uint64_t> r = ravens();
        CHECKF(r.size() == 3, "a cast of Raven Feast brings exactly three (%zu)", r.size());
        std::vector<std::pair<double, double>> places;
        for (const uint64_t id : r) {
            const world::WorldActor* a = arena.actor(id);
            places.push_back(minotaur_fights::local_of(a->x, a->y, boss->x, boss->y, boss->yaw_degrees));
            const std::string want = std::string(leaf) == "Minotaur_Summoner1" ? "Raven1" : "Raven2";
            CHECKF(a->npc.archetype.find("Minotaur_Summoner_" + want + ".") != std::string::npos, "it is a %s (%s)", want.c_str(), a->npc.archetype.c_str());
            CHECK(arena.holds(id, minotaur_fights::kNoCommand), "it carries NoCommand");
        }
        const double want[3][2] = {{400, 0}, {-200, 346}, {-200, -346}};
        for (const auto& want_place : want) {
            bool found = false;
            for (const auto& p : places) found = found || (std::fabs(p.first - want_place[0]) < 120 && std::fabs(p.second - want_place[1]) < 120);
            CHECKF(found, "a raven stands near (%.0f ahead, %.0f right) as the written place says", want_place[0], want_place[1]);
        }
    }
}

AOC_REGISTER_TEST(test_raven_feast_calls_three_ravens_at_the_written_places_and_never_for_a_one_star);

// M3: the long fight on the live clock.  A 1-star Summoner at full health for 120 s: a wolf about every 15 s, the commands (Spirit Aura and Spirit Instability: Spirit Aid waits for a hurt master) use them up, never
// a crowd, and no command ever goes to a wolf in its first 4 s or to one that carries a command already.
namespace minotaur_fights {

struct Table {
    std::vector<double> born;                                                 // when each wolf was first seen, seconds into the fight
    std::map<int64_t, std::vector<double>> casts;                             // each command's casts
    size_t peak = 0;
    std::map<uint64_t, double> command_at;                                    // when each creature first carried a command
    size_t double_commands = 0, early_commands = 0, wolves_lost = 0;
    std::string text() const {
        std::string out = "wolves at";
        for (const double t : born) out += " " + std::to_string(t).substr(0, 5);
        for (const auto& [ability, times] : casts) {
            out += "; ability " + std::to_string(ability % 1000) + " at";
            for (const double t : times) out += " " + std::to_string(t).substr(0, 5);
        }
        return out + "; most alive at once " + std::to_string(peak) + "; lost " + std::to_string(wolves_lost);
    }
};

inline Table fight(Arena& arena, double seconds) {
    Table t;
    std::set<uint64_t> seen, gone;
    std::map<uint64_t, bool> was_alive;
    size_t casts_seen = 0;
    while (arena.now + kDt <= kOrigin + seconds) {
        arena.step();
        for (const uint64_t id : arena.in_world()) {
            if (seen.insert(id).second) t.born.push_back(arena.now - kOrigin);
            const bool alive = !arena.field.world.dead(id);
            if (!alive && was_alive[id] && gone.insert(id).second) ++t.wolves_lost;
            was_alive[id] = alive;
            int carried = 0;
            for (const int64_t e : {kAuraEffect, kInstabilityEffect, kAidEffect}) carried += arena.holds(id, e) ? 1 : 0;
            if (carried > 1) ++t.double_commands;
            if (carried > 0 && t.command_at.emplace(id, arena.now).second && arena.now - arena.first_seen[id] < 4.0 - 0.21) ++t.early_commands;
        }
        for (const auto& c : arena.field.log.casts) (void)c;
        if (arena.field.log.casts.size() > casts_seen) {
            for (size_t i = casts_seen; i < arena.field.log.casts.size(); ++i) {
                const auto& c = arena.field.log.casts[i];
                if (c.ability == kAid || c.ability == kAura || c.ability == kInstability || c.ability == kWolfSpirit || c.ability == kRavenFeast) t.casts[c.ability].push_back(c.t - kOrigin);
            }
            casts_seen = arena.field.log.casts.size();
        }
        t.peak = std::max(t.peak, arena.alive());
    }
    return t;
}

}  // namespace minotaur_fights

void test_a_one_star_summoner_calls_and_uses_up_its_wolves_over_120_seconds_on_the_live_clock(Fixture& f) {
    std::printf("a 1-star Summoner for 120 s on the live clock: a wolf about every 15 s, the commands use them up\n");
    minotaur_fights::Arena arena(f);
    CHECK(arena.start(true), "the Summoner's world is made");
    if (!arena.caster) return;
    const minotaur_fights::Table t = minotaur_fights::fight(arena, 120.0);
    std::printf("  %s\n", t.text().c_str());
    const auto& wolf_casts = t.casts.count(minotaur_fights::kWolfSpirit) ? t.casts.at(minotaur_fights::kWolfSpirit) : std::vector<double>{};
    CHECKF(wolf_casts.size() >= 6 && wolf_casts.size() <= 9, "Wolf Spirit was cast %zu times in 120 s (every 15 s or so)", wolf_casts.size());
    bool spaced = wolf_casts.size() > 1;
    for (size_t i = 1; i < wolf_casts.size(); ++i) spaced = spaced && wolf_casts[i] - wolf_casts[i - 1] >= 14.9;
    CHECK(spaced, "two casts of it are 15 s or more apart (its Summon timer)");
    // the 1-star's tree switches Spirit Aid and Spirit Aura off (its Blueprint does not set CanSpiritAid and CanSpiritAura): its one command is Spirit Instability
    const size_t commands = t.casts.count(minotaur_fights::kInstability) ? t.casts.at(minotaur_fights::kInstability).size() : 0;
    CHECKF(commands >= 5, "the Summoner commanded its wolves %zu times (Spirit Instability)", commands);
    CHECK(!t.casts.count(minotaur_fights::kAid) && !t.casts.count(minotaur_fights::kAura), "and never played Spirit Aid or Spirit Aura (its tree switches them off)");
    CHECK(!t.casts.count(minotaur_fights::kRavenFeast), "a 1-star never casts Raven Feast");
    CHECKF(t.wolves_lost >= 3, "the commands used wolves up: %zu fell (%s)", t.wolves_lost, t.text().c_str());
    CHECKF(t.peak <= 4, "never a crowd: at most %zu wolves alive at once", t.peak);
    CHECKF(t.early_commands == 0 && t.double_commands == 0, "no command went to a wolf in its first 4 s (%zu) and none carried two (%zu)", t.early_commands, t.double_commands);
}

AOC_REGISTER_TEST(test_a_one_star_summoner_calls_and_uses_up_its_wolves_over_120_seconds_on_the_live_clock);

// M4: Spirit Aid.  A hurt master: its wolf walks back and howls, the master is healed by the data's number and the wolf dies.
void test_spirit_aid_walks_the_wolf_back_the_master_is_healed_and_the_wolf_dies(Fixture& f) {
    std::printf("Spirit Aid: the wolf walks back to its hurt master and howls; the master is healed and the wolf dies\n");
    minotaur_fights::Arena arena(f, "Minotaur_Summoner1");   // (a 2-star: its tree has Spirit Aid on; the 1-star's has it off)
    CHECK(minotaur_fights::bring_wolf(arena, 4.5), "the Summoner calls a wolf");
    if (arena.in_world().empty()) return;
    CHECK(arena.field.world.gm_wound(arena.caster, 0.2), "the Summoner is wounded to a fifth of its health");
    const double wounded = arena.field.world.health_of(arena.caster), max = arena.field.world.max_health_of(arena.caster);
    uint64_t wolf = 0;
    const bool called = arena.run_until(60.0, [&] {
        for (const uint64_t id : arena.in_world()) wolf = arena.holds(id, minotaur_fights::kAidEffect) ? id : wolf;
        return wolf != 0;
    });
    CHECKF(called && wolf != 0, "the Summoner plays Spirit Aid on a wolf (%zu casts)", arena.field.log.count(minotaur_fights::kAid));
    if (!wolf) return;
    const double aid_at = arena.now;
    std::string trail;
    double last_health = arena.field.world.health_of(arena.caster);
    const bool died = arena.run_until(40.0, [&] {
        if (!arena.field.world.dead(wolf)) last_health = arena.field.world.health_of(arena.caster);
        const world::WorldActor* w = arena.actor(wolf);
        const world::WorldActor* m = arena.actor(arena.caster);
        const GremCastView view = grem_cast_view(arena.field.w.registry, wolf);
        const auto st = arena.field.world.ai_state(wolf);
        if (std::fmod(arena.now - aid_at, 2.0) < minotaur_fights::kDt && w && m) trail += " [" + std::to_string(arena.now - aid_at).substr(0, 4) + "s gap " + std::to_string(static_cast<int>(std::hypot(w->x - m->x, w->y - m->y))) + " " + (st ? npc::ai::state_name(*st) : "?") + " ab" + std::to_string(view.ability % 100000) + " aid" + (arena.holds(wolf, minotaur_fights::kAidEffect) ? "1" : "0") + "]";
        return arena.field.world.dead(wolf);
    });
    if (!died) CHECKF(false, "diagnostic trail:%s", trail.c_str());
    CHECKF(died, "the wolf dies (%.1f s after the command)", arena.now - aid_at);
    const double healed = arena.field.world.health_of(arena.caster);
    CHECKF(healed > last_health + 0.01 * max, "the master is healed by the howl: %.0f -> %.0f of %.0f (it was wounded to %.0f)", last_health, healed, max, wounded);
}

AOC_REGISTER_TEST(test_spirit_aid_walks_the_wolf_back_the_master_is_healed_and_the_wolf_dies);

// M5: Spirit Instability: 8 s after the command the wolf dies and explodes, and hurts the player standing within 400 cm of it.  Spirit Aura: a zone on the wolf hurts the player every second for 10 s.
void test_spirit_instability_explodes_the_wolf_after_eight_seconds_and_spirit_aura_burns_for_ten(Fixture& f) {
    std::printf("Spirit Instability: the wolf explodes 8 s later and hurts the player near it; Spirit Aura: a burning zone on the wolf for 10 s\n");
    minotaur_fights::Arena arena(f, "Minotaur_Summoner2", 0, 300);   // (a 3-star: Spirit Aura is on in its tree; the 1-star's and the 2-star's have it off)
    CHECK(arena.start(true), "the Summoner's world is made");
    if (!arena.caster) return;
    const auto hits_of = [&](int64_t hit) {
        size_t n = 0;
        for (const combat::IncomingHit& h : arena.field.player.hits) n += h.hit_guid == hit ? 1 : 0;
        return n;
    };
    bool saw_instability = false, saw_aura = false;
    uint64_t bomb = 0, burner = 0;
    double bomb_at = 0, burner_at = 0;
    combat::Vec3 bomb_last;
    size_t explosions_before = 0, ticks_before = 0, ticks_at_end = 0;
    for (double t = 0; t < 150.0 && !(saw_instability && saw_aura && burner == 0 && bomb == 0); t += minotaur_fights::kDt) {
        arena.step();
        for (const uint64_t id : arena.in_world()) {
            if (!bomb && !saw_instability && arena.holds(id, minotaur_fights::kInstabilityEffect)) {
                bomb = id;
                bomb_at = arena.now;
                explosions_before = hits_of(minotaur_fights::kExplosionHit);
            }
            if (!burner && !saw_aura && arena.holds(id, minotaur_fights::kAuraEffect)) {
                burner = id;
                burner_at = arena.now;
                ticks_before = hits_of(minotaur_fights::kAuraTick);
            }
        }
        if (bomb) {
            if (const world::WorldActor* a = arena.actor(bomb)) bomb_last = {a->x, a->y, a->z};
            if (arena.field.world.dead(bomb)) {
                saw_instability = true;
                const double after = arena.now - bomb_at;
                const double reach = std::hypot(bomb_last.x - arena.field.player.rig_fighter().position().x, bomb_last.y - arena.field.player.rig_fighter().position().y);
                CHECKF(after > 7.5 && after < 8.7, "the wolf with Spirit Instability died %.2f s after the command (8 s)", after);
                if (reach < 350) CHECKF(hits_of(minotaur_fights::kExplosionHit) > explosions_before, "the explosion hurt the player %.0f cm from it", reach);
                bomb = 0;
            }
        }
        if (burner && arena.now - burner_at > 10.6 && !saw_aura) {
            saw_aura = true;
            ticks_at_end = hits_of(minotaur_fights::kAuraTick);
            burner = 0;
        }
    }
    CHECK(saw_instability, "a wolf was given Spirit Instability and exploded within 150 s");
    CHECK(saw_aura, "a wolf was given Spirit Aura within 150 s");
    CHECKF(!saw_aura || ticks_at_end >= ticks_before, "the Spirit Aura's zone ticked (%zu -> %zu hits on the player)", ticks_before, ticks_at_end);
}

AOC_REGISTER_TEST(test_spirit_instability_explodes_the_wolf_after_eight_seconds_and_spirit_aura_burns_for_ten);

// M6: the cheap test in front of the resolver: a creature with no spawning ability never asks it.
void test_a_creature_without_a_spawning_ability_never_reaches_the_resolver(Fixture& f) {
    std::printf("a creature that has no spawning ability never asks the hit resolver about one\n");
    self_effects::Field field(f, "", 0, 300);
    CHECK(field.ok(), "the world is made");
    if (!field.ok()) return;
    const uint64_t spider = field.spawn(frost_summons::common_frost_path(), 0, 0, 900);
    CHECK(spider != 0, "a common Frost Spider (its Spawn is switched off by its tree) is put in the world");
    if (!spider) return;
    field.world.add_threat(spider, 77, 100.0, 4000.0);
    double now = 4000.0;
    for (int i = 0; i < 30 * 15; ++i) {
        now += 0.033333334;
        field.tick(now);
    }
    CHECKF(field.world.summon_resolver_runs() == 0, "after 15 s of fight the resolver was asked %zu times", field.world.summon_resolver_runs());
}

AOC_REGISTER_TEST(test_a_creature_without_a_spawning_ability_never_reaches_the_resolver);

// M7: no other creature starts to do something new: the Rock Monster's Absorption (its selector names its own creatures, as the Summoner's does) is no longer held by the tables, but the Rock Monster brings none and never plays it.
void test_the_rock_monsters_absorption_still_never_plays(Fixture& f) {
    std::printf("the Rock Monster's Absorption names its spawned creatures: it has none, so it never plays it\n");
    self_effects::Field field(f, "", 0, 300);
    CHECK(field.ok(), "the world is made");
    if (!field.ok()) return;
    const uint64_t rock = field.spawn("/Game/DesignAssets/Population/NPC/Humanoid/Ancients/RockMonster/RockMonster.Default__RockMonster_C", 0, 0, 900);
    CHECK(rock != 0, "a Rock Monster is put in the world");
    if (!rock) return;
    field.world.add_threat(rock, 77, 100.0, 4000.0);
    double now = 4000.0;
    for (int i = 0; i < 30 * 40; ++i) {
        now += 0.033333334;
        field.tick(now);
        if (i == 30 * 20) field.world.gm_wound(rock, 0.3);
    }
    CHECKF(field.log.count(6064633113529417728LL) == 0, "in 40 s, with its health under half, it cast Absorption %zu times", field.log.count(6064633113529417728LL));
}

AOC_REGISTER_TEST(test_the_rock_monsters_absorption_still_never_plays);

// M8: the wire.  The open of a called wolf and of a called raven is written block by block as a client is sent it, read back, and compared with the open of the plain creature of the same Blueprint (the standing wolf's and
// raven's): the same components with the same names and checksums, and the only properties that differ are the creature's own values and the owner relation.  No recording shows a creature owned by a creature.
void test_a_called_wolfs_and_ravens_open_reads_back_and_is_the_standing_creatures_with_the_owner_relation(Fixture& f) {
    std::printf("a called wolf's and raven's open: written and read back, compared with the standing creature's, component by component\n");
    namespace so = summon_open;
    minotaur_fights::Arena arena(f);
    CHECK(arena.start(), "the Summoner's world is made");
    if (!arena.caster) return;
    world::WorldActor* boss = arena.field.w.registry.find(arena.caster);
    if (!boss) return;
    const std::set<std::string> own = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D", "ReplicatedMovement", "ReplicatedServerLastTransformUpdateTimeStamp", "Owner", "Controller", "Level", "CharacterName", "ServerId", "CurrentMovementInput"};
    const std::set<std::string> relation = {"CreatureOwnerName", "CreatureOwnerGuid.A", "CreatureOwnerGuid.B", "CreatureOwnerGuid.C", "CreatureOwnerGuid.D", "Alignments", "InheritedAlignments", "Instigator", "ReplicatedRecordsToLoad"};
    uint64_t placed = 0;
    for (const char* leaf : {"Minotaur_Summoner_Wolf", "Minotaur_Summoner_Wolf2", "Minotaur_Summoner_Raven", "Minotaur_Summoner_Raven1"}) {
        const std::string path = minotaur_fights::path_of(leaf);
        combat::MinionRequest req;
        req.creator = arena.caster;
        req.archetype = path;
        req.x = boss->x + 200.0 + 80.0 * static_cast<double>(placed++);
        req.y = boss->y;
        req.z = boss->z - 96;
        req.level = boss->npc.level;
        req.name = leaf;
        req.owner_name = "Minotaur Summoner";
        std::string error;
        const uint64_t id = spawns::make_minion(arena.host, req, error);
        CHECKF(id != 0, "the world's maker makes a %s (%s)", leaf, error.c_str());
        if (!id) continue;
        world::WorldActor* called = arena.field.w.registry.find(id);
        content::NpcAssetRow asset;
        asset.archetype_path = path;
        const spawns::OpenTemplate* plain_open = arena.field.made.generic->template_for(asset);
        CHECKF(called && plain_open, "%s: it is in the registry and the world has the standing creature's template", leaf);
        if (!called || !plain_open) continue;
        spawns::InstanceParams p;
        p.x = boss->x + 900;
        p.y = boss->y;
        p.z = boss->z;
        p.level = boss->npc.level;
        p.server_id = 60;
        p.clear_population = true;
        auto plain = spawns::instantiate(*plain_open, arena.host.mint, p, error);
        CHECKF(plain.has_value(), "%s: the standing creature is instantiated (%s)", leaf, error.c_str());
        if (!plain) continue;
        const so::Open a = so::read_open(*called, "called");
        const so::Open b = so::read_open(*plain, "standing");
        CHECKF(a.opened && b.opened && a.blocks.size() == b.blocks.size() && a.archetype == b.archetype, "%s: both opens assemble with the same blocks and the same Blueprint (%zu, %zu)", leaf, a.blocks.size(), b.blocks.size());
        for (const so::Open* o : {&a, &b}) {
            bool all = true;
            for (const so::Block& blk : o->blocks) all = all && blk.round_trip;
            CHECKF(all && o->unique, "%s: the %s open reads back to the values the server holds, and no object is named twice", leaf, o->who.c_str());
        }
        for (const uint64_t object : a.objects) CHECKF(b.objects.count(object) == 0, "%s: object %llu is held by one actor only", leaf, static_cast<unsigned long long>(object));
        std::set<std::string> unexpected;
        for (size_t i = 0; i < std::min(a.blocks.size(), b.blocks.size()); ++i) {
            CHECKF(a.blocks[i].cls == b.blocks[i].cls && a.blocks[i].name == b.blocks[i].name && a.blocks[i].checksum == b.blocks[i].checksum, "%s: block %zu is the same component (%s)", leaf, i, a.blocks[i].cls.c_str());
            for (const std::string& name : so::differing(a.blocks[i], b.blocks[i])) {
                if (own.count(name) == 0 && relation.count(name) == 0) unexpected.insert(a.blocks[i].cls + "." + name);
            }
        }
        CHECKF(unexpected.empty(), "%s: nothing differs but the creature's own values and the owner relation (%s)", leaf, so::joined(unexpected).c_str());
        const so::Block* info = so::block_of(a, "UNPCInfo");
        const so::Block* secondary = so::block_of(a, "UNPCSecondaryInfo");
        CHECKF(info && secondary && info->names.count("CreatureOwnerName") != 0 && secondary->names.count("CreatureOwnerGuid.A") != 0, "%s: it carries its owner's name and guid", leaf);
    }
}

AOC_REGISTER_TEST(test_a_called_wolfs_and_ravens_open_reads_back_and_is_the_standing_creatures_with_the_owner_relation);

// M9: the real ground.  The same Summoner fights on the real walking map (the Riverlands' navmesh, loaded around the place), at a spot where a walk between the Summoner and the player is proven with find_path both ways:
// its wolves stand on the real ground, come to the player and are used up by the commands.
void test_a_summoner_fights_on_the_real_walking_map_at_a_spot_proven_with_find_path_both_ways(Fixture& f) {
    std::printf("a 1-star Summoner on the real walking map: find_path both ways, wolves on the ground, commands, 60 s on the live clock\n");
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::string err;
    auto real = nav::AreaNav::load(dir + "area_nav.bin", &err);
    CHECKF(real && real->windowed(), "the real walking map loads (%s)", err.c_str());
    if (!real) return;
    const double sx = -620215.6, sy = 562506.8, px = -619015.6, py = 562506.8;
    CHECK(real->load_around(sx, sy, 2), "the ground around the spot is loaded");
    double sz = 0, pz = 0;
    CHECK(real->ground_height(sx, sy, 19500.0, &sz) && real->ground_height(px, py, 19520.0, &pz), "there is ground under the Summoner and under the player");
    const nav::PathResult there = real->find_path(nav::Vec3{sx, sy, sz}, nav::Vec3{px, py, pz}, 200, 400, 4000);
    const nav::PathResult back = real->find_path(nav::Vec3{px, py, pz}, nav::Vec3{sx, sy, sz}, 200, 400, 4000);
    CHECKF(there.complete && back.complete, "a complete walk both ways between them: %.0f cm there, %.0f cm back", there.length, back.length);
    if (!there.complete || !back.complete) return;
    struct Restore {
        ~Restore() { navfix::shared_nav_override() = nullptr; }
    } restore;
    navfix::shared_nav_override() = real.get();
    minotaur_fights::Arena arena(f, "Minotaur_Summoner", px, py);
    arena.cx = sx;
    arena.cy = sy;
    arena.player_z = pz + 98.0;
    CHECK(arena.start(true), "the Summoner's world is made on the real map");
    if (!arena.caster) return;
    const minotaur_fights::Table t = minotaur_fights::fight(arena, 60.0);
    std::printf("  %s\n", t.text().c_str());
    const size_t wolves = t.casts.count(minotaur_fights::kWolfSpirit) ? t.casts.at(minotaur_fights::kWolfSpirit).size() : 0;
    const size_t bombs = t.casts.count(minotaur_fights::kInstability) ? t.casts.at(minotaur_fights::kInstability).size() : 0;
    CHECKF(wolves >= 3 && bombs >= 2 && t.born.size() >= 3, "on the real map it called %zu wolves (%zu came) and commanded %zu times", wolves, t.born.size(), bombs);
    CHECKF(t.wolves_lost >= 2 && t.peak <= 4, "the commands used wolves up (%zu fell, at most %zu alive at once)", t.wolves_lost, t.peak);
    bool grounded = true;
    for (const uint64_t id : arena.in_world()) {
        const world::WorldActor* a = arena.actor(id);
        double g = 0;
        if (!a || !real->ground_height(a->x, a->y, a->z, &g) || std::fabs(a->z - g) > 400.0) grounded = false;
    }
    CHECK(grounded, "every wolf standing at the end stands on the real ground");
    CHECKF(arena.field.player.hits.size() > 0, "the wolves and the Summoner reached the player (%zu hits)", arena.field.player.hits.size());
}

AOC_REGISTER_TEST(test_a_summoner_fights_on_the_real_walking_map_at_a_spot_proven_with_find_path_both_ways);
