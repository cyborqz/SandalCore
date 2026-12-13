// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_summon_tests.inc
//
//  Registered tests of test_worldd_combat: the Frost Spider's Spawn Spiderlings, the first move of a creature that brings another creature into the world.  In a fight the spider plays the move (2.0 s,
//  standing still); at its montage's notify (1.6263 s) its hit puts an effect on it that lists two Spider_MiniFrost, and the two come into the world just behind it, at its level, on its threat list with
//  its values, and fight beside it.  The data is the real ability, effect and spawn records and the real creature tables; the fights run on the live clock (the world's own 30 ticks a second, 33,333,334 ns
//  each, stepped on whole ticks from a creature that has lived for over an hour, and the AI's 0.2 s think grid), not on a rounder one.  Every way a spiderling can end is tested here: its own death, its
//  own fight's end, its caster's reset, its caster's death, a player logging out, the caster's removal by a game master or a town, and nobody near (the aftermath's corpse, no loot and no experience are
//  in test_worldd_aftermath).  (included by test_worldd_combat's clocks unit after the blinks; every test registers itself, see tests/README.md)
// ============================================================================

namespace frost_summons {

namespace repl = aoc::protocol::repl;

constexpr const char* kGiantDir = "/Game/DesignAssets/Population/NPC/Beast/Arachnid/GiantSpider/";
constexpr int64_t kSpawn = 6064630830577352705LL;          // Spider_SpawnFrostSpiderlings (the move)
constexpr int64_t kSpawnEffect = 6064630830596161539LL;    // Spider_SpawnFrostSpiderlings_Effect (its two spawn records)
constexpr int64_t kPlainSpawnEffect = 6064632428838518842LL;   // Spider_SpawnSpiderlings_Effect: the plain Spider's, whose creatures the world does not bring yet
constexpr int64_t kFrostBite = 6064631679601213459LL, kSwipe = 6064629205660794880LL, kDart = 6064630837157036044LL, kVenom = 6064630830477803520LL;
constexpr int64_t kMiniBite = 109111061141113LL;           // the Spider_MiniFrost's own attack
constexpr double  kDt = 0.033333334;                       // the world's own step: 30 ticks a second (the float the server adds up)
constexpr double  kOrigin = 4000.0;                        // a creature that has lived for over an hour: every "tree time" condition of its tree is open from the first step
constexpr double  kHit = 1.6262746;                        // the montage's hit notify (seconds at a play rate of 1)
constexpr uint64_t kPlayer = 77;

inline std::string frost_path() { return std::string(kGiantDir) + "Spider_RareSpawn_Ysshokk.Default__Spider_RareSpawn_Ysshokk_C"; }   // the rare Frost Spider: the one whose tree has the move on
inline std::string common_frost_path() { return std::string(kGiantDir) + "Spider_GiantFrost.Default__Spider_GiantFrost_C"; }   // the common one: its tree switches the move off
inline std::string mini_path() { return std::string(kGiantDir) + "Spider_MiniFrost.Default__Spider_MiniFrost_C"; }

/// A world with one Ysshokk (the rare Frost Spider) 7 m from the player, the real creature tables, and the way to make the creatures it brings (the same actor maker the world uses: spawns/minion_spawn.h).
struct Arena {
    Fixture&                  f;
    self_effects::Field       field;
    uint64_t                  caster = 0;
    spawns::MinionWorld       host;
    int                       hooks_seen = 0;   // the death hook's count
    std::vector<uint64_t>     died;             // the creatures the death hook was told of
    std::map<uint64_t, double> first_seen;      // each Spider_MiniFrost of the registry, when it was first seen
    std::map<uint64_t, GremCastView> last_view;
    std::map<uint64_t, std::vector<int64_t>> minion_casts;   // what each creature it brought has cast, in order
    size_t                    peak_alive = 0;
    double                    now = kOrigin;
    std::string               caster_path = frost_path();   // the Blueprint of the caster (a test may make it the common Frost Spider)

    double                    caster_z = std::numeric_limits<double>::quiet_NaN();   // the caster's origin height (NaN: one half height over the test world's plain)
    double                    caster_foot = std::numeric_limits<double>::quiet_NaN();   // the caster's feet's offset (NaN: the Blueprint's half height; the world's is that times the actor's scale)

    explicit Arena(Fixture& fixture, double px = 0, double py = 700, const nav::AreaNav* ground = nullptr, double pz = 1098) : f(fixture), field(fixture, "", px, py, ground, pz) {}

    bool start(bool with_death_hook = false, double cx = 0, double cy = 0) {
        if (!field.ok()) return false;
        caster = field.spawn(caster_path, cx, cy, 900, caster_z, caster_foot);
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
        if (with_death_hook) {
            field.world.set_death_hook([this](const combat::DeathEvent& e) {
                ++hooks_seen;
                died.push_back(e.npc);
            });
        }
        field.world.add_threat(caster, kPlayer, 100.0, kOrigin);   // the fight begins: the spider has the player on its table
        return true;
    }

    /// The Spider_MiniFrost actors of the registry (dead ones included), in id order.
    std::vector<uint64_t> in_world() const {
        std::vector<uint64_t> ids;
        field.w.registry.for_each([&](const world::WorldActor& a) {
            if (a.kind == world::ActorKind::Npc && a.npc.archetype == mini_path()) ids.push_back(a.id);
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

    /// One tick of the live clock, with what is looked at after it.
    void step() {
        now += kDt;
        field.tick(now);
        for (const uint64_t id : in_world()) {
            first_seen.emplace(id, now);
            const GremCastView view = grem_cast_view(field.w.registry, id);
            GremCastView& last = last_view[id];
            if (view.montage != 0 && (view.element != last.element || last.montage == 0)) minion_casts[id].push_back(view.ability);
            last = view;
        }
        peak_alive = std::max(peak_alive, alive());
    }
    void run(double seconds) {
        const double end = now + seconds;
        while (now + kDt <= end + 1e-9) step();
    }
    /// Steps until `done` holds or `seconds` have passed; whether it held.
    template <class F>
    bool run_until(double seconds, F&& done) {
        const double end = now + seconds;
        while (now + kDt <= end + 1e-9) {
            step();
            if (done()) return true;
        }
        return false;
    }
    /// The time the first creature was seen, the spider's first cast and the places they had when they came.
    double first_minion_at() const {
        double at = -1;
        for (const auto& [id, t] : first_seen) at = at < 0 ? t : std::min(at, t);
        return at;
    }
    const world::WorldActor* actor(uint64_t id) const { return field.w.registry.find(id); }
};

/// The local place of (x, y) in the frame of an actor that stands at (cx, cy) and faces `yaw` degrees: how far ahead of it and how far to its right.
inline std::pair<double, double> local_of(double x, double y, double cx, double cy, double yaw_degrees) {
    const double yaw = yaw_degrees * 3.14159265358979323846 / 180.0;
    const double dx = x - cx, dy = y - cy;
    return {dx * std::cos(yaw) + dy * std::sin(yaw), -dx * std::sin(yaw) + dy * std::cos(yaw)};
}

}  // namespace frost_summons

#define SUMMON_CHECK(cond, msg) CHECK(cond, msg)
#define SUMMON_CHECKF(cond, ...) CHECKF(cond, __VA_ARGS__)

// S1: the data.  The four rows of the move on the Frost Spiders' Blueprints are no longer held.  Two of them (the rare Ysshokk and Ysshokk Arbiss, whose tree sets SpawnsSpiderlings) are in play: the task, its 10 s
// cooldown, its standing still, its place in the tree and the 10 s into the fight it opens at.  The other two (the common Spider_GiantFrost and its second Blueprint, whose Blueprint sets SpawnsSpiderlings false)
// are switched off by the tree itself, as the plain Giant Spider's is: they never cast it.  The move's records are the data's (the hit on the spider itself puts the effect on it, and the effect lists two spawn
// records with the places, the level, the threat flags and the persistence the data says), and the world plays the Frost Spider's effect alone: the plain Spider's own, the Minotaur Summoner's and the rest keep
// playing their montage and bringing nobody.
void test_the_frost_spiders_summon_is_in_the_data_and_no_longer_held(Fixture& f) {
    std::printf("the Frost Spiders' Spawn Spiderlings: its rows are not held, the Ysshokk's are in play and the common Frost Spider's are switched off by its tree, and the effect lists the two spiderlings the data says\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    struct Carrier {
        const char* leaf;
        bool        plays;   // the tree has the task on for this Blueprint (SpawnsSpiderlings)
    };
    const Carrier kCarriers[] = {{"Spider_RareSpawn_Ysshokk.Default__Spider_RareSpawn_Ysshokk_C", true},
                                 {"Spider_Ysshokk_Arbiss_Ursine.Default__Spider_Ysshokk_Arbiss_Ursine_C", true},
                                 {"Spider_GiantFrost.Default__Spider_GiantFrost_C", false},
                                 {"Spider_GiantFrost2.Default__Spider_GiantFrost2_C", false}};
    for (const Carrier& c : kCarriers) {
        const std::vector<combat::CreatureAbility>* tree = tables.abilities_of(std::string(frost_summons::kGiantDir) + c.leaf);
        const combat::CreatureAbility* row = nullptr;
        if (tree) {
            for (const combat::CreatureAbility& t : *tree) row = t.ability == frost_summons::kSpawn ? &t : row;
        }
        SUMMON_CHECKF(row != nullptr, "%s has the Spawn row", c.leaf);
        if (!row) continue;
        SUMMON_CHECKF(!row->unknown && row->fight && row->off == !c.plays && row->why == (c.plays ? "" : "off"),
                      "%s: the Spawn row is no longer held and its tree has it %s (unknown %d, off %d, why '%s')", c.leaf, c.plays ? "on" : "off", row->unknown, row->off, row->why.c_str());
        SUMMON_CHECKF(row->task == "Spawn" && row->cooldown == 10.0 && row->stop_movement && row->order == 18, "%s: task Spawn, 10 s cooldown, standing still, order 18 (%s, %.1f s, %d, %d)", c.leaf, row->task.c_str(), row->cooldown, row->stop_movement, row->order);
        if (c.plays) {   // a rare opens it 10 s into the fight: the tree's fight-clock condition and nothing else
            SUMMON_CHECKF(row->groups.size() == 1 && row->groups[0].size() == 1 && row->groups[0][0].atom.kind == combat::CondAtom::Kind::FightTime && row->groups[0][0].atom.value == 10.0 && row->min_distance < 0 && row->max_distance < 0,
                          "%s: the move opens 10 s into the fight and has no range or other condition", c.leaf);
        }
    }
    const abilities::AbilityDef* move = f.catalog->ability(frost_summons::kSpawn);
    const abilities::EffectDef* effect = f.catalog->effect(frost_summons::kSpawnEffect);
    SUMMON_CHECK(move && effect, "the ability data has the move and its effect");
    if (!move || !effect) return;
    SUMMON_CHECK(effect->spawns.size() == 2, "the effect lists two spawn records");
    if (effect->spawns.size() == 2) {
        const content::EffectSpawnRow &a = effect->spawns[0], &b = effect->spawns[1];
        SUMMON_CHECK(a.record_guid == 6064630830598520836LL && b.record_guid == 6064630831886630985LL, "the two records are the data's (6064630830598520836, 6064630831886630985)");
        SUMMON_CHECKF(a.x == -100 && a.y == 50 && a.z == 0 && a.yaw == 180, "the first stands 1 m behind and 0.5 m to the right, facing 180 (%.0f, %.0f, %.0f, yaw %.0f)", a.x, a.y, a.z, a.yaw);
        SUMMON_CHECKF(b.x == -100 && b.y == -50 && b.z == 0 && b.yaw == 0, "the second stands 1 m behind and 0.5 m to the left, facing 0 (%.0f, %.0f, %.0f, yaw %.0f)", b.x, b.y, b.z, b.yaw);
        for (const content::EffectSpawnRow* r : {&a, &b}) {
            SUMMON_CHECK(combat::minion_archetype(r->actor_path) == frost_summons::mini_path(), "its Blueprint is the Spider_MiniFrost's class default object");
            SUMMON_CHECK(r->location_type == "ESpawnLocationType::LOC_RelativeOffset" && r->radius == 300 && r->extent == 1000, "relative offset, radius 300, extent 1000");
            SUMMON_CHECK(r->level_offset == 0 && !r->absolute_level, "the caster's level, plus nothing");
            SUMMON_CHECK(r->track_on_creator && r->persist_after_death && r->add_threats && r->copy_threat_values && !r->face_creator && !r->adjust_to_los, "tracked, persistent after its caster's death, the caster's threat list with its values");
        }
    }
    // the move: one hit on the spider itself that puts the effect on it, and nothing else
    SUMMON_CHECK(move->hits.size() == 1 && move->zones.empty() && move->effects.empty(), "the move is one hit, no zone, no effect of its own");
    if (move->hits.size() == 1) {
        const abilities::HitDef* hit = f.catalog->hit(move->hits[0].hit_guid);
        SUMMON_CHECK(hit && hit->row.applicable_targets == 1 && hit->effects.size() == 1 && hit->effects[0].effect_guid == frost_summons::kSpawnEffect, "its hit is on the spider alone and puts the spawn effect on it");
    }
    // the world plays this effect and no other: the plain Spider's (two Spider_Mini) is in the data and is not played yet
    const abilities::EffectDef* plain = f.catalog->effect(frost_summons::kPlainSpawnEffect);
    SUMMON_CHECK(plain && plain->spawns.size() == 2, "the data has the plain Spider's Spawn Spiderlings effect with its two records");
    SUMMON_CHECK(combat::plays_summon_effect(frost_summons::kSpawnEffect) && !combat::plays_summon_effect(frost_summons::kPlainSpawnEffect), "the world plays the Frost Spider's effect and not the plain Spider's");
    // the point of the data: no other creature's tables change (the plain Spiders' Spawn row stays off as the tree switches it off)
    const std::vector<combat::CreatureAbility>* giant = tables.abilities_of(std::string(frost_summons::kGiantDir) + "Spider_Giant.Default__Spider_Giant_C");
    bool giant_off = false;
    if (giant) {
        for (const combat::CreatureAbility& t : *giant) giant_off = giant_off || (t.ability == 6064632508023963778LL && t.off);
    }
    SUMMON_CHECK(giant_off, "the Giant Spider's own Spawn row is still switched off by its tree");
}

AOC_REGISTER_TEST(test_the_frost_spiders_summon_is_in_the_data_and_no_longer_held);

// S2: one cast brings exactly two.  The spider plays the move as its fight starts (the first row of its tree, no condition); the creatures come at the montage's notify and not before, are two, stand where the
// data says (1 m behind the spider and 0.5 m to either side, moved to the nearest ground within 300 cm), at the spider's level, with its threat list and its values; they are its creatures in the world's
// list and fight on their own (their own attack plays).
void test_one_cast_of_the_spawn_brings_exactly_two_spiderlings_at_the_datas_places(Fixture& f) {
    std::printf("one cast of Spawn Spiderlings brings two Spider_MiniFrost at the data's places, at the spider's level, with its threat list, and they fight\n");
    frost_summons::Arena arena(f);
    CHECK(arena.start(), "the Frost Spider's world is made");
    if (!arena.caster) return;
    const world::WorldActor* spider = arena.actor(arena.caster);
    const int level = spider ? spider->npc.level : 0;
    const abilities::EffectDef* effect = f.catalog->effect(frost_summons::kSpawnEffect);
    // until the first one comes: the cast and the notify
    const bool came = arena.run_until(20.0, [&] { return !arena.in_world().empty(); });
    SUMMON_CHECK(came, "the spider's Spawn Spiderlings brings creatures into the world within 20 s of the fight (its row opens 10 s into the fight)");
    if (!came) return;
    const double cast_at = arena.field.log.first(frost_summons::kSpawn);
    SUMMON_CHECKF(cast_at > 0, "the spider played Spawn Spiderlings (at %.2f s of the fight)", cast_at - frost_summons::kOrigin);
    const double delay = arena.first_minion_at() - cast_at;
    SUMMON_CHECKF(delay >= frost_summons::kHit - 0.1 && delay <= frost_summons::kHit + 0.25, "they come at the montage's notify, %.3f s after the cast began (the data: %.4f s)", delay, frost_summons::kHit);
    const std::vector<uint64_t> ids = arena.in_world();
    SUMMON_CHECKF(ids.size() == 2, "the cast brings exactly two creatures (%zu)", ids.size());
    SUMMON_CHECKF(arena.field.world.minions() == 2 && arena.field.world.minions_alive(arena.caster) == 2 && arena.field.world.minions_of(arena.caster).size() == 2, "the world lists the two as the spider's creatures");
    if (ids.size() != 2 || !spider || !effect || effect->spawns.size() != 2) return;
    const double cx = spider->x, cy = spider->y, cyaw = spider->yaw_degrees;
    // which record each stands for: the one nearer its own offset point
    std::map<uint64_t, size_t> record;
    for (const uint64_t id : ids) {
        const world::WorldActor* m = arena.actor(id);
        double best = 1e18;
        for (size_t r = 0; r < 2; ++r) {
            const combat::SpawnPoint p = combat::spawn_point(effect->spawns[r], cx, cy, cyaw);
            const double d = std::hypot(m->x - p.x, m->y - p.y);
            if (d < best) {
                best = d;
                record[id] = r;
            }
        }
    }
    SUMMON_CHECK(record[ids[0]] != record[ids[1]], "one stands at each record's place");
    for (const uint64_t id : ids) {
        const world::WorldActor* m = arena.actor(id);
        SUMMON_CHECK(m && m->kind == world::ActorKind::Npc && m->npc.archetype == frost_summons::mini_path(), "it is a Spider_MiniFrost");
        if (!m) continue;
        const combat::SpawnPoint want = combat::spawn_point(effect->spawns[record[id]], cx, cy, cyaw);
        const double off = std::hypot(m->x - want.x, m->y - want.y);
        const auto local = frost_summons::local_of(m->x, m->y, cx, cy, cyaw);
        SUMMON_CHECKF(off <= 300.0, "it stands %.0f cm from the record's place (within the data's 300 cm); %.0f cm ahead of the spider and %.0f cm to its right", off, local.first, local.second);
        SUMMON_CHECKF(local.first < 0, "it stands behind the spider (%.0f cm ahead of it)", local.first);
        SUMMON_CHECKF(m->npc.level == level && level > 0, "it has the spider's level (%d, the spider's %d)", m->npc.level, level);
        SUMMON_CHECK(arena.field.world.is_minion(id) && arena.field.world.minion_caster(id) == arena.caster, "the world lists it as the spider's creature");
        SUMMON_CHECK(m->npc.source == world::Source::Runtime && m->npc.respawn_rule == "NoRespawn", "it is a runtime creature that nothing refills");
        // the threat list: the player, with the spider's value (the same step: nothing has hit either yet)
        const npc::ai::NpcAi* ai = arena.field.world.ai_of(id);
        const npc::ai::NpcAi* mother = arena.field.world.ai_of(arena.caster);
        SUMMON_CHECK(ai && mother, "both have an AI");
        if (ai && mother) {
            SUMMON_CHECKF(ai->threat().has(frost_summons::kPlayer) && std::fabs(ai->threat().of(frost_summons::kPlayer) - mother->threat().of(frost_summons::kPlayer)) < 1e-9,
                          "the player is on its threat list with the spider's value (%.2f, the spider's %.2f)", ai->threat().of(frost_summons::kPlayer), mother->threat().of(frost_summons::kPlayer));
            SUMMON_CHECK(ai->threat().size() == mother->threat().size(), "its list holds the spider's entries and no others");
        }
    }
    // they fight on their own: within 6 s each has begun its fight and played its own attack, and they stay (the spider's own cast is over)
    arena.run(6.0);
    SUMMON_CHECKF(arena.alive() == 2, "no more than the cast's two stand 6 s later: the spider's next cast is 10 s after the first (%zu)", arena.alive());
    for (const uint64_t id : arena.in_world()) {
        const auto state = arena.field.world.ai_state(id);
        SUMMON_CHECKF(state && (*state == npc::ai::State::Attack || *state == npc::ai::State::Chase), "creature %llu is in its fight (%s)", static_cast<unsigned long long>(id), state ? npc::ai::state_name(*state) : "no AI");
        const auto casts = arena.minion_casts.find(id);
        const bool bit = casts != arena.minion_casts.end() && std::find(casts->second.begin(), casts->second.end(), frost_summons::kMiniBite) != casts->second.end();
        const world::WorldActor* body = arena.actor(id);
        const combat::Vec3 at = arena.field.player.rig_fighter().position();
        SUMMON_CHECKF(bit, "creature %llu has played its own attack, Bite (%zu casts; %s, %.0f cm from the player's centre, next attack '%s', %zu hits on the player in all, %llu attacks started, %s)", static_cast<unsigned long long>(id),
                      casts == arena.minion_casts.end() ? size_t(0) : casts->second.size(), state ? npc::ai::state_name(*state) : "no AI", body ? std::hypot(body->x - at.x, body->y - at.y) : -1.0, arena.field.world.next_attack_name(id).c_str(),
                      arena.field.player.hits.size(), static_cast<unsigned long long>(arena.field.world.stats().npc_attacks), arena.field.world.is_combatant(id) ? "a combatant" : "no combatant");
    }
}

AOC_REGISTER_TEST(test_one_cast_of_the_spawn_brings_exactly_two_spiderlings_at_the_datas_places);

// S2b: the negative control.  The common Frost Spider's tree switches the move off (SpawnsSpiderlings is false on its Blueprint): in a fight of 40 s, which is four times the 10 s the rare's move opens at, it
// never plays it and brings nobody, and it still fights with its other attacks.
void test_the_common_frost_spider_never_plays_the_spawn_and_brings_nobody(Fixture& f) {
    std::printf("the common Frost Spider's tree has Spawn Spiderlings switched off: 40 s of fight, no cast, no spiderling\n");
    frost_summons::Arena arena(f, 0, 300);
    arena.caster_path = frost_summons::common_frost_path();
    CHECK(arena.start(), "the common Frost Spider's world is made");
    if (!arena.caster) return;
    arena.run(40.0);
    SUMMON_CHECKF(arena.field.log.count(frost_summons::kSpawn) == 0 && arena.first_seen.empty() && arena.field.world.minions() == 0, "it played Spawn Spiderlings %zu times and brought %zu creatures", arena.field.log.count(frost_summons::kSpawn), arena.first_seen.size());
    SUMMON_CHECKF(arena.field.log.count(frost_summons::kFrostBite) + arena.field.log.count(frost_summons::kSwipe) >= 8, "and it fought with its other attacks (%zu Bites, %zu Swipes)", arena.field.log.count(frost_summons::kFrostBite), arena.field.log.count(frost_summons::kSwipe));
}

AOC_REGISTER_TEST(test_the_common_frost_spider_never_plays_the_spawn_and_brings_nobody);

// S3: the limit.  A spider whose creatures all stand does not cast the move, and fights on with its other attacks; when one dies the spider casts again, and the cast brings only as many as there is room for.
// The data's only number is the 5 applications of the effect, which nothing proves to count creatures: ten alive at once is the server's safety limit.
void test_the_limit_of_ten_holds_over_a_long_fight_and_the_spider_fights_on_with_its_other_attacks(Fixture& f) {
    std::printf("the limit: ten spiderlings alive at once, then no cast and the spider's other attacks go on; a death makes room for the next cast\n");
    frost_summons::Arena arena(f, 0, 300);   // (the player stands in its melee reach: its Bite and Swipe are in play, not its Frost Dart)
    CHECK(arena.start(), "the Frost Spider's world is made");
    if (!arena.caster) return;
    arena.run(120.0);
    const size_t casts = arena.field.log.count(frost_summons::kSpawn);
    SUMMON_CHECKF(arena.peak_alive == 10 && arena.alive() == 10, "ten stand after 120 s, never more (peak %zu, now %zu)", arena.peak_alive, arena.alive());
    SUMMON_CHECKF(casts == 5, "the spider cast the move five times (two each) and then stopped (%zu casts)", casts);
    SUMMON_CHECKF(arena.field.world.minions_alive(arena.caster) == 10 && arena.field.world.minions() == 10, "the world lists ten");
    // from the fifth cast on, its cooldown has been over for most of the fight: the other attacks were played
    const double last = [&] {
        double t = 0;
        for (const auto& c : arena.field.log.casts) t = c.ability == frost_summons::kSpawn ? c.t : t;
        return t;
    }();
    const size_t bites = arena.field.log.between(frost_summons::kFrostBite, last + 12.0, arena.now);
    const size_t swipes = arena.field.log.between(frost_summons::kSwipe, last + 12.0, arena.now);
    SUMMON_CHECKF(bites >= 5 && swipes >= 5, "with ten standing it fought on with its other attacks: %zu Bites and %zu Swipes in the %.0f s after the fifth cast's cooldown was over", bites, swipes, arena.now - (last + 12.0));
    // one dies: the next cast brings one, and only one (ten is the most)
    const std::vector<uint64_t> ids = arena.in_world();
    std::string why;
    CHECK(!ids.empty() && arena.field.world.gm_kill(ids.front(), arena.now, why), "one of them is killed");
    SUMMON_CHECKF(arena.alive() == 9 && arena.field.world.minions_alive(arena.caster) == 9, "nine stand now (%zu)", arena.alive());
    arena.run(16.0);
    SUMMON_CHECKF(arena.field.log.count(frost_summons::kSpawn) == 6, "the spider cast again within 16 s (%zu casts)", arena.field.log.count(frost_summons::kSpawn));
    SUMMON_CHECKF(arena.alive() == 10 && arena.peak_alive == 10, "the cast brought one: ten stand, never more (now %zu, peak %zu)", arena.alive(), arena.peak_alive);
}

AOC_REGISTER_TEST(test_the_limit_of_ten_holds_over_a_long_fight_and_the_spider_fights_on_with_its_other_attacks);

namespace frost_summons {

/// The fight up to the moment its two creatures are in the world and have been looked at for `after` seconds (the caster alive, the player in place).
inline bool bring_two(Arena& arena, double after = 0.4) {
    if (!arena.start()) return false;
    if (!arena.run_until(20.0, [&] { return arena.in_world().size() == 2; })) return false;
    arena.run(after);
    return arena.in_world().size() == 2;
}

}  // namespace frost_summons

// S4: every way a spiderling can end, each in a world of its own, each ending with the world as it was before the fight: the registry holds the spider and nothing else, the fights know no spiderling.
// (1) the spider dies: they fight on, and when their own fight ends (the player leaves) they are taken away (they have no home to walk to);
// (2) the spider is reset (a game master's reset), or its own fight ends (nobody is left to fight: the player logs out);
// (3) a game master (or a town) takes the spider out of the world alive;
// (4) a spiderling dies: its corpse is any creature's, and the slot is free again;
// (5) nobody is near them; (6) a spiderling dies as its spider resets; (7) the spider dies during its own cast.
void test_a_spider_that_dies_leaves_its_spiderlings_fighting_and_they_go_when_their_fight_ends(Fixture& f) {
    std::printf("the spider dies: its spiderlings fight on, and are taken away when their own fight is over; a player who logs out ends it\n");
    frost_summons::Arena arena(f);
    CHECK(frost_summons::bring_two(arena), "the spider brings two");
    if (arena.in_world().size() != 2) return;
    const std::vector<uint64_t> ids = arena.in_world();
    std::string why;
    CHECK(arena.field.world.gm_kill(arena.caster, arena.now, why), "the spider is killed");
    arena.run(0.2);
    for (const uint64_t id : ids) {
        SUMMON_CHECKF(arena.actor(id) && !arena.field.world.dead(id) && arena.field.world.is_minion(id) && arena.field.world.minion_caster(id) == 0, "creature %llu stands, listed, and its caster is none now", static_cast<unsigned long long>(id));
    }
    SUMMON_CHECK(arena.field.world.minions_of(arena.caster).empty(), "the dead spider has no creatures listed");
    arena.run(3.0);
    for (const uint64_t id : ids) {
        const auto state = arena.field.world.ai_state(id);
        SUMMON_CHECKF(arena.actor(id) && state && (*state == npc::ai::State::Attack || *state == npc::ai::State::Chase), "3 s after its spider's death creature %llu still fights (%s)", static_cast<unsigned long long>(id),
                      state ? npc::ai::state_name(*state) : "gone");
    }
    // the player logs out: their own fight is over
    arena.field.world.remove_player(&arena.field.player);
    arena.run(1.0);
    SUMMON_CHECKF(arena.in_world().empty() && arena.field.world.minions() == 0, "a second after the player left no spiderling stands (%zu in the registry, %zu listed)", arena.in_world().size(), arena.field.world.minions());
    for (const uint64_t id : ids) SUMMON_CHECKF(!arena.field.world.is_combatant(id) && arena.actor(id) == nullptr, "creature %llu is out of the registry and the fights", static_cast<unsigned long long>(id));
    SUMMON_CHECKF(arena.npcs_in_world() == 1 && arena.field.world.combatants() == 1, "the world is what it was: the spider's corpse alone (%zu creatures, %zu combatants)", arena.npcs_in_world(), arena.field.world.combatants());
}

AOC_REGISTER_TEST(test_a_spider_that_dies_leaves_its_spiderlings_fighting_and_they_go_when_their_fight_ends);

void test_a_spider_that_resets_or_loses_its_fight_takes_its_spiderlings_with_it(Fixture& f) {
    std::printf("the spider's reset (a game master's, and the end of its own fight: nobody left) takes every spiderling with it, in the same step\n");
    {
        frost_summons::Arena arena(f);
        CHECK(frost_summons::bring_two(arena), "the spider brings two");
        if (arena.in_world().size() != 2) return;
        const std::vector<uint64_t> ids = arena.in_world();
        arena.field.world.gm_reset(arena.caster, arena.now);
        arena.step();
        SUMMON_CHECKF(arena.in_world().empty() && arena.field.world.minions() == 0, "a game master's reset takes both within the step (%zu left, %zu listed)", arena.in_world().size(), arena.field.world.minions());
        for (const uint64_t id : ids) SUMMON_CHECK(!arena.field.world.is_combatant(id) && arena.actor(id) == nullptr, "and the fights forgot it");
        SUMMON_CHECKF(arena.npcs_in_world() == 1 && arena.field.world.combatants() == 1 && !arena.field.world.dead(arena.caster), "the spider is alone in the world and alive (%zu creatures)", arena.npcs_in_world());
    }
    {
        frost_summons::Arena arena(f);
        CHECK(frost_summons::bring_two(arena), "the spider brings two (the player will log out)");
        if (arena.in_world().size() != 2) return;
        arena.field.world.remove_player(&arena.field.player);
        const bool gone = arena.run_until(1.0, [&] { return arena.in_world().empty(); });
        SUMMON_CHECKF(gone && arena.field.world.minions() == 0, "when the spider has nobody left to fight and resets, they are gone within a second (%zu left)", arena.in_world().size());
        SUMMON_CHECKF(arena.npcs_in_world() == 1 && arena.field.world.combatants() == 1, "the world is what it was before the fight (%zu creatures, %zu combatants)", arena.npcs_in_world(), arena.field.world.combatants());
    }
    {
        // the player is far away: past its leash from the spider and from them, they all give up
        frost_summons::Arena arena(f);
        CHECK(frost_summons::bring_two(arena), "the spider brings two (the player will be taken far away)");
        if (arena.in_world().size() != 2) return;
        arena.field.player.rig_fighter().move_to({0, 40000, 1098});
        const bool gone = arena.run_until(2.0, [&] { return arena.in_world().empty(); });
        SUMMON_CHECKF(gone && arena.npcs_in_world() == 1, "a player 400 m away: the spiderlings leashed and are gone within 2 s (%zu left)", arena.in_world().size());
    }
}

AOC_REGISTER_TEST(test_a_spider_that_resets_or_loses_its_fight_takes_its_spiderlings_with_it);

void test_a_spider_taken_out_of_the_world_alive_takes_its_spiderlings_with_it(Fixture& f) {
    std::printf("a game master or a town takes the spider out of the world alive: its spiderlings go with it, whichever of the registry and the fights is told first\n");
    for (int order = 0; order < 2; ++order) {
        frost_summons::Arena arena(f);
        CHECK(frost_summons::bring_two(arena), "the spider brings two");
        if (arena.in_world().size() != 2) return;
        const std::vector<uint64_t> ids = arena.in_world();
        if (order == 0) {   // the aftermath's despawn, a game master's: the registry first, then the fights
            arena.field.w.registry.remove(arena.caster);
            arena.field.world.forget(arena.caster);
        } else {   // a town's people changing: the fights forget it, then the registry removes it
            arena.field.world.forget(arena.caster);
            arena.field.w.registry.remove(arena.caster);
        }
        arena.step();
        SUMMON_CHECKF(arena.in_world().empty() && arena.field.world.minions() == 0, "order %d: the spiderlings are gone in the step after the spider (%zu left, %zu listed)", order, arena.in_world().size(), arena.field.world.minions());
        for (const uint64_t id : ids) SUMMON_CHECK(!arena.field.world.is_combatant(id) && arena.actor(id) == nullptr, "and the fights forgot it");
        SUMMON_CHECKF(arena.npcs_in_world() == 0 && arena.field.world.combatants() == 0, "the world holds no creature (%zu, %zu combatants)", arena.npcs_in_world(), arena.field.world.combatants());
    }
}

AOC_REGISTER_TEST(test_a_spider_taken_out_of_the_world_alive_takes_its_spiderlings_with_it);

void test_a_spiderling_that_dies_leaves_its_corpse_to_the_aftermath_and_frees_its_place(Fixture& f) {
    std::printf("a spiderling dies: its corpse is any creature's (the aftermath closes it) and it counts for nothing; with no aftermath nothing is left of it\n");
    {   // with a death hook, as the aftermath is: the corpse stays until the aftermath closes it (registry, then the fights)
        frost_summons::Arena arena(f);
        CHECK(arena.start(true), "the spider's world is made, with a death hook");
        const bool two = arena.caster != 0 && arena.run_until(20.0, [&] { return arena.in_world().size() == 2; });
        CHECK(two, "the spider brings two");
        if (!two) return;
        arena.run(0.4);
        const std::vector<uint64_t> ids = arena.in_world();
        std::string why;
        CHECK(arena.field.world.gm_kill(ids[0], arena.now, why), "a spiderling is killed");
        arena.run(1.0);
        SUMMON_CHECKF(arena.hooks_seen == 1 && arena.died.size() == 1 && arena.died[0] == ids[0], "the death hook was told of it once (%d)", arena.hooks_seen);
        SUMMON_CHECK(arena.actor(ids[0]) && arena.field.world.dead(ids[0]), "its corpse stands in the registry for the aftermath to close");
        SUMMON_CHECKF(arena.alive() == 1 && arena.field.world.minions_alive(arena.caster) == 1, "it counts for nothing: one stands (%zu)", arena.alive());
        // the aftermath closes the corpse: the registry, then the fights
        arena.field.w.registry.remove(ids[0]);
        arena.field.world.forget(ids[0]);
        arena.run(0.2);
        SUMMON_CHECKF(arena.field.world.minions() == 1 && !arena.field.world.is_minion(ids[0]) && !arena.field.world.is_combatant(ids[0]), "the closed corpse is no longer listed or a combatant (%zu listed)", arena.field.world.minions());
        // the spider resets with the other one standing and, in the same step, a spiderling killed
        std::string why2;
        CHECK(arena.field.world.gm_kill(ids[1], arena.now, why2), "the other one is killed as the spider resets");
        arena.field.world.gm_reset(arena.caster, arena.now);
        arena.run(0.3);
        SUMMON_CHECK(arena.actor(ids[1]) && arena.field.world.dead(ids[1]), "the dead one is a corpse for the aftermath, not taken away under it");
        arena.field.w.registry.remove(ids[1]);
        arena.field.world.forget(ids[1]);
        arena.run(0.2);
        SUMMON_CHECKF(arena.in_world().empty() && arena.field.world.minions() == 0 && arena.npcs_in_world() == 1 && arena.field.world.combatants() == 1,
                      "the aftermath's closing leaves the spider alone in the world (%zu creatures, %zu combatants, %zu listed)", arena.npcs_in_world(), arena.field.world.combatants(), arena.field.world.minions());
    }
    {   // with no aftermath (no death hook): nothing would ever close the corpse, so the world takes it away
        frost_summons::Arena arena(f);
        CHECK(arena.start(false), "the spider's world is made, with no death hook");
        const bool two = arena.caster != 0 && arena.run_until(20.0, [&] { return arena.in_world().size() == 2; });
        CHECK(two, "the spider brings two");
        if (!two) return;
        arena.run(0.4);
        const std::vector<uint64_t> ids = arena.in_world();
        std::string why;
        CHECK(arena.field.world.gm_kill(ids[0], arena.now, why), "a spiderling is killed");
        arena.run(0.2);
        SUMMON_CHECKF(arena.actor(ids[0]) == nullptr && !arena.field.world.is_combatant(ids[0]) && arena.alive() == 1, "nothing is left of it (%zu stand)", arena.alive());
    }
}

AOC_REGISTER_TEST(test_a_spiderling_that_dies_leaves_its_corpse_to_the_aftermath_and_frees_its_place);

void test_spiderlings_with_nobody_near_and_a_spider_killed_in_its_own_cast_leave_nothing(Fixture& f) {
    std::printf("nobody near: a spiderling with no fight is taken away; a spider killed during its own cast brings nobody\n");
    {   // the player is out of everyone's reach when they come: they never begin a fight, and stand with none
        frost_summons::Arena arena(f);
        CHECK(arena.start(), "the spider's world is made");
        if (!arena.caster) return;
        const bool cast = arena.run_until(20.0, [&] { return arena.field.log.count(frost_summons::kSpawn) == 1; });
        CHECK(cast, "the spider begins its cast");
        if (!cast) return;
        arena.run(1.4);   // (the notify falls due 1.626 s after the cast began: the creatures come in the next step or two)
        arena.field.player.rig_fighter().move_to({0, 5200, 1098});   // (past the 35 m the creatures near a player are looked at in, within the creatures' reach: the spider keeps its fight)
        const bool came = arena.run_until(1.0, [&] { return !arena.in_world().empty(); });
        SUMMON_CHECKF(came, "they come, with the player 52 m away (%zu)", arena.in_world().size());
        const bool gone = arena.run_until(3.0, [&] { return arena.in_world().empty(); });
        SUMMON_CHECKF(gone && arena.field.world.minions() == 0 && arena.npcs_in_world() == 1, "and are taken away a moment later, with no fight to stand in (%zu left)", arena.in_world().size());
    }
    {   // the spider is killed after 1.0 s of its 1.63 s: the hit never lands
        frost_summons::Arena arena(f);
        CHECK(arena.start(), "the spider's world is made");
        if (!arena.caster) return;
        const bool cast = arena.run_until(20.0, [&] { return arena.field.log.count(frost_summons::kSpawn) == 1; });
        CHECK(cast, "the spider begins its cast");
        if (!cast) return;
        arena.run(1.0);
        std::string why;
        CHECK(arena.field.world.gm_kill(arena.caster, arena.now, why), "the spider is killed mid-cast");
        arena.run(4.0);
        SUMMON_CHECKF(arena.in_world().empty() && arena.first_seen.empty() && arena.field.world.minions() == 0, "no spiderling ever came (%zu seen)", arena.first_seen.size());
    }
}

AOC_REGISTER_TEST(test_spiderlings_with_nobody_near_and_a_spider_killed_in_its_own_cast_leave_nothing);

// S5: sixty seconds of the fight on the live clock.  The casts come about every 10 s (the data's cooldown, from the cast's start: the montage has no animation-end notify in the tables), and between them the
// spider uses its other attacks: the trap of a move that is first in its tree is that its timer wins every turn and the others starve.
namespace frost_summons {

/// 60 s of a fight on the live clock with the player `py` cm from the spider: the casts and what stood between them.
inline std::string sixty_seconds(Fixture& f, double py, bool melee) {
    (void)melee;
    std::printf("60 s of the fight on the live clock, the player %.0f cm away: the move about every 10 s, the other attacks between\n", py);
    frost_summons::Arena arena(f, 0, py);
    CHECK(arena.start(), "the Frost Spider's world is made");
    if (!arena.caster) return {};
    std::vector<double> alive_at_cast;
    size_t seen_casts = 0;
    while (arena.now + frost_summons::kDt <= frost_summons::kOrigin + 60.0) {
        arena.step();
        if (arena.field.log.count(frost_summons::kSpawn) > seen_casts) {
            seen_casts = arena.field.log.count(frost_summons::kSpawn);
            alive_at_cast.push_back(static_cast<double>(arena.alive()));
        }
    }
    std::string line;
    for (const auto& c : arena.field.log.casts) {
        line += (line.empty() ? "" : ", ") + std::string(f.catalog->ability(c.ability) ? f.catalog->ability(c.ability)->row.name : "?") + " " + std::to_string(c.t - frost_summons::kOrigin).substr(0, 5);
    }
    std::printf("  casts (s into the fight): %s\n  alive at each Spawn cast:", line.c_str());
    for (const double n : alive_at_cast) std::printf(" %.0f", n);
    std::printf("; alive at 60 s: %zu\n", arena.alive());
    line += "; alive when each Spawn cast began:";
    for (const double n : alive_at_cast) line += " " + std::to_string(static_cast<int>(n));
    line += "; alive at 60 s: " + std::to_string(arena.alive());
    const size_t spawns = arena.field.log.count(frost_summons::kSpawn);
    SUMMON_CHECKF(spawns == 5, "the move was cast %zu times in 60 s: it opens 10 s into the fight and comes every 10 s after", spawns);
    double previous = -1;
    bool gaps_ok = true;
    for (const auto& c : arena.field.log.casts) {
        if (c.ability != frost_summons::kSpawn) continue;
        if (previous >= 0) gaps_ok = gaps_ok && c.t - previous >= 10.0 - 1e-6 && c.t - previous <= 11.5;
        previous = c.t;
    }
    SUMMON_CHECK(gaps_ok, "two casts are 10.0 to 11.5 s apart (the cooldown, then the next think of the 0.2 s grid and the turn to face its target)");
    const size_t bites = arena.field.log.count(frost_summons::kFrostBite), swipes = arena.field.log.count(frost_summons::kSwipe), darts = arena.field.log.count(frost_summons::kDart), venom = arena.field.log.count(frost_summons::kVenom);
    SUMMON_CHECKF(bites >= 4 && swipes >= 4, "between the casts the spider used its other attacks: %zu Bites, %zu Swipes, %zu Venom Sprays, %zu Frost Darts", bites, swipes, venom, darts);
    // between two casts at least one other attack was played
    previous = -1;
    bool between_ok = true;
    for (const auto& c : arena.field.log.casts) {
        if (c.ability != frost_summons::kSpawn) continue;
        if (previous >= 0) {
            size_t others = 0;
            for (const auto& o : arena.field.log.casts) others += o.ability != frost_summons::kSpawn && o.t > previous && o.t < c.t ? 1 : 0;
            between_ok = between_ok && others >= 2;
        }
        previous = c.t;
    }
    SUMMON_CHECK(between_ok, "at least two other attacks were played between any two casts");
    SUMMON_CHECKF(arena.alive() == 2 * spawns, "two spiderlings for each cast stand at 60 s (%zu)", arena.alive());
    return line;
}

}  // namespace frost_summons

void test_the_spider_casts_every_ten_seconds_and_uses_its_other_attacks_between_on_the_live_clock(Fixture& f) {
    frost_summons::sixty_seconds(f, 300, true);
    frost_summons::sixty_seconds(f, 700, false);
}

AOC_REGISTER_TEST(test_the_spider_casts_every_ten_seconds_and_uses_its_other_attacks_between_on_the_live_clock);
