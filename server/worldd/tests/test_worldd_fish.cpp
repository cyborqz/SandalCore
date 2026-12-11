// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_fish.cpp  (sport fishing)
//
//  Sport fishing without a session, on the real content.db (AOC_CONTENT_DB, else dist/content/content.db of the working tree) and the real water file:
//
//  the donor      the hooked fish's retail open (a recorded open) reads to its last bit under the hand-written ASportFish schema: every block, with its bit count
//  the schemas    ASportFish (ANPCCharacter's 70 commands, SportFishInfo 71 to 73, ActiveFisher 74) and AFishingGround (AActor's 18, TrackingGuid 19 to 22, bIsChummed 23)
//  the data       the six lures, the chum, the four species and their ranges, the sizes' health and hook experience, the moves and the ground's place, all from content.db
//  the line       the bite (none before 6 s, the mean over many casts, the 59 s end) and the fight (the strain, the moves, the snap) on a clock
// ============================================================================
#include "test_support.h"

#include "combat/npc_replicator.h"
#include "content/content_db.h"
#include "protocol/repl/block_reader.h"
#include "protocol/schema/generated/ANPCCharacter.h"
#include "fishing/water_map.h"
#include "protocol/server_guid_allocator.h"
#include "spawns/captured_spawns.h"
#include "spawns/extra_schemas.h"
#include "spawns/fish_donors.h"
#include "sportfish/data.h"
#include "sportfish/line.h"
#include "sportfish/world.h"
#include "world/actor_registry.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>

using namespace aoc::worldd;
namespace fs = std::filesystem;
namespace repl = aoc::protocol::repl;
namespace schema = aoc::protocol::schema;

static int g_pass = 0, g_fail = 0;
#undef CHECK
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

static const char* db_path() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    if (env && *env) return env;
#ifdef FISH_CONTENT_DB_PATH
    if (fs::exists(FISH_CONTENT_DB_PATH)) return FISH_CONTENT_DB_PATH;
#endif
    return nullptr;
}

// ---- the donor ----------------------------------------------------------------------------------------------------------------------------------------------

static void test_donor() {
    std::printf("the hooked fish's retail open under the hand-written ASportFish schema\n");
    namespace fd = spawns::fish_donors;
    std::string error;
    const auto donors = spawns::FishDonors::load(error);
    CHECK(donors.has_value(), "the donor loads: every block reads to its last bit");
    if (!donors) {
        std::printf("  (%s)\n", error.c_str());
        return;
    }
    const spawns::OpenTemplate* sturgeon = donors->donor("SportFish_Sturgeon");
    CHECK(sturgeon && donors->opens().size() == 2 && donors->donor("SportFish_Marlin"), "two opens: the Sturgeon's donor and the Marlin's proof");
    if (!sturgeon) return;
    CHECK(sturgeon->category == "npc" && sturgeon->packet != 0, "it is a recorded open, an npc");
    CHECK(sturgeon->archetype_path.find("SportFish_Sturgeon.Default__SportFish_Sturgeon_C") != std::string::npos, "its archetype is the Sturgeon's class default object");
    CHECK(sturgeon->blocks.size() == 6, "six blocks: the actor and the five standing subobjects");
    const char* want[6] = {"ASportFish", "UAlignmentComponent", "UNPCInfo", "UNPCCombatInfo", "UAoCAbilityComponent", "UAoCStatsComponent"};
    bool classes = sturgeon->blocks.size() == 6;
    for (size_t i = 0; i < sturgeon->blocks.size() && classes; ++i) classes = sturgeon->blocks[i].cls == want[i] && sturgeon->blocks[i].schema != nullptr;
    CHECK(classes, "each block's class has a schema: ASportFish, Alignment, NPCInfo, NPCCombatInfo, AbilityComponent and StatsComponent");
    // the bit counts of the proof
    std::printf("  bit counts (each payload read to its last bit):");
    size_t total = 0;
    for (const fd::Open& o : fd::kOpens) {
        for (uint32_t b = 0; b < o.blocks; ++b) {
            const fd::Block& blk = fd::kBlocks[o.first_block + b];
            const fd::Payload& p = fd::kPayloads[blk.payload];
            std::printf(" %s %u;", blk.cls, p.bits);
            total += p.bits;
        }
    }
    std::printf(" total %zu\n", total);
    // every open of the table: the actor block reads whole under ASportFish and not one bit short, and not under ANPCCharacter alone
    for (const fd::Open& o : fd::kOpens) {
        const fd::Block& actor = fd::kBlocks[o.first_block];
        const fd::Payload& p = fd::kPayloads[actor.payload];
        std::string why;
        const auto whole = repl::load_object_state_hex(spawns::sport_fish_schema(), p.hex, p.bits, true, &why);
        const auto short_by_one = repl::load_object_state_hex(spawns::sport_fish_schema(), p.hex, p.bits - 1, true, &why);
        const auto under_npc = repl::load_object_state_hex(schema::gen::kANPCCharacter, p.hex, p.bits, true, &why);
        char msg[200];
        std::snprintf(msg, sizeof msg, "capture %u packet %u: the actor block's %u bits read whole under ASportFish", static_cast<unsigned>(o.capture), static_cast<unsigned>(o.packet), p.bits);
        CHECK(whole.has_value(), msg);
        CHECK(!short_by_one.has_value(), "and not one bit short");
        CHECK(!under_npc.has_value(), "under ANPCCharacter alone the block does not read: it carries the fish's own properties");
        if (!whole) continue;
        const schema::ClassSchema& s = spawns::sport_fish_schema();
        for (uint16_t h = 66; h <= 74; ++h) {
            const schema::RepCommand* c = s.command(h);
            const repl::Value* v = c ? whole->state.get(s, c->path) : nullptr;
            if (!v) continue;
            if (const auto* u = v->get_if<uint64_t>()) std::printf("    handle %u %s = %llu (unsigned)\n", h, c->path, static_cast<unsigned long long>(*u));
            else if (const auto* i = v->get_if<int64_t>()) std::printf("    handle %u %s = %lld\n", h, c->path, static_cast<long long>(*i));
            else if (const auto* f = v->get_if<float>()) std::printf("    handle %u %s = %.4f (float)\n", h, c->path, *f);
            else if (const auto* b = v->get_if<bool>()) std::printf("    handle %u %s = %d (bool)\n", h, c->path, *b ? 1 : 0);
            else if (const auto* g = v->get_if<aoc::protocol::emit::FIntrepidNetworkGUID>()) std::printf("    handle %u %s = object %llu\n", h, c->path, static_cast<unsigned long long>(g->ObjectId));
            else std::printf("    handle %u %s = (kind %d)\n", h, c->path, static_cast<int>(v->kind()));
        }
        const repl::Value* size = whole->state.get(s, "SportFishInfo.Size");
        const repl::Value* weight = whole->state.get(s, "SportFishInfo.FishWeight");
        const repl::Value* length = whole->state.get(s, "SportFishInfo.FishLength");
        CHECK(size && weight && length, "the retail open sets all three members of SportFishInfo");
    }
}

// ---- the schemas --------------------------------------------------------------------------------------------------------------------------------------------

static void test_schemas() {
    std::printf("the hand-written schemas\n");
    const schema::ClassSchema& fish = spawns::sport_fish_schema();
    const schema::ClassSchema& ground = spawns::fishing_ground_schema();
    CHECK(fish.commands.size() == 74 && fish.first_own_handle == 71, "ASportFish: ANPCCharacter's 70 commands and 4 of its own (71 to 74)");
    const schema::RepCommand* a = fish.command("SportFishInfo.Size");
    const schema::RepCommand* b = fish.command("SportFishInfo.FishWeight");
    const schema::RepCommand* c = fish.command("SportFishInfo.FishLength");
    const schema::RepCommand* d = fish.command("ActiveFisher");
    CHECK(a && a->handle == 71 && b && b->handle == 72 && c && c->handle == 73 && d && d->handle == 74, "SportFishInfo is handles 71 to 73 and ActiveFisher 74");
    CHECK(fish.command("CurrentMovementInput") && fish.command("AuthServerIDReplicated") && fish.field("SportFishInfo") && fish.field("ActiveFisher"), "the parent's commands and the class's fields answer by name");
    CHECK(ground.commands.size() == 23 && ground.first_own_handle == 19, "AFishingGround: AActor's 18 commands and 5 of its own (19 to 23)");
    const schema::RepCommand* g = ground.command("bIsChummed");
    CHECK(g && g->handle == 23 && g->type == schema::PropType::Bool, "bIsChummed is handle 23, a bool");
    CHECK(ground.command("TrackingGuid.A") && ground.command("TrackingGuid.A")->handle == 19 && ground.command("TrackingGuid.D")->handle == 22, "TrackingGuid holds handles 19 to 22 (never sent)");
    CHECK(spawns::find_class_schema("ASportFish") == &fish && spawns::find_class_schema("AFishingGround") == &ground && spawns::find_class_schema("ANPCCharacter") == &schema::gen::kANPCCharacter,
          "the lookup finds the two hand-written classes first and the generated ones after");
    // the ground's one value round-trips through a block
    repl::ObjectState state;
    state.schema = &ground;
    CHECK(state.state.set(ground, "bIsChummed", repl::Value::boolean(true)), "bIsChummed takes a value");
}

// ---- the data -----------------------------------------------------------------------------------------------------------------------------------------------

static sportfish::Data g_data;

static void test_data(const char* path) {
    std::printf("the data, from content.db\n");
    std::string error;
    auto d = sportfish::Data::load(path, error);
    CHECK(d.has_value(), "the data loads");
    if (!d) {
        std::printf("  (%s)\n", error.c_str());
        std::exit(2);
    }
    g_data = *d;
    CHECK(d->lures.size() == 6, "six lures in slot 74");
    bool stacks = true;
    for (const sportfish::Lure& l : d->lures) stacks = stacks && l.max_stack == 99;
    CHECK(stacks, "each a stack of up to 99");
    const sportfish::Lure* starter = nullptr;
    for (const sportfish::Lure& l : d->lures) {
        if (l.name.find("Starter") != std::string::npos) starter = &l;
    }
    CHECK(starter && std::fabs(starter->hook_rate - 0.05) < 1e-9 && starter->size[0] == 100 && starter->size[1] == 0 && starter->size[2] == 0, "the Starter: hook rate 0.05, always Small");
    CHECK(starter && starter->species[0] == 100 && starter->species[1] == 0 && starter->species[2] == 0 && starter->species[3] == 0, "the Starter: always the first species");
    CHECK(d->chum_items.size() == 2, "two chum items (fresh and salt)");
    CHECK(d->species.size() == 4 && d->species[0].leaf == "Walleye" && d->species[1].leaf == "Catfish" && d->species[2].leaf == "Pike" && d->species[3].leaf == "Garr", "the fresh table's four: Walleye, Catfish, Pike, Garr");
    CHECK(d->species[0].archetype() == "/Game/DesignAssets/Population/NPC/Beast/Fish/SportFish_Walleye.Default__SportFish_Walleye_C", "a species' archetype export path");
    CHECK(d->species[0].ranges[0].min_length == 35 && d->species[0].ranges[0].max_length == 66 && d->species[0].ranges[0].min_weight == 2 && d->species[0].ranges[0].max_weight == 4,
          "Walleye Fry: 35 to 66 long, 2 to 4 heavy");
    CHECK(d->sizes[0].health == 21000 && d->sizes[1].health == 32000 && d->sizes[2].health == 40000, "health 21,000 / 32,000 / 40,000");
    CHECK(d->sizes[0].regen == 17.5 && d->sizes[1].regen == 35 && d->sizes[2].regen == 45, "regeneration 17.5 / 35 / 45");
    CHECK(d->sizes[0].hook_xp == 75 && d->sizes[1].hook_xp == 75 && d->sizes[2].hook_xp == 75, "hook experience 75 Fishing XP each");
    CHECK(d->problem_seconds == 5 && d->problem_tick == 0.5 && d->strain_limit == 30, "a move lasts 5 s and ticks every 0.5 s; the line snaps at 30");
    CHECK(d->ground.respawn_seconds == 150 && std::fabs(d->ground.x - (-475581.6)) < 1.0 && std::fabs(d->ground.y - 346035.5) < 1.0, "the ground: the Riverlands instance at (-475581.6, 346035.5), respawn 150 s");
}

// ---- the line -----------------------------------------------------------------------------------------------------------------------------------------------

static sportfish::LineConfig line_config(double rate) {
    sportfish::LineConfig c;
    c.hook_rate = rate;
    c.move_seconds = g_data.problem_seconds;
    c.tick_seconds = g_data.problem_tick;
    c.strain_limit = g_data.strain_limit;
    return c;
}

static void test_line() {
    std::printf("the bite and the fight on a clock\n");
    using sportfish::LineStep;
    // never before the floor, however the draws fall
    {
        stats::SplitMix rng;
        std::vector<double> all_hit(100, 0.0);
        rng.script = &all_hit;
        sportfish::Line line(100.0, line_config(0.05));
        const auto early = line.advance(100.0 + sportfish::kBiteFloorSeconds, rng);
        CHECK(early.empty() && line.casting(), "no bite in the first 6 s, whatever the draw");
        const auto at = line.advance(100.0 + sportfish::kBiteFloorSeconds + 1.0, rng);
        CHECK(at.size() == 1 && at[0].step == LineStep::Bite && std::fabs(at[0].at - 107.0) < 1e-6, "the first roll is a second after the floor: a forced hit bites at 7 s");
    }
    // the cast ends at 59 s with no bite, and says so once
    {
        stats::SplitMix rng;
        std::vector<double> none(200, 0.999);
        rng.script = &none;
        sportfish::Line line(0.0, line_config(0.05));
        const auto before = line.advance(58.9, rng);
        CHECK(before.empty() && line.casting(), "a cast with no bite is still out at 58.9 s");
        const auto end = line.advance(59.0, rng);
        CHECK(end.size() == 1 && end[0].step == LineStep::TimedOut && std::fabs(end[0].at - 59.0) < 1e-6 && line.done(), "and ends at 59 s");
        CHECK(line.advance(200.0, rng).empty(), "nothing after the end");
        // rolls were made for 7 to 58 s: 52 of them
        CHECK(rng.scripted == 52, "52 rolls were made, at 7 to 58 s");
    }
    // the mean wait over many casts is the floor plus 1/rate
    {
        stats::SplitMix rng;
        rng.state = 12345;
        double sum = 0;
        int bites = 0;
        const int casts = 20000;
        for (int i = 0; i < casts; ++i) {
            sportfish::LineConfig c = line_config(0.05);
            c.cast_limit = 1e9;   // measure the bite alone
            sportfish::Line line(0.0, c);
            const auto ev = line.advance(1e6, rng);
            if (!ev.empty() && ev.back().step == LineStep::Bite) {
                sum += ev.back().at;
                ++bites;
            }
        }
        const double mean = sum / std::max(1, bites);
        std::printf("  mean wait of %d casts with the Starter's 0.05: %.2f s (6 + 1/0.05 = 26)\n", bites, mean);
        CHECK(bites == casts && std::fabs(mean - 26.0) <= 2.6, "the mean wait is within 10% of 6 + 1/0.05 s");
    }
    // a fight: three moves of ten ticks, the snap at 30
    {
        stats::SplitMix rng;
        rng.state = 7;
        sportfish::Line line(0.0, line_config(1.0));
        auto bite = line.advance(7.0, rng);
        CHECK(bite.size() == 1 && bite[0].step == LineStep::Bite && line.fighting(), "a sure hook bites at 7 s");
        const auto ev = line.advance(7.0 + 15.0, rng);
        int starts = 0, ends = 0, strains = 0, snaps = 0;
        double snap_at = 0;
        std::set<int> moves;
        for (const sportfish::LineEvent& e : ev) {
            if (e.step == LineStep::MoveStart) { ++starts; moves.insert(e.move); }
            if (e.step == LineStep::MoveEnd) ++ends;
            if (e.step == LineStep::Strain) ++strains;
            if (e.step == LineStep::Snap) { ++snaps; snap_at = e.at; }
        }
        CHECK(starts == 3 && ends == 2 && strains == 30 && snaps == 1, "three moves start, two end, 30 ticks of strain and one snap");
        CHECK(std::fabs(snap_at - 22.0) < 1e-6 && line.strain() == 30 && line.done(), "the line snaps 15 s after the bite, at 30 stacks");
        CHECK(ev.front().step == LineStep::MoveStart && std::fabs(ev.front().at - 7.0) < 1e-6, "the first move starts at the bite");
        // strain only grows: 1 to 30 in order
        int expect = 1;
        bool order = true;
        for (const sportfish::LineEvent& e : ev) {
            if (e.step == LineStep::Strain) order = order && e.strain == expect++;
        }
        CHECK(order, "the strain counts 1 to 30 in order");
        // the moves come uniformly over the five
        std::map<int, int> counts;
        for (int i = 0; i < 5000; ++i) {
            sportfish::Line l(0.0, line_config(1.0));
            l.advance(7.0, rng);
            const auto m = l.advance(7.0 + 0.5, rng);
            for (const sportfish::LineEvent& e : m) {
                if (e.step == LineStep::MoveStart) ++counts[e.move];
            }
        }
        bool uniform = counts.size() == 5;
        for (const auto& [m, n] : counts) uniform = uniform && n > 800 && n < 1200;
        CHECK(uniform, "each of the five moves starts about a fifth of the time");
    }
    // an ended line says nothing more
    {
        stats::SplitMix rng;
        sportfish::Line line(0.0, line_config(1.0));
        line.advance(7.0, rng);
        line.end();
        CHECK(line.advance(100.0, rng).empty() && line.done(), "a line the session ended queues nothing");
    }
}

// ---- the world ----------------------------------------------------------------------------------------------------------------------------------------------

namespace {
struct Rig {
    fishing::WaterMap                   water;
    world::ActorRegistry                registry;
    aoc::protocol::ServerGuidAllocator  guids{60, 0x6ee87ee4u};
    std::unique_ptr<sportfish::SportWorld> sw;
    std::string                         error;

    /// A lake 100 m square around the origin, surface at z = 1000 cm.
    Rig() {
        const std::string text = "body\t0\tlake\tTestLake\t6064631029846245378\t0\t0\t1000\noutline\t0\t-5000,-5000\t5000,-5000\t5000,5000\t-5000,5000\n";
        if (!water.parse(text, error)) {
            std::printf("  [FAIL] the test lake does not parse: %s\n", error.c_str());
            std::exit(2);
        }
    }
    bool make(const char* path, double x, double y, double now = 0) {
        sw = sportfish::SportWorld::make(path, water, registry, [this] { return guids.next(); }, 60, now, error, std::make_pair(x, y));
        return sw != nullptr;
    }
};
}  // namespace

static void test_ground(const char* path) {
    std::printf("the fishing ground: its place, its chum and its life\n");
    {
        Rig r;
        CHECK(r.make(path, 0, 0), "the world starts");
        const sportfish::Ground* g = r.sw->ground();
        CHECK(g != nullptr && r.sw->has_place(), "a ground is placed where the data's place is water");
        CHECK(g && g->z == 1000.0 && g->x == 0 && g->y == 0, "on the water's surface (z 1000)");
        CHECK(g && r.registry.find(g->actor) != nullptr && r.registry.find(g->actor)->kind == world::ActorKind::FishingGround && r.registry.count(world::ActorKind::FishingGround) == 1, "its actor is in the registry");
        CHECK(r.sw->placement().find("m from the data's place") != std::string::npos, "the log line says the distance");
        const repl::Value* v = g ? r.registry.find(g->actor)->actor.obj.state.get(spawns::fishing_ground_schema(), "bIsChummed") : nullptr;
        CHECK(v && v->get_if<bool>() && !*v->get_if<bool>(), "bIsChummed starts at 0");
        // the hand-built open: its archetype is the Blueprint's, its values are the two the class has
        const world::WorldActor* a = g ? r.registry.find(g->actor) : nullptr;
        CHECK(a && a->actor.open.archetype.size() == 2 && a->actor.open.archetype[0].name == "Default__BP_FishingGroundFreshwaterMed_C" &&
                  a->actor.open.archetype[1].name == "/Game/Blueprints/BP_FishingGroundFreshwaterMed" && a->actor.open.archetype[0].checksum == 0 && a->actor.open.archetype[1].checksum == 0,
              "its archetype is the Blueprint's default object in its package, with checksum 0");
        CHECK(a && a->actor.subobjects.empty() && a->actor.obj.schema == &spawns::fishing_ground_schema(), "no subobject, read under AFishingGround");
        // the chum
        CHECK(r.sw->chum(1.0), "the first chum chums the ground");
        CHECK(!r.sw->chum(2.0), "the second is refused: one caller wins");
        const repl::Value* c = r.registry.find(g->actor)->actor.obj.state.get(spawns::fishing_ground_schema(), "bIsChummed");
        CHECK(c && c->get_if<bool>() && *c->get_if<bool>() && r.sw->ground()->chummed, "the actor's bIsChummed is 1");
        // the capsule
        sportfish::Ground probe;
        probe.x = 0;
        probe.y = 0;
        probe.z = 1000;
        CHECK(sportfish::SportWorld::contains(probe, 0, 0, 1000) && sportfish::SportWorld::contains(probe, 3999, 0, 1000) && !sportfish::SportWorld::contains(probe, 4001, 0, 1000), "inside at 39.99 m, outside at 40.01 m");
        CHECK(sportfish::SportWorld::contains(probe, 0, 0, 1000 + 4999) && !sportfish::SportWorld::contains(probe, 0, 0, 1000 + 5001), "up to 50 m above the centre, not above");
        CHECK(!sportfish::SportWorld::contains(probe, 3000, 0, 1000 + 4000), "the hemispherical cap: a point at the rim and 40 m up is outside");
    }
    {   // the water is 20 m beyond the place: the nearest water's edge
        Rig r;
        CHECK(r.make(path, 7000, 5000), "a world whose place is 20 m from the water starts");
        const sportfish::Ground* g = r.sw->ground();
        CHECK(g != nullptr && g->x <= 5000 && g->y <= 5000 && g->x > 4000 && g->y > 4000 && r.sw->placement().find("20 m from the data's place") != std::string::npos, "the ground is placed on the nearest water and says so");
    }
    {   // no water within 100 m: a warning and none
        Rig r;
        CHECK(r.make(path, 50000, 0), "a world whose place has no water starts");
        CHECK(r.sw->ground() == nullptr && !r.sw->has_place() && r.registry.count(world::ActorKind::FishingGround) == 0, "no ground is placed");
        CHECK(r.sw->placement().find("no fishable water within 100 m") != std::string::npos, "the warning says why");
        r.sw->tick(10000);
        CHECK(r.sw->ground() == nullptr, "and none comes later");
    }
    {   // life: 3600 s, then 150 s, then a new, unchummed one
        Rig r;
        r.make(path, 0, 0, 100.0);
        r.sw->chum(101.0);
        const uint64_t first = r.sw->ground()->actor;
        const uint64_t gen = r.sw->generation();
        r.sw->tick(100.0 + 3599.9);
        CHECK(r.sw->ground() != nullptr, "the ground is up at 3599.9 s");
        r.sw->tick(100.0 + 3600.0);
        CHECK(r.sw->ground() == nullptr && r.registry.find(first) == nullptr && r.sw->generation() == gen + 1, "it is gone at 3600 s, actor and all");
        r.sw->tick(100.0 + 3600.0 + 149.0);
        CHECK(r.sw->ground() == nullptr, "none 149 s later");
        r.sw->tick(100.0 + 3600.0 + 150.0);
        CHECK(r.sw->ground() != nullptr && r.sw->ground()->actor != first && !r.sw->ground()->chummed && r.sw->generation() == gen + 2, "a new unchummed ground 150 s after, at the same place");
        CHECK(r.sw->ground() && r.sw->ground()->x == 0 && r.sw->ground()->y == 0, "at the same place");
    }
    {   // 200 hooked fish: it has run out
        Rig r;
        r.make(path, 0, 0, 0.0);
        for (int i = 1; i < sportfish::kGroundMaxHooked; ++i) r.sw->note_hook(10.0);
        CHECK(r.sw->ground() != nullptr && r.sw->ground()->hooked == 199, "the ground holds at 199 hooked fish");
        const int n = r.sw->note_hook(20.0);
        CHECK(n == 200 && r.sw->ground() == nullptr && r.registry.count(world::ActorKind::FishingGround) == 0, "the 200th ends it: run out of fish");
        r.sw->tick(169.9);
        CHECK(r.sw->ground() == nullptr, "no ground 149.9 s on");
        r.sw->tick(170.0);
        CHECK(r.sw->ground() != nullptr && r.sw->ground()->hooked == 0, "a fresh one 150 s later");
    }
    {   // the fish
        Rig r;
        r.make(path, 0, 0, 0.0);
        sportfish::FishSpec spec;
        spec.species = 0;
        spec.size = sportfish::Size::Large;
        spec.length = 100;
        spec.weight = 12;
        spec.x = 1500;
        spec.y = 0;
        spec.z = 1000;
        spec.owner = 77;
        std::string error;
        const auto fish = r.sw->spawn_fish(spec, 5.0, error);
        CHECK(fish.has_value(), "a fish is made");
        if (!fish) {
            std::printf("  (%s)\n", error.c_str());
            return;
        }
        const world::WorldActor* a = r.registry.find(fish->actor);
        CHECK(a && a->kind == world::ActorKind::SportFish && a->owner == 77 && r.sw->fish_up() == 1, "its actor is a SportFish of the registry owned by the fisher");
        CHECK(a && a->actor.open.archetype.size() == 2 && a->actor.open.archetype[0].name == "Default__SportFish_Walleye_C" && a->actor.open.archetype[1].name == "/Game/DesignAssets/Population/NPC/Beast/Fish/SportFish_Walleye",
              "its archetype is the Walleye's, not the donor's Sturgeon");
        const schema::ClassSchema& s = spawns::sport_fish_schema();
        const repl::Value* size = a ? a->actor.obj.state.get(s, "SportFishInfo.Size") : nullptr;
        const repl::Value* weight = a ? a->actor.obj.state.get(s, "SportFishInfo.FishWeight") : nullptr;
        CHECK(size && size->get_if<uint64_t>() && *size->get_if<uint64_t>() == 3 && weight && weight->get_if<float>() && *weight->get_if<float>() == 12.0f, "SportFishInfo: Large (3) and 12 weight");
        float health = 0;
        CHECK(a && combat::read_stat(*a, content::kGuidHealth, health) && health == 40000.0f && combat::read_stat(*a, content::kGuidMaxHealth, health) && health == 40000.0f, "health 40,000 for a Large fish");
        CHECK(a && a->x == 1500 && a->z == 1000, "it stands at the cast point");
        CHECK(r.sw->despawn_fish(fish->actor) && r.registry.find(fish->actor) == nullptr && r.sw->fish_up() == 0 && !r.sw->despawn_fish(fish->actor), "taken out of the world once");
        spec.species = 9;
        CHECK(!r.sw->spawn_fish(spec, 5.0, error).has_value(), "no such species: refused");
    }
}

int main() {
    spdlog::set_level(spdlog::level::warn);
    std::printf("test_worldd_fish\n");
    test_donor();
    test_schemas();
    const char* path = db_path();
    if (!path) {
        std::printf("  [FAIL] the content.db is not there (run scripts/extract_game_data.ps1)\n");
        return 2;
    }
    test_data(path);
    test_line();
    test_ground(path);
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
