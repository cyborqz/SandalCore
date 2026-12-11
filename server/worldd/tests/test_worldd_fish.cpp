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
//  the answers    which answer solves which move, the damage and the strain they carry (all read from the data), the fish's Health with its regeneration, the answers it takes to land each
//                 size at Power 105, and the answers on the line (the move that ends, the stun, the strain that goes and comes, the snap, the landing)
//  the grounds    their place in the data's circles, at the edge of a lake (A6: no terrain known), and on its REAL water (A7): from the shore point the terrain's own heights are walked to the real
//                 waterline W and the ground stands 1500 cm past it; synthetic banks for the rule's edges, and the real data, water map and terrain (dist/content/area_nav.bin) for the grounds a start
//                 puts: over terrain 100 cm or more under the surface, real land inside the capsule, every circle
// ============================================================================
#include "test_support.h"

#include "bootstrap/character_setup.h"
#include "combat/npc_replicator.h"
#include "content/content_db.h"
#include "items/inventory.h"
#include "nav/area_nav.h"
#include "protocol/repl/block_reader.h"
#include "protocol/schema/generated/ANPCCharacter.h"
#include "fishing/water_map.h"
#include "protocol/server_guid_allocator.h"
#include "spawns/captured_spawns.h"
#include "spawns/extra_schemas.h"
#include "spawns/fish_donors.h"
#include "sportfish/data.h"
#include "sportfish/fight.h"
#include "sportfish/line.h"
#include "sportfish/world.h"
#include "world/actor_registry.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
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
    CHECK(d->ground.respawn_seconds == 150, "the ground set's instance respawns after 150 s");
    const sportfish::GroundArea& area = d->ground.area;
    CHECK(area.guid == 6064634652983361549ll && area.min_spawns == 2 && area.max_spawns == 2 && area.circles.size() == 7 && area.spawn == 6064634652544729088ll,
          "the ground: the Riverlands set's area keeps 2 grounds at once in 7 circles, placed by the world spawn Sport_Fishing_Fresh_Water");
    CHECK(std::fabs(area.x - (-529173.35)) < 1.0 && std::fabs(area.y - 478319.23) < 1.0 && std::fabs(area.z - 8188.2) < 1.0, "the placement is (-529173.3, 478319.2, 8188.2)");
    bool circles = area.circles.size() == 7;
    for (size_t i = 0; circles && i < area.circles.size(); ++i) circles = area.circles[i].ord == static_cast<int>(i) && area.circles[i].extent == 3000.0 && area.circles[i].weight == 1.0;
    CHECK(circles && area.circles[4].max_spawns == -4 && area.circles[0].max_spawns == 1, "each circle: its ord, a radius of 3000 cm, weight 1; the spawner's limit (1, and circle 4's -4: none)");
}

// ---- the line -----------------------------------------------------------------------------------------------------------------------------------------------

static sportfish::LineConfig line_config(double rate) {
    sportfish::LineConfig c;
    c.hook_rate = rate;
    c.move_seconds = g_data.problem_seconds;
    c.tick_seconds = g_data.problem_tick;
    c.strain_limit = g_data.strain_limit;
    c.stun_seconds = g_data.stun_seconds;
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

// ---- the answers --------------------------------------------------------------------------------------------------------------------------------------------

static const sportfish::Answer* answer_named(const char* name) {
    for (const sportfish::Answer& a : g_data.answers) {
        if (a.name == name) return &a;
    }
    return nullptr;
}

static void test_answers() {
    std::printf("the answers, from the data: which solves which move, the damage, the strain\n");
    const sportfish::Data& d = g_data;
    CHECK(d.answers.size() == 5, "five answers");
    // the data's pairs (the solved hit's requirement, the reel hits' own): Pull Right solves Swim Left, Pull Left Swim Right, Ease Line Running, Slow Reel Dive, Rapid Reel Breach
    const struct { const char* name; int64_t ability; int move; } want[5] = {{"Pull Right", 6064634216834727936ll, 0},  {"Pull Left", 6064634216851701761ll, 1}, {"Ease Line", 6064634216853405698ll, 2},
                                                                              {"Slow Reel", 6064634216855764995ll, 3},   {"Rapid Reel", 6064634216857141252ll, 4}};
    for (const auto& w : want) {
        const sportfish::Answer* a = answer_named(w.name);
        CHECK(a && a->ability == w.ability && a->move == w.move && d.answer(w.ability) == a, (std::string(w.name) + " solves " + sportfish::kMoves[w.move].name).c_str());
    }
    CHECK(d.answer(sportfish::kGuidRelease) == nullptr && d.answer(sportfish::kGuidSportCast) == nullptr, "Release and the cast are no answers");
    // the damage: the hits' stat mods as lines in Power
    const sportfish::Answer* pull = answer_named("Pull Right");
    const sportfish::Answer* slow = answer_named("Slow Reel");
    const sportfish::Answer* rapid = answer_named("Rapid Reel");
    CHECK(pull && pull->damage(105) == 1.0 && pull->damage(400) == 1.0 && answer_named("Ease Line")->damage(105) == 1.0, "a swim or a run answer takes 1 off the fish, whatever the Power");
    CHECK(slow && std::fabs(slow->damage(105) - 88.75) < 1e-9 && std::fabs(slow->damage(400) - 310.0) < 1e-9, "Slow Reel: Power x 0.75 + 10 (88.75 at Power 105, 310 at 400)");
    CHECK(rapid && std::fabs(rapid->damage(105) - 415.0) < 1e-9 && std::fabs(rapid->damage(400) - 710.0) < 1e-9, "Rapid Reel: Power + 310 (415 at Power 105, 710 at 400)");
    CHECK(sportfish::answer_damage(*slow, 105) == 88.75 * sportfish::kScaledHealthK && sportfish::answer_damage(*rapid, 400) == 710.0 * sportfish::kScaledHealthK && sportfish::answer_damage(*pull, 105) == sportfish::kScaledHealthK,
          "the scaled damage is the data's times K (15)");
    double mean = 0;
    for (const sportfish::Answer& a : d.answers) mean += a.damage(105) / 5.0;
    CHECK(std::fabs(mean - 101.35) < 1e-9, "the five answers average 101.35 at Power 105 (Fishing level 10, Starter lure)");
    // the strain: 3 / 2 / 1 stacks off for a Small / Medium / Large fish, 1 / 2 / 3 on for a wrong answer
    bool removed = true;
    for (const sportfish::Answer& a : d.answers) removed = removed && a.strain_removed[0] == 3 && a.strain_removed[1] == 2 && a.strain_removed[2] == 1;
    CHECK(removed, "a right answer takes 3 / 2 / 1 strain off the line for a Small / Medium / Large fish");
    CHECK(d.strain_added[0] == 1 && d.strain_added[1] == 2 && d.strain_added[2] == 3, "a wrong answer adds 1 / 2 / 3 strain");
    CHECK(d.stun_seconds == 1.0 && d.power_per_level == 10.0 && d.catch_xp == 125, "the stun is FISH_Cautious's 1 s; Power is 10 a Fishing level; the catch pays 125");
    CHECK(std::fabs(d.power(10, d.lures.front()) - (100.0 + d.lures.front().power)) < 1e-9, "Power: 10 x level + the lure's");
    const sportfish::Lure* starter = nullptr;
    for (const sportfish::Lure& l : d.lures) {
        if (l.name.find("Starter") != std::string::npos) starter = &l;
    }
    CHECK(starter && std::fabs(d.power(10, *starter) - 105.0) < 1e-9, "level 10 with the Starter lure is Power 105");
    bool tables = true;
    for (const sportfish::Species& s : d.species) {
        for (int z = 0; z < sportfish::kSizes; ++z) tables = tables && s.kill_table[z] != 0;
    }
    CHECK(tables && d.species[0].kill_table[0] != d.species[0].kill_table[1], "every species has a kill table for each size");
}

/// One fight of a fish of `size` whose answers are all right, one every `pace` seconds, at `power`: the answers it took to land it, with the regeneration between them.
static int answers_to_land(int size, double power, double pace, stats::SplitMix& rng) {
    const sportfish::SizeStats& st = g_data.sizes[size];
    sportfish::Fight fight(st.health, st.regen, 0.0);
    double t = 0;
    for (int n = 1; n < 100000; ++n) {
        t += pace;
        fight.regen(t);
        const sportfish::Answer& a = g_data.answers[std::min<size_t>(4, static_cast<size_t>(rng.rand_double() * 5))];   // the move that is on is any of the five, so is the right answer
        fight.hurt(sportfish::answer_damage(a, power));
        if (fight.landed()) return n;
    }
    return -1;
}

static void test_fight() {
    std::printf("the fish's health: regeneration, the damage and the answers it takes to land one\n");
    {
        sportfish::Fight f(21000, 17.5, 100.0);
        f.hurt(1000);
        f.regen(104.0);
        CHECK(std::fabs(f.health() - (20000 + 70)) < 1e-9, "1000 off, 4 s of regeneration at 17.5 a second: 20,070");
        f.regen(100.0);
        CHECK(std::fabs(f.health() - 20070) < 1e-9, "a clock that goes backwards changes nothing");
        f.regen(10000.0);
        CHECK(f.health() == 21000 && !f.landed(), "regeneration stops at the maximum");
        f.hurt(30000);
        CHECK(f.health() == 0 && f.landed(), "the Health ends at 0: landed");
    }
    stats::SplitMix rng;
    rng.state = 424242;
    // The contract's 15 / 25 / 33 are the answers the average damage (101.35 x K) takes off the health plus the regeneration; the real count of a fight is a stopping time on damages that run
    // from 15 (a Pull) to 6,225 (a Rapid Reel), so it overshoots: the means are about 1.5 above (and the retail's recorded fights took 29 and 32 answers for a Medium and a Large).
    const double want[3] = {15, 25, 33};
    const double over_low = -0.5, over_high = 2.5;
    for (int size = 0; size < sportfish::kSizes; ++size) {
        double sum = 0;
        int lo = 1000, hi = 0;
        const int trials = 20000;
        for (int i = 0; i < trials; ++i) {
            const int n = answers_to_land(size, 105, 7.0, rng);
            sum += n;
            lo = std::min(lo, n);
            hi = std::max(hi, n);
        }
        const double mean = sum / trials;
        std::printf("  MEASURED %s at Power 105, an answer every 7 s: mean %.2f answers to land (%d to %d), the contract's %g\n", sportfish::kSizeNames[size], mean, lo, hi, want[size]);
        CHECK(mean >= want[size] + over_low && mean <= want[size] + over_high,
              (std::string("a ") + sportfish::kSizeNames[size] + " fish is landed in about " + std::to_string(static_cast<int>(want[size])) + " answers at Power 105 (the mean of a fight overshoots the contract's number by up to 2.5)").c_str());
    }
    // a better angler lands it sooner
    {
        double low = 0, high = 0;
        for (int i = 0; i < 2000; ++i) {
            low += answers_to_land(0, 105, 7.0, rng);
            high += answers_to_land(0, 400, 7.0, rng);
        }
        CHECK(high < low, "more Power lands a fish in fewer answers");
    }
}

static sportfish::LineConfig answer_config() {
    sportfish::LineConfig c = line_config(1.0);
    c.stun_seconds = g_data.stun_seconds;
    return c;
}

static void test_line_answers() {
    std::printf("the answers on the line: the move ends, the stun, the strain\n");
    using sportfish::LineStep;
    stats::SplitMix rng;
    rng.state = 99;
    // a right answer ends the move, takes strain off and stuns the fish: the next move starts a second later
    {
        sportfish::Line line(0.0, answer_config());
        line.advance(7.0, rng);               // the bite
        line.advance(7.0, rng);               // the first move starts at the bite
        CHECK(line.move_active() && line.move_serial() == 1, "the first move is going on");
        line.advance(9.0, rng);               // four ticks: 4 strain
        CHECK(line.strain() == 4, "four ticks in two seconds: 4 strain");
        const auto ev = line.answer_right(9.0, 3);
        CHECK(ev.size() == 2 && ev[0].step == LineStep::MoveEnd && ev[1].step == LineStep::Strain && ev[1].strain == 1 && line.strain() == 1, "the move ends and 3 of the 4 stacks go");
        CHECK(!line.move_active(), "the fish is in its stun: no move");
        CHECK(line.answer_right(9.2, 3).empty() && line.answer_wrong(9.2, 1).empty(), "an answer in the stun does nothing");
        CHECK(line.advance(9.9, rng).empty() && line.strain() == 1, "no tick of strain in the stun");
        const auto next = line.advance(10.0, rng);
        CHECK(!next.empty() && next.front().step == LineStep::MoveStart && std::fabs(next.front().at - 10.0) < 1e-9 && line.move_serial() == 2 && line.move_active(), "the next move starts as the stun ends (1 s after the answer)");
        CHECK(line.answer_right(10.0, 5).size() == 2 && line.strain() == 0, "strain never goes below 0");
    }
    // a wrong answer adds strain, and the limit snaps
    {
        sportfish::Line line(0.0, answer_config());
        line.advance(7.0, rng);
        line.advance(7.0, rng);
        const auto ev = line.answer_wrong(7.0, 3);
        CHECK(ev.size() == 1 && ev[0].step == LineStep::Strain && ev[0].strain == 3 && line.strain() == 3 && line.move_active(), "a wrong answer adds 3 and the move goes on");
        // 27 more: the limit
        std::vector<sportfish::LineEvent> last;
        for (int i = 0; i < 9; ++i) last = line.answer_wrong(7.0, 3);
        CHECK(line.strain() == 30 && line.done() && last.size() == 2 && last[1].step == LineStep::Snap, "the 30th stack snaps the line");
        CHECK(line.answer_wrong(7.0, 3).empty() && line.answer_right(7.0, 3).empty(), "a snapped line takes no answer");
        sportfish::Line capped(0.0, answer_config());
        capped.advance(7.0, rng);
        capped.advance(7.0, rng);
        for (int i = 0; i < 9; ++i) capped.answer_wrong(7.0, 3);   // 27
        const auto over = capped.answer_wrong(7.0, 3);
        CHECK(over.front().strain == 30 && capped.strain() == 30, "the strain stops at the limit, not past it");
    }
    // the snap before the answer: a tick that snaps the line at the answer's time is the snap, and the answer finds no line
    {
        sportfish::Line line(0.0, answer_config());
        line.advance(7.0, rng);
        line.advance(7.0, rng);
        for (int i = 0; i < 9; ++i) line.answer_wrong(7.0, 3);   // 27 stacks
        const auto ticks = line.advance(8.5, rng);               // the ticks at 7.5, 8 and 8.5: 28, 29, 30
        CHECK(!ticks.empty() && ticks.back().step == LineStep::Snap && line.done(), "three ticks take the line from 27 to 30: it snaps");
        CHECK(line.answer_right(8.5, 3).empty() && line.strain() == 30, "an answer at the snapping tick's time finds no line: the snap came first");
        sportfish::Line other(0.0, answer_config());
        other.advance(7.0, rng);
        other.advance(7.0, rng);
        for (int i = 0; i < 9; ++i) other.answer_wrong(7.0, 3);
        other.advance(8.0, rng);                                 // 29
        CHECK(!other.answer_right(8.4, 3).empty() && other.strain() == 26 && !other.done(), "an answer before the snapping tick lowers the strain: the line holds");
    }
    // a landed line says nothing more
    {
        sportfish::Line line(0.0, answer_config());
        line.advance(7.0, rng);
        line.advance(7.0, rng);
        line.land();
        CHECK(line.done() && line.advance(100.0, rng).empty() && line.answer_right(8.0, 3).empty(), "a landed line queues nothing and takes no answer");
    }
    // a fight with a fast answerer (right as each move starts) lands a Small fish without a snap
    {
        int landed = 0, snapped = 0;
        double seconds = 0;
        int answers = 0;
        const int trials = 400;
        for (int i = 0; i < trials; ++i) {
            sportfish::Line line(0.0, answer_config());
            sportfish::Fight fight(g_data.sizes[0].health, g_data.sizes[0].regen, 7.0);
            line.advance(7.0, rng);
            double t = 7.0;
            bool done = false;
            int n = 0;
            while (!done && t < 1000.0) {
                t += 1.0;   // the stun is a second: he answers as the next move starts
                for (const sportfish::LineEvent& e : line.advance(t, rng)) {
                    if (e.step == LineStep::Snap) {
                        ++snapped;
                        done = true;
                    }
                }
                if (done || !line.move_active()) continue;
                const sportfish::Answer* right = nullptr;   // the right one for the move that is on
                for (const sportfish::Answer& cand : g_data.answers) {
                    if (cand.move == line.move()) right = &cand;
                }
                const sportfish::Answer& a = *right;
                fight.regen(t);
                fight.hurt(sportfish::answer_damage(a, 105));
                line.answer_right(t, a.strain_removed[0]);
                ++n;
                if (fight.landed()) {
                    ++landed;
                    answers += n;
                    seconds += t - 7.0;
                    done = true;
                }
            }
        }
        std::printf("  MEASURED a Small fish against an answerer who is right as each move starts: %d of %d landed, %d snapped, mean %.1f answers, %.1f s\n", landed, trials, snapped, answers / std::max(1.0, static_cast<double>(landed)),
                    seconds / std::max(1, landed));
        CHECK(landed == trials && snapped == 0, "every fight is won and none snaps");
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

    /// The water file the rigs take unless a test names another: a lake 100 m square around the origin, surface at z = 1000 cm.
    static constexpr const char* kSquareLake = "body\t0\tlake\tTestLake\t6064631029846245378\t0\t0\t1000\noutline\t0\t-5000,-5000\t5000,-5000\t5000,5000\t-5000,5000\n";

    Rig(const std::string& text = kSquareLake) {
        if (!water.parse(text, error)) {
            std::printf("  [FAIL] the test lake does not parse: %s\n", error.c_str());
            std::exit(2);
        }
    }
    /// A population area for the test lake: the circles as {x, y, extent} (cm) under a placement at the origin, `wanted` grounds at once, one ground to a circle.
    static sportfish::GroundArea area_of(const std::vector<std::array<double, 3>>& circles, int wanted) {
        sportfish::GroundArea a;
        a.guid = 77;
        a.min_spawns = a.max_spawns = wanted;
        for (size_t i = 0; i < circles.size(); ++i) {
            sportfish::AreaCircle c;
            c.ord = static_cast<int>(i);
            c.x = circles[i][0];
            c.y = circles[i][1];
            c.extent = circles[i][2];
            c.max_spawns = 1;
            a.circles.push_back(c);
        }
        return a;
    }
    bool make(const char* path, sportfish::GroundArea area, double now = 0, sportfish::TerrainHeight terrain = {}) {
        sw = sportfish::SportWorld::make(path, water, registry, [this] { return guids.next(); }, 60, now, error, std::move(area), std::move(terrain), &g_data);   // (the data loaded once by test_data: a load takes seconds)
        return sw != nullptr;
    }
};
}  // namespace

/// The one ground that stands (nullptr when none or several do).
static const sportfish::Ground* only_ground(const sportfish::SportWorld& sw) { return sw.grounds().size() == 1 ? &sw.grounds()[0] : nullptr; }

/// How far (x, y) is from the outline of the square lake of half side `half` around the origin, worked out from the square itself (not from the water map): inside, the least distance to a side.
static double square_gap(double half, double x, double y) { return std::min(half - std::fabs(x), half - std::fabs(y)); }

/// The point of that square's outline nearest to a point inside it, worked out from the square itself.
static std::pair<double, double> square_shore(double half, double x, double y) {
    if (std::fabs(x) >= std::fabs(y)) return {x >= 0 ? half : -half, y};
    return {x, y >= 0 ? half : -half};
}

/// How many of the world's placement lines contain `what`.
static size_t log_lines_with(const sportfish::SportWorld& sw, const char* what) {
    size_t n = 0;
    for (const std::string& line : sw.placement_log()) n += line.find(what) != std::string::npos ? 1 : 0;
    return n;
}

static void test_ground(const char* path) {
    std::printf("the fishing ground: its place, its chum and its life\n");
    {
        Rig r;
        CHECK(r.make(path, Rig::area_of({{0, 0, 500}}, 1)), "the world starts");
        const sportfish::Ground* g = only_ground(*r.sw);
        CHECK(g != nullptr && r.sw->wanted() == 1, "a ground is placed in the area's circle");
        CHECK(g && g->z == 1000.0 && std::hypot(g->drawn_x, g->drawn_y) <= 500.0 && std::fabs(square_gap(5000.0, g->x, g->y) - 2000.0) < 1.0 && g->circle == 0,
              "the drawn point is inside the circle and the ground is 20 m from its lake's shore, on the water's surface (z 1000)");
        CHECK(g && r.registry.find(g->actor) != nullptr && r.registry.find(g->actor)->kind == world::ActorKind::FishingGround && r.registry.count(world::ActorKind::FishingGround) == 1, "its actor is in the registry");
        CHECK(log_lines_with(*r.sw, "in circle 0") == 1 && log_lines_with(*r.sw, "on the surface of a lake") == 1 && log_lines_with(*r.sw, "from the circle's centre") == 1 && log_lines_with(*r.sw, "drawn at") == 1 &&
                  log_lines_with(*r.sw, "the shore point is") == 1 && log_lines_with(*r.sw, "m from the shore") == 1,
              "the log line says the circle, the drawn point and its distance to the circle's centre, the shore point, the ground's point, the water's kind and the ground's distance to the shore");
        const repl::Value* v = g ? r.registry.find(g->actor)->actor.obj.state.get(spawns::fishing_ground_schema(), "bIsChummed") : nullptr;
        CHECK(v && v->get_if<bool>() && !*v->get_if<bool>(), "bIsChummed starts at 0");
        // the hand-built open: its archetype is the Blueprint's, its values are the two the class has
        const world::WorldActor* a = g ? r.registry.find(g->actor) : nullptr;
        CHECK(a && a->actor.open.archetype.size() == 2 && a->actor.open.archetype[0].name == "Default__BP_FishingGroundFreshwaterMed_C" &&
                  a->actor.open.archetype[1].name == "/Game/Blueprints/BP_FishingGroundFreshwaterMed" && a->actor.open.archetype[0].checksum == 0 && a->actor.open.archetype[1].checksum == 0,
              "its archetype is the Blueprint's default object in its package, with checksum 0");
        CHECK(a && a->actor.subobjects.empty() && a->actor.obj.schema == &spawns::fishing_ground_schema(), "no subobject, read under AFishingGround");
        // the chum
        const uint64_t actor = g ? g->actor : 0;
        CHECK(r.sw->chum(actor, 1.0), "the first chum chums the ground");
        CHECK(!r.sw->chum(actor, 2.0), "the second is refused: one caller wins");
        CHECK(!r.sw->chum(actor + 1, 3.0), "a ground that does not stand cannot be chummed");
        const repl::Value* c = r.registry.find(actor)->actor.obj.state.get(spawns::fishing_ground_schema(), "bIsChummed");
        CHECK(c && c->get_if<bool>() && *c->get_if<bool>() && r.sw->find_ground(actor)->chummed, "the actor's bIsChummed is 1");
        // the capsule
        sportfish::Ground probe;
        probe.x = 0;
        probe.y = 0;
        probe.z = 1000;
        CHECK(sportfish::SportWorld::contains(probe, 0, 0, 1000) && sportfish::SportWorld::contains(probe, 3999, 0, 1000) && !sportfish::SportWorld::contains(probe, 4001, 0, 1000), "inside at 39.99 m, outside at 40.01 m");
        CHECK(sportfish::SportWorld::contains(probe, 0, 0, 1000 + 4999) && !sportfish::SportWorld::contains(probe, 0, 0, 1000 + 5001), "up to 50 m above the centre, not above");
        CHECK(!sportfish::SportWorld::contains(probe, 3000, 0, 1000 + 4000), "the hemispherical cap: a point at the rim and 40 m up is outside");
        CHECK(r.sw->ground_at(g->x, g->y, g->z) == r.sw->find_ground(actor) && r.sw->ground_at(g->x + 4001, g->y, g->z) == nullptr, "ground_at answers the ground whose capsule holds the point");
    }
    {   // the circle's centre is dry, 20 m beyond the lake's corner: the ground stands on the water inside the circle
        Rig r;
        CHECK(r.make(path, Rig::area_of({{7000, 5000, 3000}}, 1)), "a world whose circle is partly dry starts");
        const sportfish::Ground* g = only_ground(*r.sw);
        CHECK(g != nullptr && r.water.at(g->x, g->y).has_value() && r.water.at(g->drawn_x, g->drawn_y).has_value() && std::hypot(g->drawn_x - 7000, g->drawn_y - 5000) <= 3000.0 && std::fabs(g->x) <= 5000 &&
                  std::fabs(g->y) <= 5000 && std::fabs(g->shore_cm - 2000.0) < 1.0,
              "the drawn point is on the lake's water inside the circle, not on the dry centre, and the ground is on the water 20 m from the lake's shore");
        CHECK(g && std::fabs(g->from_centre - std::hypot(g->x - 7000, g->y - 5000)) < 1e-6, "and says how far it is from the circle's centre");
    }
    {   // no water in the circle: a warning and none
        Rig r;
        CHECK(r.make(path, Rig::area_of({{50000, 0, 3000}}, 1)), "a world whose circle has no water starts");
        CHECK(r.sw->grounds().empty() && r.registry.count(world::ActorKind::FishingGround) == 0, "no ground is placed");
        CHECK(log_lines_with(*r.sw, "has no point of water in it: it is skipped") == 1 && log_lines_with(*r.sw, "no fishing ground is placed") == 1, "the warnings say why");
        r.sw->tick(10000);
        CHECK(r.sw->grounds().empty(), "and none comes later");
    }
    {   // life: 3600 s, then 150 s, then a new, unchummed one in the circle
        Rig r;
        r.make(path, Rig::area_of({{0, 0, 500}}, 1), 100.0);
        const uint64_t first = r.sw->grounds().at(0).actor;
        r.sw->chum(first, 101.0);
        const uint64_t gen = r.sw->generation();
        r.sw->tick(100.0 + 3599.9);
        CHECK(r.sw->grounds().size() == 1, "the ground is up at 3599.9 s");
        r.sw->tick(100.0 + 3600.0);
        CHECK(r.sw->grounds().empty() && r.registry.find(first) == nullptr && r.sw->generation() == gen + 1, "it is gone at 3600 s, actor and all");
        r.sw->tick(100.0 + 3600.0 + 149.0);
        CHECK(r.sw->grounds().empty(), "none 149 s later");
        r.sw->tick(100.0 + 3600.0 + 150.0);
        const sportfish::Ground* again = only_ground(*r.sw);
        CHECK(again && again->actor != first && !again->chummed && r.sw->generation() == gen + 2, "a new unchummed ground 150 s after");
        CHECK(again && again->circle == 0 && std::hypot(again->drawn_x, again->drawn_y) <= 500.0 && std::fabs(square_gap(5000.0, again->x, again->y) - 2000.0) < 1.0, "the drawn point is in the circle again, and the ground 20 m from the shore");
    }
    {   // F2: the ground's respawn counts on the world's clock, whatever a session's clock says
        Rig r;
        r.make(path, Rig::area_of({{0, 0, 500}}, 1), 1000.0);
        r.sw->tick(1010.0);
        CHECK(r.sw->clock() == 1010.0, "the world keeps its clock");
        const uint64_t gen = r.sw->generation();
        r.sw->end_ground(r.sw->grounds().at(0).actor, sportfish::GroundEnd::RunOut);
        r.sw->tick(1010.0 + 149.0);
        CHECK(r.sw->grounds().empty(), "no ground 149 s after it ran out");
        r.sw->tick(1010.0 + 150.0);
        CHECK(r.sw->grounds().size() == 1 && r.sw->generation() == gen + 2, "a new one 150 s after, on the world's clock");
    }
    {   // 200 hooked fish: it has run out
        Rig r;
        r.make(path, Rig::area_of({{0, 0, 500}}, 1), 0.0);
        const uint64_t actor = r.sw->grounds().at(0).actor;
        for (int i = 1; i < sportfish::kGroundMaxHooked; ++i) r.sw->note_hook(actor);
        CHECK(r.sw->grounds().size() == 1 && r.sw->grounds()[0].hooked == 199, "the ground holds at 199 hooked fish");
        r.sw->tick(20.0);   // (the world's clock: the respawn counts from it, whatever clock the sessions run on)
        const int n = r.sw->note_hook(actor);
        CHECK(n == 200 && r.sw->grounds().empty() && r.registry.count(world::ActorKind::FishingGround) == 0, "the 200th ends it: run out of fish");
        CHECK(r.sw->note_hook(actor) == 0, "a ground that is gone counts no hook");
        r.sw->tick(169.9);
        CHECK(r.sw->grounds().empty(), "no ground 149.9 s on");
        r.sw->tick(170.0);
        CHECK(r.sw->grounds().size() == 1 && r.sw->grounds()[0].hooked == 0, "a fresh one 150 s later");
    }
    {   // the fish
        Rig r;
        r.make(path, Rig::area_of({{0, 0, 500}}, 1), 0.0);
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
        const auto fish = r.sw->spawn_fish(spec, error);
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
        const auto kept = r.sw->spawn_fish(spec, error);
        CHECK(kept && r.sw->fish_up() == 1 && r.sw->release_fish(kept->actor) && r.sw->fish_up() == 0 && r.registry.find(kept->actor) != nullptr && !r.sw->release_fish(kept->actor),
              "a landed fish is released: it is no fish on a line and stays in the registry (the aftermath's catch)");
        r.registry.remove(kept->actor);
        const auto gone = r.sw->spawn_fish(spec, error);
        r.registry.remove(gone->actor);
        r.sw->tick(1.0);
        CHECK(r.sw->fish_up() == 0, "a fish whose channel closed under the world is forgotten at the next tick");
        spec.species = 9;
        CHECK(!r.sw->spawn_fish(spec, error).has_value(), "no such species: refused");
    }
}

/// Two grounds stand at once, each in a circle of its own, and each lives its own life.
static void test_two_grounds(const char* path) {
    std::printf("two fishing grounds at once: a circle each, a life each\n");
    {
        Rig r;
        CHECK(r.make(path, Rig::area_of({{-2500, 0, 500}, {2500, 0, 500}}, 2), 10.0), "a world of two circles that keeps two grounds starts");
        const auto& gs = r.sw->grounds();
        CHECK(gs.size() == 2 && r.sw->wanted() == 2 && r.registry.count(world::ActorKind::FishingGround) == 2, "two grounds stand at once");
        if (gs.size() != 2) return;
        CHECK(gs[0].circle != gs[1].circle && gs[0].actor != gs[1].actor, "in two different circles");
        const double cx[2] = {-2500, 2500};
        bool inside = true, wet = true;
        for (const sportfish::Ground& g : gs) {
            inside = inside && std::hypot(g.drawn_x - cx[g.circle], g.drawn_y) <= 500.0 && std::fabs(square_gap(5000.0, g.x, g.y) - 2000.0) < 1.0;
            wet = wet && r.water.at(g.x, g.y).has_value() && g.z == 1000.0;
        }
        CHECK(inside && wet, "each drawn point is inside its circle and each ground is 20 m from its lake's shore and answers as water, at the water's surface");
        CHECK(log_lines_with(*r.sw, "in circle 0") == 1 && log_lines_with(*r.sw, "in circle 1") == 1 && log_lines_with(*r.sw, "on the surface of a lake") == 2 && log_lines_with(*r.sw, "m from the shore") == 2,
              "one log line for each ground: its circle, drawn point, shore point, ground point, water and distance to the shore");
        const uint64_t a = gs[0].actor, b = gs[1].actor;
        const size_t a_circle = gs[0].circle, b_circle = gs[1].circle;
        // each has its own chum flag and its own hooked count
        CHECK(r.sw->chum(a, 11.0) && !r.sw->chum(a, 12.0) && r.sw->chum(b, 13.0), "each ground is chummed on its own: one caller wins in each");
        const auto flag = [&](uint64_t actor) {
            const repl::Value* v = r.registry.find(actor)->actor.obj.state.get(spawns::fishing_ground_schema(), "bIsChummed");
            return v && v->get_if<bool>() && *v->get_if<bool>();
        };
        CHECK(flag(a) && flag(b), "both actors say bIsChummed 1");
        for (int i = 0; i < 5; ++i) r.sw->note_hook(a);
        CHECK(r.sw->find_ground(a)->hooked == 5 && r.sw->find_ground(b)->hooked == 0, "each ground counts its own hooked fish");
        CHECK(r.sw->ground_at(-2500, 0, 1000) != nullptr && r.sw->ground_at(2500, 0, 1000) != nullptr && r.sw->ground_at(-2500, 0, 1000) != r.sw->ground_at(2500, 0, 1000) && r.sw->ground_at(0, 9000, 1000) == nullptr,
              "ground_at finds the ground a player stands in, whichever it is");
        // one ends; the other stays as it was; the next comes 150 s later in the circle that holds none
        r.sw->tick(50.0);
        const uint64_t gen = r.sw->generation();
        r.sw->end_ground(a, sportfish::GroundEnd::RunOut);
        CHECK(r.sw->grounds().size() == 1 && r.sw->grounds()[0].actor == b && r.registry.find(a) == nullptr && r.registry.find(b) != nullptr && r.sw->find_ground(b)->chummed && flag(b),
              "one ground ends: the other stays, chummed as it was");
        CHECK(r.registry.count(world::ActorKind::FishingGround) == 1 && r.sw->generation() == gen + 1, "and its actor is gone from the registry");
        r.sw->tick(50.0 + 149.0);
        CHECK(r.sw->grounds().size() == 1, "none 149 s later");
        r.sw->tick(50.0 + 150.0);
        CHECK(r.sw->grounds().size() == 2 && r.sw->grounds()[0].actor == b, "a new ground 150 s later, beside the one that stayed");
        const sportfish::Ground fresh = r.sw->grounds().size() == 2 ? r.sw->grounds()[1] : sportfish::Ground{};
        CHECK(fresh.actor != a && fresh.actor != b && !fresh.chummed && fresh.hooked == 0 && fresh.circle == a_circle && fresh.circle != b_circle, "unchummed, in the circle that held none");
        // each ground's life is its own: the first-born ends at 3600 s after its birth, the newer one 3600 s after its own
        r.sw->tick(10.0 + 3599.9);
        CHECK(r.sw->grounds().size() == 2, "both are up at 3599.9 s of the first one's life");
        r.sw->tick(10.0 + 3600.0);
        CHECK(r.sw->grounds().size() == 1 && r.sw->grounds()[0].actor == fresh.actor && r.registry.find(b) == nullptr, "the first-born ends at 3600 s, the newer stands");
        r.sw->tick(10.0 + 3600.0 + 150.0);
        CHECK(r.sw->grounds().size() == 2 && r.sw->grounds()[0].actor == fresh.actor, "and is replaced 150 s later");
        r.sw->tick(50.0 + 150.0 + 3600.0);
        CHECK(r.sw->grounds().size() == 1 && r.sw->grounds()[0].actor != fresh.actor, "the newer ends 3600 s after its own birth");
    }
    {   // 200 hooked fish end one ground and not the other
        Rig r;
        r.make(path, Rig::area_of({{-2500, 0, 500}, {2500, 0, 500}}, 2));
        const uint64_t a = r.sw->grounds().at(0).actor, b = r.sw->grounds().at(1).actor;
        for (int i = 0; i < sportfish::kGroundMaxHooked; ++i) r.sw->note_hook(a);
        CHECK(r.sw->find_ground(a) == nullptr && r.sw->find_ground(b) != nullptr && r.sw->grounds().size() == 1 && r.sw->find_ground(b)->hooked == 0, "a ground that ran out of fish ends alone");
    }
    {   // a respawn takes a circle that holds no ground, whatever the draws
        Rig r;
        r.make(path, Rig::area_of({{-3000, 0, 500}, {0, 0, 500}, {3000, 0, 500}}, 2));
        bool two = true, apart = true;
        std::set<size_t> used;
        double t = 0;
        for (int i = 0; i < 60; ++i) {
            const auto& gs = r.sw->grounds();
            two = two && gs.size() == 2;
            if (gs.size() != 2) break;
            apart = apart && gs[0].circle != gs[1].circle;
            used.insert(gs[0].circle);
            used.insert(gs[1].circle);
            r.sw->end_ground(gs[0].actor, sportfish::GroundEnd::Expired);
            t += 150.0;
            r.sw->tick(t);
        }
        CHECK(two && apart, "60 times a ground ends and another comes 150 s later: two stand, never two in one circle");
        CHECK(used.size() == 3, "and the draws use every circle that is free");
    }
    {   // a circle with no water is skipped with a warning; a circle the data gives no room (a limit of 0) never takes a ground
        Rig r;
        auto area = Rig::area_of({{50000, 0, 3000}, {-2500, 0, 100}, {2500, 0, 100}}, 2);
        CHECK(r.make(path, area), "a world with a dry circle among three starts");
        CHECK(r.sw->grounds().size() == 2 && r.sw->grounds()[0].circle != 0 && r.sw->grounds()[1].circle != 0, "two grounds stand, in the two circles with water");
        CHECK(log_lines_with(*r.sw, "circle 0 of the fishing grounds' area has no point of water in it: it is skipped") == 1, "the dry circle is skipped with a warning");
        Rig q;
        auto limited = Rig::area_of({{-2500, 0, 100}, {2500, 0, 100}, {0, 0, 4000}}, 2);
        limited.circles[2].max_spawns = 0;
        q.make(path, limited);
        CHECK(q.sw->grounds().size() == 2 && q.sw->grounds()[0].circle != 2 && q.sw->grounds()[1].circle != 2, "a circle whose limit is 0 takes none, however large it is");
    }
    {   // more grounds wanted than circles: the ones that fit stand, and the warning says so
        Rig r;
        CHECK(r.make(path, Rig::area_of({{-2500, 0, 500}, {2500, 0, 500}}, 3)), "a world that wants three grounds in two circles starts");
        CHECK(r.sw->grounds().size() == 2 && log_lines_with(*r.sw, "no circle of the fishing grounds' area is free") == 1, "two stand and a warning says no circle is free");
    }
    {   // a start puts the grounds where the last start did
        Rig r1, r2;
        r1.make(path, Rig::area_of({{-3000, 0, 500}, {0, 0, 500}, {3000, 0, 500}}, 2));
        r2.make(path, Rig::area_of({{-3000, 0, 500}, {0, 0, 500}, {3000, 0, 500}}, 2));
        bool same = r1.sw->grounds().size() == 2 && r2.sw->grounds().size() == 2;
        for (size_t i = 0; same && i < 2; ++i) same = r1.sw->grounds()[i].circle == r2.sw->grounds()[i].circle && r1.sw->grounds()[i].x == r2.sw->grounds()[i].x && r1.sw->grounds()[i].y == r2.sw->grounds()[i].y;
        CHECK(same, "two starts on the same data put the grounds at the same points");
    }
}

// ---- the grounds at the edge of their lakes (A6) --------------------------------------------------------------------------------------------------------------

/// A lake 200 m square around the origin, surface at z = 1000 cm.
static const char* const kBigLake = "body\t0\tlake\tBigLake\t6064631029846245378\t0\t0\t1000\noutline\t0\t-10000,-10000\t10000,-10000\t10000,10000\t-10000,10000\n";
/// A narrow inlet 10.6 m wide (y from -530 to 530) running east from x = 0 to 6000 into a pool 100 m by 120 m: a ground drawn at the inlet's middle has dry land 20 m out from the inlet's side.
static const char* const kInletLake =
    "body\t0\tlake\tInlet\t6064631029846245378\t0\t0\t1000\noutline\t0\t0,-530\t6000,-530\t6000,-6000\t16000,-6000\t16000,6000\t6000,6000\t6000,530\t0,530\n";
/// A lake of swim volumes only: one box 100 m square around the origin, no outline to measure a shore from.
static const char* const kBoxLake = "body\t0\tlake\tBoxLake\t6064631029846245378\t0\t0\t1000\nbox\t0\t0\t0\t1000\t5000\t5000\t100\t0\n";

/// A6: the ground stands at the edge of the lake its drawn point is on, 20 m from the shore, so that a player on land at the shore is inside its capsule.
static void test_shore(const char* path) {
    std::printf("the fishing ground at the edge of its lake: 20 m from the shore\n");
    {   // a circle in the middle of a 200 m lake, 24 starts with other draws: G is 20 m (+-1 m) from the shore on water, along S->P, and a land point 5 m inland from S is inside the capsule
        int started = 0, drawn_in = 0, nearest = 0, edge = 0, wet = 0, along = 0, dry = 0, capsule = 0;
        for (int seed = 0; seed < 24; ++seed) {
            Rig r(kBigLake);
            sportfish::GroundArea area = Rig::area_of({{0, 0, 500}}, 1);
            area.guid = 9000 + seed;
            if (!r.make(path, area)) continue;
            const sportfish::Ground* g = only_ground(*r.sw);
            if (!g) continue;
            ++started;
            drawn_in += std::hypot(g->drawn_x, g->drawn_y) <= 500.0;
            const auto [sx, sy] = square_shore(10000.0, g->drawn_x, g->drawn_y);   // the lake's side nearest to the drawn point, worked out from the square
            nearest += g->shore && std::hypot(g->shore_x - sx, g->shore_y - sy) < 1e-6;
            edge += std::fabs(square_gap(10000.0, g->x, g->y) - 2000.0) <= 100.0 && std::fabs(g->shore_cm - 2000.0) <= 100.0;
            wet += r.water.at(g->x, g->y).has_value() && g->z == 1000.0;
            const double dx = g->drawn_x - sx, dy = g->drawn_y - sy, d = std::hypot(dx, dy);
            along += std::hypot(g->x - (sx + dx / d * 2000.0), g->y - (sy + dy / d * 2000.0)) < 1e-6;   // G = S + 2000 cm along S->P
            const double lx = sx - dx / d * 500.0, ly = sy - dy / d * 500.0;                              // S moved 500 cm away from P: inland
            dry += !r.water.at(lx, ly).has_value();
            capsule += sportfish::SportWorld::contains(*g, lx, ly, g->z) && std::hypot(lx - g->x, ly - g->y) <= 4000.0;
        }
        CHECK(started == 24, "24 worlds on a 200 m lake each place their ground");
        CHECK(drawn_in == 24, "each drawn point is inside its 500 cm circle in the middle of the lake");
        CHECK(nearest == 24, "the shore point S is the lake's outline point nearest to the drawn point (worked out from the square)");
        CHECK(edge == 24 && wet == 24, "each ground stands 2000 cm (+-100) from the shore, on the water, at the water's surface");
        CHECK(along == 24, "at S + 2000 cm along S->P");
        CHECK(dry == 24 && capsule == 24, "the land point 500 cm inland from S is dry land and within 4000 cm of the ground: a player there is inside it");
        // the same rule at a respawn
        Rig r(kBigLake);
        sportfish::GroundArea area = Rig::area_of({{0, 0, 500}}, 1);
        const bool up = r.make(path, area, 0.0);
        double t = 0;
        int again = 0, ok = 0;
        for (int i = 0; up && i < 12 && r.sw->grounds().size() == 1; ++i) {
            r.sw->end_ground(r.sw->grounds()[0].actor, sportfish::GroundEnd::Expired);
            t += 150.0;
            r.sw->tick(t);
            const sportfish::Ground* g = only_ground(*r.sw);
            if (!g) break;
            ++again;
            ok += std::hypot(g->drawn_x, g->drawn_y) <= 500.0 && std::fabs(square_gap(10000.0, g->x, g->y) - 2000.0) <= 100.0 && g->shore && r.water.at(g->x, g->y).has_value();
        }
        CHECK(again == 12 && ok == 12, "12 respawns in a row: each new ground's drawn point is in the circle and the ground stands 20 m from the shore");
    }
    {   // the ground's spot is dry land (a narrow inlet): it steps from there toward the drawn point, 100 cm at a time, to the first water
        Rig r(kInletLake);
        CHECK(!r.water.at(2000, -1470).has_value() && r.water.at(2000, 100).has_value(), "the inlet: the spot 20 m out from its side is dry, the drawn point's water");
        CHECK(r.make(path, Rig::area_of({{2000, 100, 1}}, 1)), "a world whose circle is in the inlet starts");
        const sportfish::Ground* g = only_ground(*r.sw);
        CHECK(g != nullptr, "its ground is placed");
        if (g) {
            CHECK(std::fabs(g->drawn_x - 2000) <= 1.0 && std::fabs(g->drawn_y - 100) <= 1.0 && g->shore && std::fabs(g->shore_x - g->drawn_x) < 1e-6 && std::fabs(g->shore_y - 530) < 1e-9,
                  "the shore point is the inlet's near side, straight over the drawn point");
            CHECK(r.water.at(g->x, g->y).has_value() && g->z == 1000.0 && std::fabs(g->x - 2000) <= 2.0 && std::fabs(g->y - (-470)) <= 2.0, "the ground steps back from (2000, -1470) to the first water point: (2000, -470)");
            CHECK(!r.water.at(g->x, g->y - 100.0).has_value() && g->y <= g->drawn_y, "the step before it is dry, and it did not go past the drawn point");
            CHECK(std::fabs(g->shore_cm - 1000.0) <= 2.0, "it is 1000 cm from the shore point: what the walk back left of the 2000");
            const double lx = g->shore_x, ly = g->shore_y + 500.0;   // S moved 500 cm inland (away from the drawn point)
            CHECK(!r.water.at(lx, ly).has_value() && sportfish::SportWorld::contains(*g, lx, ly, g->z), "the land point 500 cm inland from S is dry and inside the capsule");
        }
    }
    {   // a lake of swim volumes only keeps the drawn point, and the log warns
        Rig r(kBoxLake);
        CHECK(r.make(path, Rig::area_of({{0, 0, 500}}, 1)), "a world on a lake with no outline starts");
        const sportfish::Ground* g = only_ground(*r.sw);
        CHECK(g != nullptr && !g->shore && g->x == g->drawn_x && g->y == g->drawn_y && g->z == 1000.0 && g->shore_cm == 0.0 && std::hypot(g->x, g->y) <= 500.0 && r.water.at(g->x, g->y).has_value(),
              "the ground keeps the drawn point (inside the circle, on water at the surface) and records no shore");
        CHECK(log_lines_with(*r.sw, "has no outline") == 1 && log_lines_with(*r.sw, "no shore point") == 1 && log_lines_with(*r.sw, "m from the shore") == 0, "the log warns that the lake has no outline, once, and the ground's line names no shore");
    }
}

// ---- the grounds on real water (A7) -------------------------------------------------------------------------------------------------------------------------------

/// The terrain under the 200 m square lake (kBigLake, surface z 1000): `depth(inside)` cm under the surface at a point `inside` cm in from the nearest side of the lake's outline (negative: over it, a bank).  Along the
/// walk from the shore point S toward the drawn point P that nearest side never changes, so `inside` is the distance walked from S.
static sportfish::TerrainHeight bank_of(std::function<double(double)> depth) {
    return [depth](double x, double y, double* z) {
        const double inside = std::min(10000.0 - std::fabs(x), 10000.0 - std::fabs(y));
        *z = 1000.0 - depth(inside);
        return true;
    };
}

/// A7: the ground stands on the water the terrain says is water.  From the shore point S it walks along S->P to the first point whose terrain is 100 cm or more under the surface (W, the real waterline) and the ground
/// stands 1500 cm further on, never past P, on the surface.  No terrain height known: A6's place and a warning.
static void test_waterline(const char* path) {
    std::printf("the fishing ground on the real water: the waterline W, then 15 m further out\n");
    {   // a bank that runs into the lake: over the surface up to 1950 cm in, 100 cm under it at 2950 cm: W is 3000 cm from S (the walk goes in steps of 100 cm), the ground 4500 cm
        int started = 0, found = 0, w_at = 0, g_at = 0, level = 0, deep = 0, land = 0, along = 0, log_one = 0;
        for (int seed = 0; seed < 3; ++seed) {
            Rig r(kBigLake);
            sportfish::GroundArea area = Rig::area_of({{0, 0, 500}}, 1);
            area.guid = 9000 + seed;
            if (!r.make(path, area, 0.0, bank_of([](double inside) { return inside / 10.0 - 195.0; }))) continue;
            const sportfish::Ground* g = only_ground(*r.sw);
            if (!g) continue;
            ++started;
            found += g->waterline && g->shore;
            const auto [sx, sy] = square_shore(10000.0, g->drawn_x, g->drawn_y);
            const double dx = g->drawn_x - sx, dy = g->drawn_y - sy, d = std::hypot(dx, dy);
            w_at += std::fabs(std::hypot(g->waterline_x - sx, g->waterline_y - sy) - 3000.0) < 1.0 && std::fabs(g->waterline_cm - 3000.0) < 1.0;
            g_at += std::fabs(std::hypot(g->x - sx, g->y - sy) - 4500.0) < 1.0 && std::fabs(g->shore_cm - 4500.0) < 1.0;
            along += std::hypot(g->x - (sx + dx / d * 4500.0), g->y - (sy + dy / d * 4500.0)) < 1e-6 && std::hypot(g->waterline_x - (sx + dx / d * 3000.0), g->waterline_y - (sy + dy / d * 3000.0)) < 1e-6;
            level += r.water.at(g->x, g->y).has_value() && g->z == 1000.0;
            deep += g->depth_known && std::fabs(g->depth_cm - (4500.0 / 10.0 - 195.0)) < 1.0 && std::fabs(g->waterline_depth - (3000.0 / 10.0 - 195.0)) < 1.0;
            // real land inside the capsule: 1000 cm in from the lake's side the terrain is 95 cm over the surface (a player stands there), 3500 cm from G
            const double lx = sx + dx / d * 1000.0, ly = sy + dy / d * 1000.0;
            double tz = 0;
            const sportfish::TerrainHeight terrain = bank_of([](double inside) { return inside / 10.0 - 195.0; });
            land += terrain(lx, ly, &tz) && tz > 1000.0 && sportfish::SportWorld::contains(*g, lx, ly, tz) && std::hypot(lx - g->x, ly - g->y) <= 4000.0;
            log_one += log_lines_with(*r.sw, "the water's real edge W") == 1 && log_lines_with(*r.sw, "m from the shore") == 1;
        }
        CHECK(started == 3, "3 worlds on a 200 m lake with a bank each place their ground");
        CHECK(found == 3, "each found the real waterline W (the terrain gets 100 cm under the surface somewhere between S and P)");
        CHECK(w_at == 3, "W is the first step of 100 cm from S whose terrain is 100 cm or more under the surface: 3000 cm from S (the terrain at 2900 is 95 cm under)");
        CHECK(g_at == 3 && along == 3, "the ground is W + 1500 cm along S->P: 4500 cm from S");
        CHECK(level == 3, "on the water, at the water's surface (z 1000)");
        CHECK(deep == 3, "the ground records the terrain's depth at W (105 cm) and at itself (255 cm)");
        CHECK(land == 3, "the bank's land 1000 cm in from the side (95 cm over the surface) is inside the capsule: a player there is inside the ground");
        CHECK(log_one == 3, "the log line of each ground names W and the ground's distance to the shore, once");
    }
    {   // the ground never stands past P: a steep bank, P 1000 cm from the side: W is 300 cm in, W + 1500 would be past P, so the ground stands at P
        Rig r(kBigLake);
        CHECK(r.make(path, Rig::area_of({{-9000, 0, 100}}, 1), 0.0, bank_of([](double inside) { return inside - 150.0; })), "a world whose circle is 90 m out from the middle of the lake and 100 m from its side starts");
        const sportfish::Ground* g = only_ground(*r.sw);
        CHECK(g != nullptr, "its ground is placed");
        if (g) {
            const double sp = std::hypot(g->drawn_x - g->shore_x, g->drawn_y - g->shore_y);
            CHECK(g->waterline && std::fabs(g->waterline_cm - 300.0) < 1.0 && sp < 1300.0, "W is 300 cm from S, and P is nearer to S than W + 1500 cm");
            CHECK(std::hypot(g->x - g->drawn_x, g->y - g->drawn_y) < 1e-6 && std::fabs(g->shore_cm - sp) < 1e-6, "the ground stands at P and not past it");
            CHECK(r.water.at(g->x, g->y).has_value() && g->z == 1000.0 && g->depth_known && std::fabs(g->depth_cm - (sp - 150.0)) < 1.0, "on the water, with the terrain's depth there recorded");
        }
    }
    {   // no terrain height at all (a world with no ground file): A6's place and a warning that says so, once for the ground
        for (const bool empty : {false}) {   // (a world with no terrain at all, the empty function, is the session tests' world: its log is checked there)
            Rig r(kBigLake);
            sportfish::TerrainHeight none;
            if (!empty) none = [](double, double, double*) { return false; };   // a function that knows no point
            CHECK(r.make(path, Rig::area_of({{0, 0, 500}}, 1), 0.0, none), empty ? "a world with no terrain starts" : "a world whose terrain knows no point starts");
            const sportfish::Ground* g = only_ground(*r.sw);
            CHECK(g != nullptr && !g->waterline && !g->depth_known && std::fabs(g->shore_cm - 2000.0) <= 100.0 && std::fabs(square_gap(10000.0, g->x, g->y) - 2000.0) <= 100.0,
                  "the ground stands where A6 puts it: 20 m from the lake's shore");
            CHECK(log_lines_with(*r.sw, "no terrain height") == 1, "the log warns once that no terrain height is known there");
        }
    }
    {   // the terrain is known but never gets 100 cm under the surface between S and P: A6's place and a warning
        Rig r(kBigLake);
        CHECK(r.make(path, Rig::area_of({{0, 0, 500}}, 1), 0.0, bank_of([](double) { return 60.0; })), "a world whose lake is 60 cm deep everywhere starts");
        const sportfish::Ground* g = only_ground(*r.sw);
        CHECK(g != nullptr && !g->waterline && std::fabs(g->shore_cm - 2000.0) <= 100.0 && r.water.at(g->x, g->y).has_value(), "the ground stands where A6 puts it");
        CHECK(log_lines_with(*r.sw, "is never 100 cm under the surface") == 1, "and the log warns that the terrain never gets 100 cm under the surface");
    }
    {   // the ground's own terrain is shallower than 100 cm (a shoal at 4500 cm): it stands where the rule says and the log says how little water it has
        Rig r(kBigLake);
        CHECK(r.make(path, Rig::area_of({{0, 0, 500}}, 1), 0.0, bank_of([](double inside) { return inside < 3500.0 ? inside / 10.0 - 195.0 : 40.0; })), "a world with a shoal beyond the waterline starts");
        const sportfish::Ground* g = only_ground(*r.sw);
        CHECK(g && g->waterline && std::fabs(g->waterline_cm - 3000.0) < 1.0 && std::fabs(g->shore_cm - 4500.0) < 1.0 && g->depth_known && std::fabs(g->depth_cm - 40.0) < 1.0, "W is 3000 cm from S, the ground 4500 cm, and the terrain there 40 cm under the surface");
        CHECK(log_lines_with(*r.sw, "is less than 100 cm under the surface") == 1, "the log warns that the terrain at the ground is less than 100 cm under the surface");
    }
    {   // a respawn follows the same rule
        Rig r(kBigLake);
        const bool up = r.make(path, Rig::area_of({{0, 0, 500}}, 1), 0.0, bank_of([](double inside) { return inside / 10.0 - 195.0; }));
        double t = 0;
        int again = 0, ok = 0;
        for (int i = 0; up && i < 12 && r.sw->grounds().size() == 1; ++i) {
            r.sw->end_ground(r.sw->grounds()[0].actor, sportfish::GroundEnd::Expired);
            t += 150.0;
            r.sw->tick(t);
            const sportfish::Ground* g = only_ground(*r.sw);
            if (!g) break;
            ++again;
            ok += g->waterline && std::fabs(g->waterline_cm - 3000.0) < 1.0 && std::fabs(g->shore_cm - 4500.0) < 1.0 && std::hypot(g->drawn_x, g->drawn_y) <= 500.0 && r.water.at(g->x, g->y).has_value();
        }
        CHECK(again == 12 && ok == 12, "12 respawns in a row: each new ground stands 4500 cm from S, W + 1500 cm");
    }
}

// ---- the chum's ability (A4) ----------------------------------------------------------------------------------------------------------------------------------

static svc::InventoryItem bag_item(svc::ItemContainer container, int slot, int64_t record, unsigned n, int quantity = 1) {
    svc::InventoryItem it;
    it.container = container;
    it.slot = slot;
    it.item_record_id = record;
    char guid[33];
    std::snprintf(guid, sizeof guid, "%08x%08x%08x%08x", 0xC1000000u + n, 0x1000u + n, 0x2000u + n, n + 1);
    it.instance_guid = guid;
    it.quantity = quantity;
    it.quality = 1;
    it.durability = 11;
    it.created_at_ms = 1'771'299'474'000ll;
    return it;
}

/// Both chum items carry no item tag: the client loads an item's use ability only when it is in ReplicatedRecordsToLoad, so the carried abilities must list Economy_SportFishingChum for them
/// (ContentDb::consumable_ability, which also gates which item uses the server runs, stays as it is).
static void test_chum_ability(const char* path) {
    std::printf("the chum's ability is listed for the client while a chum is carried\n");
    std::string error;
    auto db = content::ContentDb::open(path, error);
    CHECK(db.has_value(), "content.db opens");
    if (!db) return;
    constexpr int64_t kChumFresh = 6064634636742240729ll, kChumSalt = 6064634448704634881ll, kLureStarter = 6064634330875297891ll;
    namespace bs = aoc::worldd::bootstrap;
    using aoc::worldd::items::Inventory;
    const auto carried = [&](std::vector<svc::InventoryItem> list) {
        std::string e;
        auto inv = Inventory::from_items(list, e);
        return inv ? bs::carried_item_abilities(nullptr, *inv, &*db) : std::vector<int64_t>{-1};
    };
    const std::vector<int64_t> chum{sportfish::kGuidSportChum};
    CHECK(carried({bag_item(svc::ItemContainer::Backpack, 3, kChumFresh, 1, 7)}) == chum, "a Freshwater Chum in the bag lists Economy_SportFishingChum");
    CHECK(carried({bag_item(svc::ItemContainer::Backpack, 4, kChumSalt, 2, 20)}) == chum, "a Saltwater Chum in the bag lists it too");
    CHECK(carried({bag_item(svc::ItemContainer::Backpack, 3, kChumFresh, 3), bag_item(svc::ItemContainer::Backpack, 5, kChumSalt, 4), bag_item(svc::ItemContainer::Backpack, 6, kChumFresh, 5)}) == chum,
          "both kinds and two stacks: the ability once");
    CHECK(carried({bag_item(svc::ItemContainer::Backpack, 3, kLureStarter, 6, 5)}).empty(), "a lure (no use ability) lists nothing");
    CHECK(carried({}).empty(), "no chum carried: nothing is added");
    // the gate of the server's own item casts is not widened: the chum is thrown by sport fishing's ability (session/player_sport.cpp), not by the generic consumable path
    std::string e;
    CHECK(db->consumable_ability(kChumFresh, e) == 0 && db->consumable_ability(kChumSalt, e) == 0, "ContentDb::consumable_ability still answers 0 for the chum (not widened)");
}

// ---- the grounds in the data's population area (A5) ---------------------------------------------------------------------------------------------------------

/// What the data says, read by main's own population loader (not the sport fishing one): the placement of the Riverlands' ground set under the world spawn Sport_Fishing_Fresh_Water and
/// the circles of the set's population area.
struct Oracle {
    double                              px = 0, py = 0, pz = 0;     // the placement
    std::vector<content::NpcAreaCircle> circles;                    // relative to it, in the data's order
    int                                 min_spawns = 0, max_spawns = 0;
    int64_t                             area = 0;
    double cx(size_t i) const { return px + circles[i].x; }
    double cy(size_t i) const { return py + circles[i].y; }
    double cz(size_t i) const { return pz + circles[i].z; }
};

static std::optional<Oracle> oracle_of(const char* path) {
    std::string error;
    auto db = content::ContentDb::open(path, error);
    auto pop = db ? db->population_data(error) : std::nullopt;
    if (!pop) {
        std::printf("  [FAIL] main's population loader does not read: %s\n", error.c_str());
        return std::nullopt;
    }
    int64_t spawn = 0, set = 0;
    for (const auto& [guid, ws] : pop->world_spawns) {
        if (ws.name == "Sport_Fishing_Fresh_Water") spawn = guid;
    }
    for (const auto& [guid, s] : pop->sets) {
        if (s.name == "Sport_Fishing_Fresh_Water_Riverlands") set = guid;
    }
    Oracle o;
    bool found = false;
    for (const content::NpcPlacement& p : pop->placements) {
        if (p.spawn != spawn || p.set != set) continue;
        o.px = p.x;
        o.py = p.y;
        o.pz = p.z;
        found = true;
    }
    const auto area = pop->areas.find(pop->sets.at(set).area);
    if (!found || area == pop->areas.end()) {
        std::printf("  [FAIL] the data holds no placement or area of the Riverlands' ground set\n");
        return std::nullopt;
    }
    o.circles = area->second.circles;
    o.min_spawns = area->second.min_spawns;
    o.max_spawns = area->second.max_spawns;
    o.area = area->second.guid;
    return o;
}

/// A world's own state for a start on the real data (no test lake: the real water map answers).
struct RealRig {
    world::ActorRegistry                   registry;
    aoc::protocol::ServerGuidAllocator     guids{60, 0x6ee87ee4u};
    std::unique_ptr<sportfish::SportWorld> sw;
    std::string                            error;
};

/// The outline of a body of the water file, read from the file's own `outline` row and not through the water map: `body` is the body's number (its place among the `body` rows).  Empty when the body has none.
static std::vector<std::pair<double, double>> file_outline(const char* path, size_t body) {
    std::vector<std::pair<double, double>> out;
    std::ifstream f(path, std::ios::binary);
    std::vector<long long> ids;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::vector<std::string> p;
        for (size_t at = 0;;) {
            const size_t tab = line.find('\t', at);
            p.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
            if (tab == std::string::npos) break;
            at = tab + 1;
        }
        if (p.size() >= 2 && p[0] == "body") ids.push_back(std::atoll(p[1].c_str()));
        if (p.size() >= 5 && p[0] == "outline" && body < ids.size() && std::atoll(p[1].c_str()) == ids[body]) {
            for (size_t i = 2; i < p.size(); ++i) {
                const size_t comma = p[i].find(',');
                out.emplace_back(std::atof(p[i].substr(0, comma).c_str()), std::atof(p[i].substr(comma + 1).c_str()));
            }
        }
    }
    return out;
}

struct OutlineHit {
    double x = 0, y = 0, distance = 1e300;
};

/// The point of a closed polygon nearest to (x, y), over its sides (the projection of the point on each side, clamped to it): the test's own version of the water map's query.
static OutlineHit outline_nearest(const std::vector<std::pair<double, double>>& poly, double x, double y) {
    OutlineHit best;
    for (size_t i = 0; i < poly.size(); ++i) {
        const auto [ax, ay] = poly[i];
        const auto [bx, by] = poly[(i + 1) % poly.size()];
        const double dx = bx - ax, dy = by - ay, len2 = dx * dx + dy * dy;
        double t = len2 > 0 ? ((x - ax) * dx + (y - ay) * dy) / len2 : 0.0;
        t = t < 0 ? 0 : (t > 1 ? 1 : t);
        const double qx = ax + dx * t, qy = ay + dy * t, d = std::hypot(qx - x, qy - y);
        if (d < best.distance) best = {qx, qy, d};
    }
    return best;
}

/// The landscape's heights of the real area, as worldd loads them (dist/content/area_nav.bin next to content.db, or AOC_AREA_NAV): the resident heightfield nav::AreaNav::terrain_height answers from.
static std::unique_ptr<nav::AreaNav> load_real_terrain(const char* content_db_path) {
    const char* env = std::getenv("AOC_AREA_NAV");
    const std::string nav_path = env && *env ? std::string(env) : (fs::path(content_db_path).parent_path() / "area_nav.bin").string();
    std::string error;
    auto nav = nav::AreaNav::load(nav_path, &error);
    if (!nav) std::printf("  [FAIL] the real terrain does not load (%s): %s\n", nav_path.c_str(), error.c_str());
    return nav;
}

/// A7, measured by the test itself: the first point from `s` toward `p` (steps of 100 cm, the end included) whose terrain is `deep` cm or more under `surface`; nullopt when there is none.
static std::optional<double> walk_to_deep(const nav::AreaNav& nav, double sx, double sy, double px, double py, double surface, double deep) {
    const double run = std::hypot(px - sx, py - sy);
    const double ux = (px - sx) / run, uy = (py - sy) / run;
    for (double walked = 0;; walked += sportfish::kShoreStepCm) {
        const double at = std::min(walked, run);
        double z = 0;
        if (!nav.terrain_height(sx + ux * at, sy + uy * at, &z)) return std::nullopt;
        if (surface - z >= deep) return at;
        if (at >= run) return std::nullopt;
    }
}

/// How far over the surface the terrain must be for a player to stand on it dry (the owner walks to the point the test prints).
static constexpr double kDryOverCm = 30.0;

/// Real land inside a ground's capsule as near to `(wx, wy)` as it can be: a point within 4000 cm of the ground whose terrain is over the surface (by `over` cm) and inside the capsule, found on a grid of 50 cm.
struct StandHere {
    bool   found = false;
    double x = 0, y = 0, z = 0;   // the point and its terrain height
};
static StandHere stand_here(const nav::AreaNav& nav, const sportfish::Ground& g, double wx, double wy, double over) {
    StandHere best;
    double best_d = 1e300;
    for (double dx = -sportfish::kGroundRadiusCm; dx <= sportfish::kGroundRadiusCm; dx += 50.0) {
        for (double dy = -sportfish::kGroundRadiusCm; dy <= sportfish::kGroundRadiusCm; dy += 50.0) {
            if (std::hypot(dx, dy) > sportfish::kGroundRadiusCm) continue;
            const double x = g.x + dx, y = g.y + dy;
            double z = 0;
            if (!nav.terrain_height(x, y, &z) || !(z > g.z + over) || !sportfish::SportWorld::contains(g, x, y, z)) continue;
            const double d = std::hypot(x - wx, y - wy);
            if (d < best_d) {
                best_d = d;
                best = {true, x, y, z};
            }
        }
    }
    return best;
}

/// The real data and the real water map, as worldd starts them: where do the grounds stand?
static void test_real_grounds(const char* path) {
    std::printf("the grounds on the real data, the real water map and the real terrain\n");
    const auto o = oracle_of(path);
    CHECK(o.has_value(), "the data's placement and population area are read by main's own loader");
    if (!o) return;
    CHECK(o->circles.size() == 7 && o->min_spawns == 2 && o->max_spawns == 2 && std::fabs(o->px - (-529173.35)) < 1.0 && std::fabs(o->py - 478319.23) < 1.0 && std::fabs(o->pz - 8188.2) < 1.0,
          "the area: 2 grounds in 7 circles under the placement (-529173.3, 478319.2, 8188.2)");
    // the centres of circles 2 and 3 (counted from 0): the placement plus the circle
    CHECK(o->circles.size() == 7 && std::fabs(o->cx(2) - (-858228.4)) < 5.0 && std::fabs(o->cy(2) - 407295.5) < 5.0 && std::fabs(o->cz(2) - 10504.2) < 5.0 && std::fabs(o->cx(3) - (-807308.4)) < 5.0 &&
              std::fabs(o->cy(3) - 370375.5) < 5.0 && std::fabs(o->cz(3) - 10504.2) < 5.0,
          "circle 2 stands at (-858228, 407295, 10504) and circle 3 at (-807308, 370375, 10504): the placement plus the circle");
    // what sport fishing's own reading of content.db holds is the same
    std::string error;
    const auto d = sportfish::Data::load(path, error);
    bool same = d.has_value() && d->ground.area.circles.size() == o->circles.size() && d->ground.area.guid == o->area;
    for (size_t i = 0; same && i < o->circles.size(); ++i) {
        const sportfish::AreaCircle& c = d->ground.area.circles[i];
        same = c.ord == static_cast<int>(i) && std::fabs(d->ground.area.centre_x(i) - o->cx(i)) < 1e-6 && std::fabs(d->ground.area.centre_y(i) - o->cy(i)) < 1e-6 && std::fabs(d->ground.area.centre_z(i) - o->cz(i)) < 1e-6 &&
               c.extent == o->circles[i].extent && c.weight == o->circles[i].weight && c.max_spawns == o->circles[i].max_spawns;
    }
    CHECK(same && d->ground.area.min_spawns == 2 && d->ground.area.max_spawns == 2, "sport fishing reads the same circles, centres, extents, weights and limits");
    fishing::WaterMap water;
    CHECK(fs::exists(FISH_WATER_PATH) && water.load(FISH_WATER_PATH, error), "the real water map loads");
    const std::unique_ptr<nav::AreaNav> terrain_nav = load_real_terrain(path);
    CHECK(terrain_nav != nullptr && terrain_nav->terrain_grids() > 100, "the real terrain loads (the landscape's heightfield: the grids of dist/content/area_nav.bin)");
    if (!terrain_nav) return;
    const nav::AreaNav& nav = *terrain_nav;
    const sportfish::TerrainHeight terrain = [&nav](double x, double y, double* z) { return nav.terrain_height(x, y, z) && std::isfinite(*z); };

    // as worldd starts them
    const auto start = [&](RealRig& r) {
        r.sw = sportfish::SportWorld::make(path, water, r.registry, [&r] { return r.guids.next(); }, 60, 0.0, r.error, std::nullopt, terrain, &g_data);
        return r.sw != nullptr;
    };
    RealRig first;
    CHECK(start(first), "the sport world starts on the real data, the real water map and the real terrain");
    if (!first.sw) {
        std::printf("  (%s)\n", first.error.c_str());
        return;
    }
    const auto& grounds = first.sw->grounds();
    CHECK(first.sw->wanted() == 2 && grounds.size() == 2 && first.registry.count(world::ActorKind::FishingGround) == 2, "two grounds stand at once");
    if (grounds.size() != 2) return;
    CHECK(grounds[0].circle != grounds[1].circle, "in two different circles");
    bool inside = true, wet = true, level = true, kind = true, same_lake = true, shore_same = true, w_same = true, g_same = true, deep = true, depth_logged = true, land = true;
    for (const sportfish::Ground& g : grounds) {
        const double from = std::hypot(g.drawn_x - o->cx(g.circle), g.drawn_y - o->cy(g.circle));
        inside = inside && from <= o->circles[g.circle].extent + 1e-6 && std::fabs(std::hypot(g.x - o->cx(g.circle), g.y - o->cy(g.circle)) - g.from_centre) < 1e-6 && g.circle_ord == static_cast<int>(g.circle);
        const auto hit = water.at(g.x, g.y);
        wet = wet && hit.has_value() && hit->surface_z == g.z;
        level = level && std::fabs(g.z - o->cz(g.circle)) < 100.0;
        kind = kind && hit.has_value() && hit->river == g.river;
        // measured from the file's own outline row (not from the water map's query): the drawn point's lake, the shore point S, and the real waterline W the test walks to by itself
        const auto drawn_hit = water.at(g.drawn_x, g.drawn_y);
        same_lake = same_lake && drawn_hit.has_value() && hit.has_value() && drawn_hit->body == g.body && hit->body == g.body && !g.river;
        const std::vector<std::pair<double, double>> outline = file_outline(FISH_WATER_PATH, g.body);
        const OutlineHit s_of_p = outline_nearest(outline, g.drawn_x, g.drawn_y);   // S: the outline's point nearest to the drawn point
        shore_same = shore_same && !outline.empty() && g.shore && std::hypot(s_of_p.x - g.shore_x, s_of_p.y - g.shore_y) < 1e-3;
        const double sp = std::hypot(g.drawn_x - s_of_p.x, g.drawn_y - s_of_p.y);
        const double ux = (g.drawn_x - s_of_p.x) / sp, uy = (g.drawn_y - s_of_p.y) / sp;
        const std::optional<double> w_walked = walk_to_deep(nav, s_of_p.x, s_of_p.y, g.drawn_x, g.drawn_y, g.z, sportfish::kWaterDeepCm);
        const double wx = w_walked ? s_of_p.x + ux * *w_walked : 0.0, wy = w_walked ? s_of_p.y + uy * *w_walked : 0.0;
        w_same = w_same && w_walked.has_value() && g.waterline && std::hypot(g.waterline_x - wx, g.waterline_y - wy) < 1e-3 && std::fabs(g.waterline_cm - *w_walked) < 1e-3;
        const double g_walked = w_walked ? std::min(*w_walked + sportfish::kWaterlineStandCm, sp) : 0.0;
        g_same = g_same && w_walked.has_value() && std::hypot(g.x - (s_of_p.x + ux * g_walked), g.y - (s_of_p.y + uy * g_walked)) < 1e-3 && std::fabs(g.shore_cm - g_walked) < 1e-3;
        double tw = 0, tg = 0;
        const bool known = nav.terrain_height(wx, wy, &tw) && nav.terrain_height(g.x, g.y, &tg);
        deep = deep && known && g.z - tg >= sportfish::kWaterDeepCm && g.z - tw >= sportfish::kWaterDeepCm;
        depth_logged = depth_logged && g.depth_known && std::fabs(g.depth_cm - (g.z - tg)) < 1e-3 && std::fabs(g.waterline_depth - (g.z - tw)) < 1e-3;
        const StandHere stand = stand_here(nav, g, wx, wy, kDryOverCm);
        land = land && stand.found;
        std::printf("  PLACED ground %llu: circle %d of 0..6 (centre %.0f, %.0f, %.0f, radius %.0f m), lake body %zu '%s' (%s), the water's surface z %.1f\n", static_cast<unsigned long long>(g.actor), g.circle_ord,
                    o->cx(g.circle), o->cy(g.circle), o->cz(g.circle), o->circles[g.circle].extent / 100.0, g.body, water.info(g.body).actor.c_str(), g.river ? "a river" : "a lake", g.z);
        std::printf("      drawn point P (%.1f, %.1f), %.1f m from the circle's centre; shore point S (%.1f, %.1f), S->P %.1f m\n", g.drawn_x, g.drawn_y, from / 100.0, s_of_p.x, s_of_p.y, sp / 100.0);
        std::printf("      real waterline W (%.1f, %.1f), %.1f m from S, the terrain there %.1f cm under the surface; ground G (%.1f, %.1f, %.1f), %.1f m from S (W + %.1f m), the terrain there %.1f cm under the surface\n", wx, wy,
                    w_walked ? *w_walked / 100.0 : -1.0, g.z - tw, g.x, g.y, g.z, g.shore_cm / 100.0, (g.shore_cm - (w_walked ? *w_walked : 0.0)) / 100.0, g.z - tg);
        if (stand.found) {
            std::printf("      STAND HERE: land (%.1f, %.1f), terrain z %.1f (%.1f cm over the surface; the pawn's centre %.1f), %.1f m from W and %.1f m from G (the capsule's radius is 40 m)\n", stand.x, stand.y, stand.z,
                        stand.z - g.z, stand.z + 98.0, std::hypot(stand.x - wx, stand.y - wy) / 100.0, std::hypot(stand.x - g.x, stand.y - g.y) / 100.0);
        } else {
            std::printf("      STAND HERE: no land of the terrain inside the capsule\n");
        }
    }
    CHECK(inside, "each ground's drawn point is inside its circle by the placement-plus-circle rule, and its recorded distance from the circle's centre is the ground's real one");
    CHECK(wet, "each ground answers as water in the real water map, and the ground stands at that water's surface");
    CHECK(level && kind, "the surface is within 1 m of the circle centre's height (the placement's z plus the circle's), and the water kind is the map's");
    CHECK(same_lake, "the drawn point and the ground are on the same lake body (the ground keeps the lake the data picked)");
    CHECK(shore_same, "the shore point S the ground records is the file's own outline point nearest to the drawn point");
    CHECK(w_same, "the real waterline W each ground records is the first point from S toward P (steps of 100 cm) whose terrain is 100 cm or more under the surface, as the test walks it by itself");
    CHECK(g_same, "each ground stands 1500 cm past W along S->P (never past P)");
    CHECK(deep, "both grounds stand over terrain 100 cm or more under the water's surface (and so does W)");
    CHECK(depth_logged, "the depth the ground records at itself and at W is the terrain's own");
    CHECK(land, "real land (terrain over the surface) lies inside each ground's capsule, within 4000 cm of it: a player can stand on it and be in the ground");
    CHECK(first.sw->placement_log().size() >= 3, "the log has the area's line and one line for each ground");
    // a second start (a restart of worldd) puts them at the same points
    RealRig second;
    CHECK(start(second) && second.sw->grounds().size() == 2, "a second start");
    bool restart = second.sw && second.sw->grounds().size() == 2;
    for (size_t i = 0; restart && i < 2; ++i) restart = second.sw->grounds()[i].circle == grounds[i].circle && second.sw->grounds()[i].x == grounds[i].x && second.sw->grounds()[i].y == grounds[i].y;
    CHECK(restart, "puts the grounds at the same circles and points as the first");

    // every circle at once (7 grounds, one to a circle: the area's own limit lets a circle hold one): each ground's drawn point is inside its circle's 3000 cm around its centre, the ground is on the circle's own
    // lake at its surface, over terrain UNDER the surface, with land inside its capsule near W -- what a respawn into any circle gets.  W is 100 cm deep by the rule, but the ground stands 1500 cm past it and a lake
    // bed can rise again there (a draw in circle 6 leaves 71 cm at the worst): a ground over less than 100 cm of water is warned of in the log, and the log's warnings are exactly those grounds
    if (d) {
        sportfish::GroundArea every = d->ground.area;
        every.min_spawns = every.max_spawns = static_cast<int>(every.circles.size());
        RealRig all;
        all.sw = sportfish::SportWorld::make(path, water, all.registry, [&all] { return all.guids.next(); }, 60, 0.0, all.error, std::move(every), terrain, &g_data);
        CHECK(all.sw && all.sw->grounds().size() == o->circles.size(), "a world that keeps a ground in every one of the 7 circles starts with all 7");
        if (all.sw) {
            size_t shoal = 0;
            for (const sportfish::Ground& g : all.sw->grounds()) {
                const size_t ord = static_cast<size_t>(g.circle_ord);
                double tz = 0;
                const bool known = nav.terrain_height(g.x, g.y, &tz);
                const StandHere stand = g.waterline ? stand_here(nav, g, g.waterline_x, g.waterline_y, kDryOverCm) : StandHere{};
                shoal += known && g.z - tz < sportfish::kWaterDeepCm ? 1 : 0;
                char msg[260];
                std::snprintf(msg, sizeof msg, "circle %zu: its ground (%.0f, %.0f) is on water at z %.0f over terrain %.0f cm under the surface, W %.0f m from S, dry land %.0f m from W inside the capsule", ord, g.x, g.y, g.z,
                              known ? g.z - tz : 0.0, g.waterline_cm / 100.0, stand.found ? std::hypot(stand.x - g.waterline_x, stand.y - g.waterline_y) / 100.0 : -1.0);
                CHECK(ord < o->circles.size() && std::hypot(g.drawn_x - o->cx(ord), g.drawn_y - o->cy(ord)) <= o->circles[ord].extent + 1e-6 && water.at(g.x, g.y).has_value() && std::fabs(g.z - o->cz(ord)) < 100.0 &&
                          g.waterline && known && g.z - tz > 0.0 && g.depth_known && std::fabs(g.depth_cm - (g.z - tz)) < 1e-3 && stand.found,
                      msg);
            }
            char note[160];
            std::snprintf(note, sizeof note, "the log warns of each ground over less than 100 cm of water, and of no other (%zu of the 7)", shoal);
            CHECK(log_lines_with(*all.sw, "is less than 100 cm under the surface") == shoal, note);
        }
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
    test_answers();
    test_fight();
    test_line_answers();
    test_ground(path);
    test_two_grounds(path);
    test_shore(path);
    test_waterline(path);
    test_chum_ability(path);
    test_real_grounds(path);
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
