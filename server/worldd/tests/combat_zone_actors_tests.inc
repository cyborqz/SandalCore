// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_zone_actors_tests.inc
//
//  Registered tests of test_worldd_combat: the fire a creature leaves on the ground is an actor every player near it sees (combat/combat_zone_actors.cpp).
//
//    the actor        the zone's record, the ability, the creature as Instigator, no AttachParent, even guids from the world's minter, an owner of nobody's, the net cull as its radius, put on the ground
//                     where the data's origin says; it fades out 60 ms and is destroyed 700 ms after the zone ends, the player's own delays
//    when it goes     the zone's own end; a dead creature's zone that the data ends with its instigator (the arsonist's ring and field), and not the one it does not (the goblin bomb's fire, which burns on);
//                     the creature leaving the world; the world itself
//    the registry     it changes only when the tick's loops are over: a real Fire Bomb thrown by a Flame Shaman, whose impact opens the zone inside the tick, is watched with a registry observer
//    who sees it      three connections, two within its net cull and one beyond it: both open it with the creature as its Instigator, both get the fade-out and the close, the third is sent nothing
//    the bounds       128 zones at most, each with one actor, and a zone that is left out has none
// ============================================================================

namespace zone_actors {

namespace repl = aoc::protocol::repl;
namespace emit = aoc::protocol::emit;

// The data (dist/content/content.db): the goblin bomb's patch (HitLocation, 6 s, nothing ends it with its caster) and the arsonist's ring (Owner, 9 s, ExpireIf IsDead(GetInstigator())).
constexpr int64_t kFireBomb = 6064631113649553408ll;
constexpr int64_t kFireBombChild = 6064631113687171079ll;
constexpr int64_t kFireBombZone = 6064631113682059270ll;
constexpr int64_t kFlameRing = 6064629308660187227ll;
constexpr int64_t kFlameRingSpawn = 6064629308703834209ll;
constexpr int64_t kFlameRingZone = 6064629308705603682ll;

constexpr int64_t kFireBombZoneHit = 6064631113693659145ll;
constexpr double kDt = 1.0 / 15.0;

/// A world with one Wolf standing at (x, y), the world's own minter (the server's allocator) and no player: the creature's hit is put into the world by hand (CombatWorld::open_zones_at).
struct Field {
    Fixture&                           f;
    combat_rig::World                  w;
    combat::NpcStatBook                book;
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    combat::CombatWorld                cw;
    uint64_t                           wolf = 0;
    long                               steps = 0;

    explicit Field(Fixture& fixture, double x = 0, double y = 0)
        : f(fixture), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          cw(w.registry, w.npcs.get(), &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, config(), [this] { return guids.next(); }) {
        const std::string path = wolf_archetype(f);
        if (!path.empty()) wolf = w.spawn(path, x, y, 10, 0);
    }
    static combat::CombatWorldConfig config() {
        combat::CombatWorldConfig c;
        c.seed = 5;
        return c;
    }
    bool ok() const { return w.problem.empty() && wolf != 0 && f.catalog->zone(kFireBombZone) && f.catalog->zone(kFlameRingZone); }
    double now() const { return static_cast<double>(steps) * kDt; }
    /// Ticks the world to `t` seconds, 15 times a second.
    void tick_to(double t) {
        while (static_cast<double>(steps + 1) * kDt <= t + 1e-9) {
            ++steps;
            w.npcs->tick(now());
            cw.tick(now());
        }
    }
    bool open(int64_t ability, int64_t hit, const combat::Vec3& at) { return cw.open_zones_at(wolf, ability, hit, at, now()); }
    const world::WorldActor* wolf_actor() const { return w.registry.find(wolf); }
};

/// The ids of the registry's lingering-effect actors.
std::vector<uint64_t> effect_ids(const world::ActorRegistry& registry) {
    std::vector<uint64_t> ids;
    registry.for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::Effect) ids.push_back(a.id);
    });
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool fading(const world::WorldActor& a) {
    const repl::Value* v = a.actor.obj.schema ? a.actor.obj.state.get(*a.actor.obj.schema, "bFadingOut") : nullptr;
    const bool* b = v ? v->get_if<bool>() : nullptr;
    return b && *b;
}

/// An object value of the actor's block (the Instigator): its NetGUID; an empty one when the block has none.
emit::FIntrepidNetworkGUID guid_value(const world::WorldActor& a, const char* path, bool* present = nullptr) {
    const repl::Value* v = a.actor.obj.schema ? a.actor.obj.state.get(*a.actor.obj.schema, path) : nullptr;
    const emit::FIntrepidNetworkGUID* g = v ? v->get_if<emit::FIntrepidNetworkGUID>() : nullptr;
    if (present) *present = g != nullptr;
    return g ? *g : emit::FIntrepidNetworkGUID{};
}

int64_t i64_value(const world::WorldActor& a, const char* path) {
    const repl::Value* v = a.actor.obj.schema ? a.actor.obj.state.get(*a.actor.obj.schema, path) : nullptr;
    const int64_t* i = v ? v->get_if<int64_t>() : nullptr;
    return i ? *i : -1;
}

/// A zone's record as the test changes it for one check and puts back.
struct ZoneEdit {
    content::ZoneRow* row;
    content::ZoneRow  saved;
    ZoneEdit(const abilities::Catalog& catalog, int64_t zone) : row(const_cast<content::ZoneRow*>(catalog.zone(zone))) {
        if (row) saved = *row;
    }
    ~ZoneEdit() {
        if (row) *row = saved;
    }
};

}  // namespace zone_actors

// What a Flame Shaman's bomb leaves is a ground patch the players see: the actor opens with the zone, names its creature, stands on the data's place and goes with the zone's end.
void test_a_creature_zone_is_an_actor_of_the_registry_for_its_life(Fixture& f) {
    std::printf("a creature's zone is an actor of the registry for its life: the zone's record, the ability and the creature in it, faded out 60 ms and destroyed 700 ms after the zone ends\n");
    zone_actors::Field fld(f, 0, 0);
    CHECK(fld.ok(), "the world, its Wolf and the data's zones are there");
    if (!fld.ok()) return;
    const content::ZoneRow* zone = f.catalog->zone(zone_actors::kFireBombZone);
    CHECK(zone->has_spawn && zone->spawn.net_cull == 3000.0 && zone->life_time == 6.0 && zone->spawn.attach.find("None") != std::string::npos && zone->spawn.origin.find("HitLocation") != std::string::npos,
          "the data: the bomb's patch lives 6 s, is attached to nobody, stands where the hit lands and is culled at 3,000 cm");
    const combat::Vec3 at{900, 300, 1100};
    CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, at), "the creature's hit opens its zone");
    CHECK(fld.cw.creature_zones() == 1 && fld.cw.zone_actors() == 1, "one zone runs and one actor stands for it");
    const std::vector<uint64_t> ids = zone_actors::effect_ids(fld.w.registry);
    CHECK(ids.size() == 1 && fld.cw.zone_actor_ids() == ids, "the registry holds that one lingering effect, and it is the zone's");
    if (ids.size() != 1) return;
    const world::WorldActor* a = fld.w.registry.find(ids[0]);
    const world::WorldActor* wolf = fld.wolf_actor();
    CHECK(a && wolf, "both actors are in the registry");
    if (!a || !wolf) return;
    CHECK(a->kind == world::ActorKind::Effect && a->owner == 0 && a->never_dormant && a->awake_radius_cm == 3000.0,
          "it is an Effect of nobody's (every connection is sent it), never dormant, awake within the zone's net cull");
    CHECK(a->id == a->actor.guid.ObjectId && (a->id & 1) == 0 && a->actor.guid.ServerId == 60 && a->actor.guid.Randomizer == 0x6ee87ee4u,
          "its id is its guid's ObjectId, even, minted by the world's allocator (its ServerId and Randomizer)");
    CHECK(zone_actors::guid_value(*a, "Instigator") == wolf->actor.guid, "the creature is its Instigator");
    bool has_parent = true;
    zone_actors::guid_value(*a, "AttachmentReplication.AttachParent", &has_parent);
    CHECK(!has_parent, "it names no AttachParent (the data attaches the zone to nobody)");
    CHECK(zone_actors::i64_value(*a, "LingeringEffectId") == zone_actors::kFireBombZone && zone_actors::i64_value(*a, "SourceRecordGuid") == zone_actors::kFireBomb,
          "its LingeringEffectId is the zone's record and its SourceRecordGuid the ability");
    CHECK(a->actor.subobjects.size() == 3, "it has the three subobjects the player's zone has");
    CHECK(std::fabs(a->x - at.x) < 1e-6 && std::fabs(a->y - at.y) < 1e-6 && std::fabs(a->z - at.z) < 300.0, "it stands where the hit landed, on the ground under it");
    CHECK(!zone_actors::fading(*a), "it is not fading while the zone burns");
    // its life: 6 s, then the fade at +60 ms and the destroy at +700 ms
    fld.tick_to(5.9);
    CHECK(fld.w.registry.find(ids[0]) && !zone_actors::fading(*fld.w.registry.find(ids[0])) && fld.cw.creature_zones() == 1, "at 5.9 s the zone burns and its actor stands, not fading");
    fld.tick_to(6.0 + combat::CombatWorld::kZoneActorFadeDelay + 0.2);
    CHECK(fld.cw.creature_zones() == 0, "at 6.26 s the zone is over");
    const world::WorldActor* fade = fld.w.registry.find(ids[0]);
    CHECK(fade && zone_actors::fading(*fade), "... its actor is still there and fades out (bFadingOut)");
    fld.tick_to(6.0 + combat::CombatWorld::kZoneActorCloseDelay - 0.1);
    CHECK(fld.w.registry.find(ids[0]) != nullptr, "... and stays until 700 ms after the end");
    fld.tick_to(6.0 + combat::CombatWorld::kZoneActorCloseDelay + 0.2);
    CHECK(fld.w.registry.find(ids[0]) == nullptr && fld.cw.zone_actors() == 0 && zone_actors::effect_ids(fld.w.registry).empty(), "then it is destroyed: nothing of the zone is left");
}
AOC_REGISTER_TEST(test_a_creature_zone_is_an_actor_of_the_registry_for_its_life);

// The fade and destroy delays are the player's zones' own.
void test_the_creature_zone_actor_delays_are_the_players(Fixture&) {
    std::printf("a creature zone's actor fades and closes with the player's own delays\n");
    CHECK(combat::CombatWorld::kZoneActorFadeDelay == AbilityPipeline::kZoneFadeDelay && combat::CombatWorld::kZoneActorCloseDelay == AbilityPipeline::kZoneCloseDelay,
          "60 ms to the fade-out and 700 ms to the destroy, as AbilityPipeline's");
}
AOC_REGISTER_TEST(test_the_creature_zone_actor_delays_are_the_players);

// The arsonist's ring stands at the creature's own feet (the data's Owner origin), and moves with the record's offset in the creature's frame.
void test_the_ring_of_an_owner_origin_stands_at_the_creature(Fixture& f) {
    std::printf("a zone whose origin is the creature stands at its feet, moved by the record's offset in the creature's frame\n");
    zone_actors::Field fld(f, 1200, -400);
    CHECK(fld.ok(), "the world, its Wolf and the data's zones are there");
    if (!fld.ok()) return;
    const content::ZoneRow* ring = f.catalog->zone(zone_actors::kFlameRingZone);
    CHECK(ring->has_spawn && ring->spawn.origin.find("Owner") != std::string::npos && ring->life_time == 9.0 && ring->spawn.net_cull == 3000.0 && ring->spawn.attach.find("None") != std::string::npos,
          "the data: the Flame Ring is a 9 s zone of the Owner origin, attached to nobody, culled at 3,000 cm");
    const world::WorldActor* wolf = fld.wolf_actor();
    const double wx = wolf->x, wy = wolf->y;
    // the hit that opens it landed somewhere else (the data's origin decides, not the hit's place)
    CHECK(fld.open(zone_actors::kFlameRing, zone_actors::kFlameRingSpawn, combat::Vec3{5000, 5000, 1100}), "the ring's spawn hit opens its zone");
    std::vector<uint64_t> ids = zone_actors::effect_ids(fld.w.registry);
    CHECK(ids.size() == 1, "one actor");
    if (ids.size() != 1) return;
    const world::WorldActor* a = fld.w.registry.find(ids[0]);
    CHECK(a && std::fabs(a->x - wx) < 1e-6 && std::fabs(a->y - wy) < 1e-6, "the ring is at the creature's feet, not where the hit landed");
    CHECK(a && zone_actors::i64_value(*a, "LingeringEffectId") == zone_actors::kFlameRingZone && zone_actors::i64_value(*a, "SourceRecordGuid") == zone_actors::kFlameRing,
          "it is the ring's record, of the Flame Ring ability");
    // an offset of 100 cm ahead of a creature that faces +Y (90 degrees) puts the ring 100 cm along +Y
    {
        zone_actors::ZoneEdit edit(*f.catalog, zone_actors::kFlameRingZone);
        edit.row->spawn.rel_x = 100;
        fld.w.registry.modify(fld.wolf, world::Change::Movement, [](world::WorldActor& w) { w.yaw_degrees = 90.0; });
        CHECK(fld.open(zone_actors::kFlameRing, zone_actors::kFlameRingSpawn, combat::Vec3{0, 0, 1100}), "a second ring, from a record with an offset");
        ids = zone_actors::effect_ids(fld.w.registry);
        CHECK(ids.size() == 2, "two actors");
        const world::WorldActor* b = nullptr;
        for (const uint64_t id : ids) {
            const world::WorldActor* c = fld.w.registry.find(id);
            if (c && std::fabs(c->y - (wy + 100.0)) < 1e-6) b = c;
        }
        CHECK(b && std::fabs(b->x - wx) < 1e-6, "the second ring is 100 cm ahead of the creature, along the way it faces");
    }
}
AOC_REGISTER_TEST(test_the_ring_of_an_owner_origin_stands_at_the_creature);

// The data's ExpireIf: the ring (and the field) end with the creature that opened them; the bomb's patch burns on.
void test_a_dead_creatures_zone_ends_as_the_data_says(Fixture& f) {
    std::printf("a dead creature's zone ends when the data says it does (the ring: ExpireIf IsDead(GetInstigator())) and burns on when it does not (the bomb's patch)\n");
    zone_actors::Field fld(f, 0, 0);
    CHECK(fld.ok(), "the world, its Wolf and the data's zones are there");
    if (!fld.ok()) return;
    const content::ZoneRow* ring = f.catalog->zone(zone_actors::kFlameRingZone);
    const content::ZoneRow* bomb = f.catalog->zone(zone_actors::kFireBombZone);
    const content::ExprRow* expire = ring->expire_if_expr != 0 ? f.catalog->expr(ring->expire_if_expr) : nullptr;
    CHECK(expire && expire->text == "IsDead(GetInstigator())" && bomb->expire_if_expr == 0, "the data: the ring ends with its instigator's death, the bomb's patch has no such rule");
    CHECK(fld.open(zone_actors::kFlameRing, zone_actors::kFlameRingSpawn, combat::Vec3{0, 0, 1100}) && fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{600, 0, 1100}),
          "the creature opens the ring and the bomb's patch");
    CHECK(fld.cw.creature_zones() == 2 && fld.cw.zone_actors() == 2, "two zones, two actors");
    const std::vector<uint64_t> ids = zone_actors::effect_ids(fld.w.registry);
    uint64_t ring_actor = 0, bomb_actor = 0;
    for (const uint64_t id : ids) {
        const world::WorldActor* a = fld.w.registry.find(id);
        if (a && zone_actors::i64_value(*a, "LingeringEffectId") == zone_actors::kFlameRingZone) ring_actor = id;
        if (a && zone_actors::i64_value(*a, "LingeringEffectId") == zone_actors::kFireBombZone) bomb_actor = id;
    }
    CHECK(ring_actor != 0 && bomb_actor != 0, "each zone has its actor");
    if (ring_actor == 0 || bomb_actor == 0) return;
    fld.tick_to(2.0);
    CHECK(fld.w.registry.find(ring_actor) && fld.w.registry.find(bomb_actor) && fld.cw.creature_zones() == 2, "two seconds in, both stand");
    std::string why;
    CHECK(fld.cw.gm_kill(fld.wolf, fld.now(), why), "the creature dies");
    fld.tick_to(2.0 + 0.3);
    CHECK(fld.cw.creature_zones() == 1, "the ring went out with it and the bomb's patch did not");
    const world::WorldActor* fading_ring = fld.w.registry.find(ring_actor);
    CHECK(fading_ring && zone_actors::fading(*fading_ring), "the ring's actor fades out");
    CHECK(fld.w.registry.find(bomb_actor) && !zone_actors::fading(*fld.w.registry.find(bomb_actor)), "the patch's actor does not");
    fld.tick_to(2.0 + 1.0);
    CHECK(fld.w.registry.find(ring_actor) == nullptr, "the ring's actor is destroyed within a second of the death");
    fld.tick_to(5.9);
    CHECK(fld.w.registry.find(bomb_actor) && fld.cw.creature_zones() == 1, "the bomb's patch still burns at 5.9 s, with its creature dead");
    // a zone the dead creature's last projectile opens after its death is over before it begins, when the data says so
    const size_t zones = fld.cw.creature_zones();
    CHECK(fld.open(zone_actors::kFlameRing, zone_actors::kFlameRingSpawn, combat::Vec3{0, 0, 1100}) && fld.cw.creature_zones() == zones && fld.cw.zone_actors() == 1,
          "a ring opened by the dead creature is not opened: no zone, no actor");
    CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{0, 900, 1100}) && fld.cw.creature_zones() == zones + 1 && fld.cw.zone_actors() == 2,
          "but a patch its bomb opens after its death burns, with its actor");
    fld.tick_to(6.0 + combat::CombatWorld::kZoneActorCloseDelay + 0.2);
    CHECK(fld.cw.creature_zones() == 1 && fld.cw.zone_actors() == 1, "the first patch is over and gone, the second one burns");
    fld.tick_to(5.9 + 6.0 + combat::CombatWorld::kZoneActorCloseDelay + 0.2);
    CHECK(fld.cw.creature_zones() == 0 && fld.cw.zone_actors() == 0 && zone_actors::effect_ids(fld.w.registry).empty(), "and then nothing is left");
}
AOC_REGISTER_TEST(test_a_dead_creatures_zone_ends_as_the_data_says);

// The creature leaves the world (its corpse goes, a game master removes it): the zones go with it, and so do their actors.
void test_a_removed_creatures_zone_actor_goes_with_it(Fixture& f) {
    std::printf("a creature that leaves the world takes its zones and their actors with it\n");
    zone_actors::Field fld(f, 0, 0);
    CHECK(fld.ok(), "the world, its Wolf and the data's zones are there");
    if (!fld.ok()) return;
    CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{300, 0, 1100}) && fld.open(zone_actors::kFlameRing, zone_actors::kFlameRingSpawn, combat::Vec3{0, 0, 1100}),
          "the creature opens two zones");
    fld.tick_to(1.0);
    CHECK(zone_actors::effect_ids(fld.w.registry).size() == 2, "two actors stand");
    // as the aftermath removes a corpse: the registry first, then the fights forget it
    fld.w.registry.remove(fld.wolf);
    fld.cw.forget(fld.wolf);
    CHECK(fld.cw.creature_zones() == 0, "its zones are forgotten");
    fld.tick_to(1.2);
    CHECK(fld.cw.zone_actors() == 0 && zone_actors::effect_ids(fld.w.registry).empty(), "and the actors left the registry at the next tick");
}
AOC_REGISTER_TEST(test_a_removed_creatures_zone_actor_goes_with_it);

// The world going away takes the actors it made out of the registry (the registry outlives it).
void test_the_zone_actors_go_with_the_world(Fixture& f) {
    std::printf("the actors of the creatures' zones leave the registry with the world that made them\n");
    combat_rig::World w;
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    const std::string path = wolf_archetype(f);
    const uint64_t wolf = path.empty() || !w.problem.empty() ? 0 : w.spawn(path, 0, 0, 10, 0);
    CHECK(wolf != 0, "a world and its Wolf");
    if (wolf == 0) return;
    {
        combat::CombatWorld cw(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, zone_actors::Field::config(), [&guids] { return guids.next(); });
        CHECK(cw.open_zones_at(wolf, zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{300, 0, 1100}, 0.0) &&
                  cw.open_zones_at(wolf, zone_actors::kFlameRing, zone_actors::kFlameRingSpawn, combat::Vec3{0, 0, 1100}, 0.0),
              "it opens two zones");
        CHECK(zone_actors::effect_ids(w.registry).size() == 2, "two actors stand in the registry");
    }
    CHECK(zone_actors::effect_ids(w.registry).empty() && w.registry.find(wolf) != nullptr, "the world is gone and so are its two actors; the creature, which is not its own, stays");
    // a world with no minter makes no actor, and its zones run as they did
    {
        combat::CombatWorld cw(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, zone_actors::Field::config());
        CHECK(cw.open_zones_at(wolf, zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{300, 0, 1100}, 0.0) && cw.creature_zones() == 1 && cw.zone_actors() == 0 &&
                  zone_actors::effect_ids(w.registry).empty(),
              "a world given no minter runs the zone and makes no actor");
    }
}
AOC_REGISTER_TEST(test_the_zone_actors_go_with_the_world);

// The cap: 128 zones, each with one actor; the 129th opens none, and every guid of the actors is even and held once.
void test_the_zone_cap_holds_and_the_guids_are_the_minters(Fixture& f) {
    std::printf("128 zones at most, each with an actor; a zone that is left out has none; every guid is even and minted once\n");
    zone_actors::Field fld(f, 0, 0);
    CHECK(fld.ok(), "the world, its Wolf and the data's zones are there");
    if (!fld.ok()) return;
    std::set<uint64_t> others;   // what the rest of the world takes from the same allocator, between the zones
    for (int i = 0; i < 128; ++i) {
        CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{i * 40.0, 0, 1100}), "a zone opens");
        others.insert(fld.guids.next().ObjectId);
    }
    CHECK(fld.cw.creature_zones() == 128 && fld.cw.zone_actors() == 128 && zone_actors::effect_ids(fld.w.registry).size() == 128, "128 zones stand, each with its actor in the registry");
    CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{0, 500, 1100}), "the 129th zone's hit lands");
    CHECK(fld.cw.creature_zones() == 128 && fld.cw.zone_actors() == 128 && zone_actors::effect_ids(fld.w.registry).size() == 128, "it is left out, and it has no actor");
    std::set<uint64_t> seen = others;
    bool even = true, unique = true, from_the_allocator = true;
    for (const uint64_t id : zone_actors::effect_ids(fld.w.registry)) {
        const world::WorldActor* a = fld.w.registry.find(id);
        if (!a) continue;
        std::vector<aoc::protocol::emit::FIntrepidNetworkGUID> guids{a->actor.guid};
        for (const aoc::protocol::repl::Subobject& s : a->actor.subobjects) guids.push_back(s.guid);
        for (const aoc::protocol::emit::FIntrepidNetworkGUID& g : guids) {
            even = even && (g.ObjectId & 1) == 0 && g.ObjectId != 0;
            unique = seen.insert(g.ObjectId).second && unique;
            from_the_allocator = from_the_allocator && g.ServerId == 60 && g.Randomizer == 0x6ee87ee4u && g.ObjectId >= aoc::protocol::ServerGuidAllocator::kFirstObjectId;
        }
    }
    CHECK(even && unique && from_the_allocator, "the 128 actors and their 384 subobjects have even guids, none of them repeated or taken by what else the allocator minted, all from its ServerId and Randomizer");
    // the whole zone goes: no actor is left once the zones are over
    fld.tick_to(6.0 + combat::CombatWorld::kZoneActorCloseDelay + 0.3);
    CHECK(fld.cw.creature_zones() == 0 && fld.cw.zone_actors() == 0 && zone_actors::effect_ids(fld.w.registry).empty(), "when they are over, no actor is left");
}
AOC_REGISTER_TEST(test_the_zone_cap_holds_and_the_guids_are_the_minters);

// A zone the data attaches to its caster (or has no spawn row for) is not made an actor: the attached open is the player's alone.  The zone itself runs.
void test_an_attached_zone_has_no_creature_actor(Fixture& f) {
    std::printf("a creature zone whose record attaches it to the caster, or has no spawn row, has no actor (and runs as it did)\n");
    zone_actors::Field fld(f, 0, 0);
    CHECK(fld.ok(), "the world, its Wolf and the data's zones are there");
    if (!fld.ok()) return;
    {
        zone_actors::ZoneEdit edit(*f.catalog, zone_actors::kFireBombZone);
        edit.row->spawn.attach = "EAbilitySystemAttachType::AttachedInstigator";
        CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{300, 0, 1100}), "the hit lands");
        CHECK(fld.cw.creature_zones() == 1 && fld.cw.zone_actors() == 0 && zone_actors::effect_ids(fld.w.registry).empty(), "an attached zone runs and has no actor");
    }
    {
        zone_actors::ZoneEdit edit(*f.catalog, zone_actors::kFireBombZone);
        edit.row->has_spawn = false;
        CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{600, 0, 1100}), "the hit lands again");
        CHECK(fld.cw.creature_zones() == 2 && fld.cw.zone_actors() == 0, "a zone the file holds no spawn row for runs and has no actor");
    }
    CHECK(fld.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{900, 0, 1100}) && fld.cw.creature_zones() == 3 && fld.cw.zone_actors() == 1,
          "with the record put back, the same zone has its actor");
}
AOC_REGISTER_TEST(test_an_attached_zone_has_no_creature_actor);

namespace zone_actors {

/// What a registry tells a test about the actors it adds and removes and the lingering effects it touches: whether the tick's loops were running at the time.
struct Watch final : world::ActorRegistry::Observer {
    const combat::CombatWorld* cw = nullptr;
    std::vector<bool>          at_add, at_touch, at_remove;
    void added(const world::WorldActor& a) override {
        if (a.kind == world::ActorKind::Effect) at_add.push_back(cw->tick_loops_live());
    }
    void touched(const world::WorldActor& a) override {
        if (a.kind == world::ActorKind::Effect) at_touch.push_back(cw->tick_loops_live());
    }
    void removed(const world::WorldActor& a) override {
        if (a.kind == world::ActorKind::Effect) at_remove.push_back(cw->tick_loops_live());
    }
};

/// One creature and one player who takes what it throws, with the real creature tables: the fight of the Fire Bomb's test, with the world's own minter.
struct Fight {
    Fixture&                           f;
    const combat::NpcAbilityData&      tables;
    Rig                                rig;
    combat_rig::World                  w;
    combat::NpcStatBook                book;
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    combat::CombatWorld                cw;
    mob_children::PipelinePlayer       player;
    combat::WorldHitPort               port;
    self_effects::CastLog              casts;
    uint64_t                           caster = 0;

    Fight(Fixture& fixture, const combat::NpcAbilityData& loaded, double px, double py)
        : f(fixture), tables(loaded), rig(4, 20, {}), book(*fixture.ctx->bundle, *fixture.ctx->gear),
          cw(w.registry, w.npcs.get(), &navfix::shared_nav(), *fixture.data, *fixture.catalog, book, fixture.motion, Field::config(), [this] { return guids.next(); }),
          player(rig, 77, {px, py, 1098}), port(cw, w.registry, player.fighter()) {
        cw.set_ability_data(&tables);
        cw.add_player(&player);
        rig.pipe->set_combat(&port);
    }
    bool ok() const { return rig.ok() && w.problem.empty(); }
    uint64_t spawn(const std::string& path, double x, double y, double aggro, const spawns::OpenTemplate* made) {
        const auto bp = f.motion.find(path);
        if (!bp) return 0;
        return w.spawn(path, x, y, 7, aggro, bp->half_height, made, &*bp);
    }
    void tick(double now) {
        if (const stats::StatValue* max = player.rig().cs->find(content::kGuidMaxHealth)) player.rig().cs->set_current(content::kGuidHealth, max->value);
        const combat::Vec3 at = player.rig_fighter().position();
        w.npcs->note_player(player.actor_id(), at.x, at.y, now);
        player.rig().run_to(now);
        w.npcs->tick(now);
        cw.tick(now);
        if (now > 0) casts.look(w.registry, caster, now);
    }
};

}  // namespace zone_actors

// A zone opens inside the tick (the impact of a thrown bomb lands in the tick's loop over the flights): its actor still enters the registry only when the loops are over.  The fight is the real one.
void test_a_bombs_patch_enters_the_registry_after_the_ticks_loops(Fixture& f) {
    std::printf("a Flame Shaman's Fire Bomb opens its patch inside the tick; the patch's actor enters and leaves the registry outside the tick's loops, and the fire still ticks 6 times\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const std::string path = creature_path(f, mob_children::kBoog);
    BanditOpen made;
    CHECK(!path.empty() && make_bandit_open(f, tables, path, made), "the world makes the open for Boog (an elite Flamespeaker)");
    if (path.empty() || !made.open) return;
    zone_actors::Fight fight(f, tables, 0, 100);
    CHECK(fight.ok(), "the fight's world is made");
    if (!fight.ok()) return;
    fight.caster = fight.spawn(path, 0, 1700, 2000, made.open);
    CHECK(fight.caster != 0, "Boog is put in the world 16 m from the player");
    if (fight.caster == 0) return;
    zone_actors::Watch watch;
    watch.cw = &fight.cw;
    fight.w.registry.set_observer(&watch);
    double opened_at = -1, appeared_at = -1, gone_at = -1, faded_at = -1, killed_at = -1, impact_at = -1;
    size_t most_actors = 0;
    bool killed = false;
    for (double now = zone_actors::kDt; now <= 25.0 + 1e-9; now += zone_actors::kDt) {
        fight.tick(now);
        if (!killed && fight.casts.count(zone_actors::kFireBomb) >= 1 && now > fight.casts.first(zone_actors::kFireBomb) + 2.7) {
            std::string why;
            killed = fight.cw.gm_kill(fight.caster, now, why);   // (after its bomb left: the one bomb's chain is what is read; its patch has no rule that ends it with its caster)
            killed_at = now;
        }
        const std::vector<uint64_t> actors = zone_actors::effect_ids(fight.w.registry);
        most_actors = std::max(most_actors, actors.size());
        if (opened_at < 0 && fight.cw.creature_zones() >= 1) opened_at = now;
        if (appeared_at < 0 && !actors.empty()) appeared_at = now;
        if (appeared_at >= 0 && gone_at < 0 && actors.empty()) gone_at = now;
        if (faded_at < 0 && !actors.empty() && fight.w.registry.find(actors[0]) && zone_actors::fading(*fight.w.registry.find(actors[0]))) faded_at = now;
        if (impact_at < 0) {
            for (const combat::IncomingHit& h : fight.player.hits) {
                if (h.hit_guid == zone_actors::kFireBombChild) impact_at = h.at;
            }
        }
        if (gone_at >= 0) break;
    }
    fight.w.registry.set_observer(nullptr);
    CHECK(killed, "the caster was killed after its bomb left");
    CHECKF(opened_at > 0 && appeared_at == opened_at, "the actor is in the registry in the tick that opened the zone (zone at %.3f s, actor at %.3f s)", opened_at, appeared_at);
    CHECKF(impact_at > 0 && opened_at >= impact_at - 1e-9 && opened_at < impact_at + 2 * zone_actors::kDt, "the zone opened at the impact (%.3f s; the impact at %.3f s), after the creature died at %.3f s", opened_at, impact_at, killed_at);
    CHECKF(gone_at >= opened_at + 6.0 + combat::CombatWorld::kZoneActorCloseDelay && gone_at < opened_at + 6.0 + combat::CombatWorld::kZoneActorCloseDelay + 3 * zone_actors::kDt,
           "the actor is destroyed 6 s and 700 ms after it opened (gone at %.3f s, opened at %.3f s)", gone_at, opened_at);
    CHECKF(faded_at >= opened_at + 6.0 + combat::CombatWorld::kZoneActorFadeDelay - 1e-9 && faded_at < gone_at, "it faded out before it went (the fade seen at %.3f s)", faded_at);
    CHECK(most_actors == 1, "one bomb, one patch, one actor");
    CHECKF(watch.at_add.size() == 1 && !watch.at_add[0], "the registry took the actor outside the tick's loops (%zu add)", watch.at_add.size());
    CHECKF(!watch.at_touch.empty() && std::none_of(watch.at_touch.begin(), watch.at_touch.end(), [](bool live) { return live; }), "... the fade-out touched it outside them (%zu touch)", watch.at_touch.size());
    CHECKF(watch.at_remove.size() == 1 && !watch.at_remove[0], "... and the removal was outside them (%zu removal)", watch.at_remove.size());
    CHECK(!fight.cw.tick_loops_live(), "no loop of the tick is live between ticks");
    size_t zone_hits = 0;
    for (const combat::IncomingHit& h : fight.player.hits) zone_hits += (h.hit_guid == zone_actors::kFireBombZoneHit && h.source_type == content::kSourceTypeZone) ? 1 : 0;
    CHECKF(zone_hits == 6, "the fire's ticks hurt the player as before: 6 over its 6 s (%zu)", zone_hits);
}
AOC_REGISTER_TEST(test_a_bombs_patch_enters_the_registry_after_the_ticks_loops);

namespace zone_actors {

/// One player's connection: the server's side with the player's own actor view, and the client that acknowledges what it is sent.
struct Link {
    static aoc::worldd::ConnectionConfig config(bool server) {
        aoc::worldd::ConnectionConfig c;
        c.outer = aoc::protocol::conn::OuterHeader{0x500c7696u, 0, 5};
        c.custom_field = aoc::protocol::conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d};
        c.server_initial_seq = server ? 14265 : 15870;
        c.client_initial_seq = server ? 15870 : 14265;
        return c;
    }
    struct Seen {
        uint32_t channel;
        bool     open, close, reliable;
        uint32_t reason;
    };
    aoc::worldd::Clock::time_point t{std::chrono::seconds(1000)};
    aoc::worldd::Connection        server{config(true), t};
    aoc::worldd::Connection        client{config(false), t};
    aoc::worldd::ActorView         view;
    std::vector<Seen>              seen;
    uint32_t                       channel = 0;   // the channel the zone's actor had when it was open

    Link(world::ActorRegistry& registry, uint64_t player)
        : view(registry, [player] {
                   aoc::worldd::ActorView::Config c;
                   c.player_id = player;
                   return c;
               }(),
               [](uint32_t i) { return i >= 3 && i <= 6; }) {}

    /// One pass of the player's view at (x, y), then the exchange with the client (the actor view's own test steps the same way).
    void step(double x, double y) {
        using std::chrono::milliseconds;
        view.tick(server, x, y, t);
        t += milliseconds(65);
        for (const auto& packet : server.flush(t)) {
            for (auto& b : client.receive(packet, t)) {
                if (b.channel != 0) seen.push_back({b.channel, b.open, b.close, b.reliable, b.close_reason});
            }
        }
        t += milliseconds(65);
        for (const auto& packet : client.flush(t)) server.receive(packet, t);
        for (const aoc::worldd::AckEvent& e : server.take_ack_events()) view.on_ack(e);
    }
    size_t count(uint32_t ch, bool open, bool close) const {
        size_t n = 0;
        for (const Seen& s : seen) n += (s.channel == ch && s.open == open && s.close == close) ? 1 : 0;
        return n;
    }
};

}  // namespace zone_actors

// Three players' connections: two within the zone's net cull are sent its actor, the creature as its Instigator, then its fade-out and its close; the third, beyond it, is sent none of it.
void test_the_players_within_the_net_cull_see_the_zone_and_the_ones_beyond_do_not(Fixture& f) {
    std::printf("three connections: the two within the zone's 30 m net cull are sent its actor (creature as Instigator), its fade-out and its close; the third, at 40 m, is sent none of it\n");
    zone_actors::Field fld(f, 0, 0);
    CHECK(fld.ok(), "the world, its Wolf and the data's zones are there");
    if (!fld.ok()) return;
    const world::WorldActor* wolf = fld.wolf_actor();
    zone_actors::Link near_a(fld.w.registry, 7), near_b(fld.w.registry, 8), far_c(fld.w.registry, 9);
    // the ring: it stands at the creature's feet, 9 s; the players stand 5 m, 20 m and 40 m away
    const double ax = 500, bx = -2000, cx = 4000;
    CHECK(fld.open(zone_actors::kFlameRing, zone_actors::kFlameRingSpawn, combat::Vec3{0, 0, 1100}), "the creature's ring opens");
    const std::vector<uint64_t> ids = zone_actors::effect_ids(fld.w.registry);
    CHECK(ids.size() == 1, "one actor in the registry");
    if (ids.size() != 1) return;
    const uint64_t id = ids[0];
    CHECK(fld.w.registry.find(id) && zone_actors::guid_value(*fld.w.registry.find(id), "Instigator") == wolf->actor.guid, "the creature is its Instigator");
    zone_actors::Link* links[3] = {&near_a, &near_b, &far_c};
    const double xs[3] = {ax, bx, cx};
    bool far_ever_sent = false;
    // two world ticks, then one pass of each view, for the whole life of the ring and a second beyond it
    for (int round = 0; round < 80; ++round) {
        fld.tick_to(fld.now() + 2 * zone_actors::kDt);
        for (int i = 0; i < 3; ++i) links[i]->step(xs[i], 0);
        for (int i = 0; i < 2; ++i) {
            if (links[i]->channel == 0 && links[i]->view.state_of(id) == world::ClientState::Awake) links[i]->channel = links[i]->view.channel_of(id);
        }
        far_ever_sent = far_ever_sent || far_c.view.state_of(id) != world::ClientState::None;
        if (round == 12) {
            CHECK(near_a.view.state_of(id) == world::ClientState::Awake && near_b.view.state_of(id) == world::ClientState::Awake, "the players at 5 m and 20 m hold the ring's actor open");
            CHECK(near_a.channel != 0 && near_b.channel != 0 && near_a.count(near_a.channel, true, false) == 1 && near_b.count(near_b.channel, true, false) == 1,
                  "each was sent exactly one open of it, on a channel of its own");
            CHECK(far_c.view.state_of(id) == world::ClientState::None, "the player at 40 m holds none");
        }
    }
    CHECK(!far_ever_sent, "the player beyond the net cull was never sent the actor");
    for (int i = 0; i < 2; ++i) {
        zone_actors::Link& l = *links[i];
        CHECKF(l.channel != 0 && l.count(l.channel, false, false) >= 1, "player %d was sent the fade-out update (bFadingOut) on its channel", i + 1);
        CHECKF(l.channel != 0 && l.count(l.channel, false, true) == 1, "player %d was sent the close, once", i + 1);
        uint32_t reason = 99;
        for (const zone_actors::Link::Seen& s : l.seen) {
            if (s.channel == l.channel && s.close) reason = s.reason;
        }
        CHECKF(reason == aoc::worldd::kCloseDestroyed, "player %d's close is Destroyed (reason %u)", i + 1, reason);
        CHECKF(l.view.state_of(id) == world::ClientState::None, "player %d holds nothing of it at the end", i + 1);
    }
    CHECK(fld.cw.zone_actors() == 0 && zone_actors::effect_ids(fld.w.registry).empty(), "the ring is gone from the world");
    // the player who walks out of the net cull's reach leaves it: a connection that holds the actor beyond the cull (and its hysteresis) is sent a close
    zone_actors::Field walk(f, 0, 0);
    zone_actors::Link walker(walk.w.registry, 11);
    CHECK(walk.open(zone_actors::kFireBomb, zone_actors::kFireBombChild, combat::Vec3{0, 0, 1100}), "a patch opens for a player who then walks away");
    const std::vector<uint64_t> w_ids = zone_actors::effect_ids(walk.w.registry);
    if (w_ids.size() != 1) return;
    double x = 500;
    for (int round = 0; round < 12; ++round) {
        walk.tick_to(walk.now() + 2 * zone_actors::kDt);
        walker.step(x, 0);
    }
    CHECK(walker.view.state_of(w_ids[0]) == world::ClientState::Awake, "he holds the patch within 30 m");
    x = 6000;   // 60 m
    for (int round = 0; round < 12; ++round) {
        walk.tick_to(walk.now() + 2 * zone_actors::kDt);
        walker.step(x, 0);
    }
    CHECK(walker.view.state_of(w_ids[0]) == world::ClientState::None, "at 60 m the patch is closed for him (the net cull and its hysteresis)");
}
AOC_REGISTER_TEST(test_the_players_within_the_net_cull_see_the_zone_and_the_ones_beyond_do_not);
