// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_area.cpp  (plan E1, stage 1)
//
//  The living area on the real content.db (the working tree's dist/content/content.db, or AOC_CONTENT_DB; contentc version 7):
//
//    captured data   the generated header parses: every open's blocks read into values with the generated schemas, the templates of the
//                    archetypes, the spawns of the captures
//    instances       an instance of a template differs from the captured open in nothing but the values that are an instance's own (the
//                    position, the owner and controller, the timestamp, the guids and the level...); every template's instance writes an open
//                    that reads back through the field loop (a RepLayout block per object, no leftovers)
//    population      the data's NPCs: the same inputs give the same list; every NPC is inside the area; the placements' points of the research
//                    (3,929 in a kilometre) and what became of them (counted by reason)
//    the area        load_area fills a registry: the data's NPCs, the captured ones without a twin in the data, the nodes and the GM vendors; ids
//                    are even and unique; every actor is inside the area but the GM vendors, which stand in front of the login spot; the radius
//                    is the one place the size is set (a smaller radius has fewer actors)
//    GM vendors      the PTR_ONLY vendor defs and their stock; the layout; the purchase plan on the real item records: stacks of MaxStackSize,
//                    an item no listing has, a wrong vendor, quantities, a cart of too many items, a bag too full
// ============================================================================
#include "fake_client.h"
#include "combat/aftermath.h"
#include "combat/combat_world.h"
#include "combat/hit_resolver.h"
#include "content/content_db.h"
#include "items/inventory.h"
#include "nav/area_nav.h"
#include "nav/nav_build.h"
#include "protocol/repl/replicator.h"
#include "protocol/schema/generated/index.h"
#include "npc/area_npcs.h"
#include "npc/motion_table.h"
#include "npc/retail_motion.h"
#include "session/actor_view.h"
#include "session/player_world.h"
#include "spawns/area_loader.h"
#include "spawns/camp_prop_heights.h"
#include "spawns/camp_props.h"
#include "spawns/generic_npc.h"
#include "spawns/mount_donors.h"
#include "spawns/node_population.h"
#include "spawns/population.h"
#include "spawns/quest_object_classes.h"
#include "spawns/spawn_filter.h"
#include "spawns/spawn_util.h"
#include "world/city_nodes.h"
#include "world/node_wire.h"
#include "vendor/gm_vendor.h"
#include "world/interaction_state.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

using namespace aoc::worldd;
namespace repl = aoc::protocol::repl;
namespace schema = aoc::protocol::schema;
namespace emit = aoc::protocol::emit;
using aoc::protocol::emit::FIntrepidNetworkGUID;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)
// (C Y B | C-O-A)

static uint64_t g_next = 4608;   // the next ObjectId a test mints (even)
static FIntrepidNetworkGUID mint() {
    FIntrepidNetworkGUID g;
    g.ObjectId = g_next;
    g_next += 2;
    g.ServerId = 60;
    g.Randomizer = 0x6ee87ee4u;
    return g;
}

static const char* chr_n() { return "\n"; }

static std::string ms_since(std::chrono::steady_clock::time_point t) {
    return std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t).count()) + " ms";
}

/// Every handle whose value differs between two states, by name.
static std::set<std::string> differing(const repl::ObjectState& a, const repl::ObjectState& b) {
    std::set<std::string> out;
    std::set<uint16_t> handles;
    for (const auto& [h, v] : a.state.values()) handles.insert(h);
    for (const auto& [h, v] : b.state.values()) handles.insert(h);
    for (const uint16_t h : handles) {
        const repl::Value* x = a.state.get(h);
        const repl::Value* y = b.state.get(h);
        if (x && y && *x == *y) continue;
        const schema::RepCommand* cmd = nullptr;
        for (const schema::RepCommand& c : a.schema->commands) {
            if (c.handle == h) cmd = &c;
        }
        out.insert(cmd ? cmd->path : "#" + std::to_string(h));
    }
    return out;
}

static void test_captured(const spawns::CapturedData& captured) {
    std::printf("the captured spawns\n");
    std::printf("    %zu opens, %zu templates, %zu spawns\n", captured.opens().size(), captured.template_count(), captured.spawns().size());
    CHECK(captured.opens().size() >= captured.template_count() && captured.opens().size() > 50, "the header holds the opens of the templates and the spawns");
    CHECK(captured.template_count() >= 30, "templates for at least 30 archetypes");
    CHECK(!captured.spawns().empty(), "spawns the captures saw in the area");
    size_t blocks = 0;
    bool all_schema = true;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        blocks += t.blocks.size();
        for (const spawns::ParsedBlock& b : t.blocks) all_schema = all_schema && b.schema != nullptr;
    }
    CHECK(all_schema && blocks > captured.opens().size(), "every block has a schema and was read into values");
    CHECK(captured.area_radius_cm() == 100000.0 && captured.area_center_x() == spawns::AreaConfig{}.center_x && captured.area_center_y() == spawns::AreaConfig{}.center_y,
          "the header was cut for the area's centre and 1 km radius (spawns/area.h)");
    const spawns::OpenTemplate* vendor = captured.template_for(spawns::kGmVendorArchetype);
    CHECK(vendor != nullptr && vendor->find("UInteractableComponent") > 0, "the vendor archetype has a template with an InteractableComponent");
}

static void test_instances(const spawns::CapturedData& captured) {
    std::printf("an instance is the captured open but for what is an instance's own\n");
    const std::set<std::string> allowed_actor = {"AuthServerIDReplicated", "ReplicatedMovement", "Owner", "Controller", "ReplicatedServerLastTransformUpdateTimeStamp",
                                                  "Instigator", "CurrentMovementInput", "GatherableGuid.A", "GatherableGuid.B", "GatherableGuid.C", "GatherableGuid.D"};
    size_t checked = 0, bad = 0, unreadable = 0, writes = 0;
    std::string first_bad;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        if (t.category != "npc" && t.category != "gatherable") continue;
        spawns::InstanceParams p;
        p.x = -777000;
        p.y = 616000;
        p.z = 5000;
        p.yaw_degrees = 90;
        p.server_id = 60;
        p.level = 7;
        p.pop_instance = 111;
        p.pop_asset = 222;
        p.keep_captured_position = t.category == "gatherable";
        std::string error;
        auto w = spawns::instantiate(t, mint, p, error);
        if (!w) {
            ++bad;
            if (first_bad.empty()) first_bad = t.archetype_path + ": " + error;
            continue;
        }
        ++checked;
        // the actor block
        for (const std::string& path : differing(t.actor_block().state, w->actor.obj)) {
            // (an instance has no attachment, no based movement and no root motion: instantiate leaves them unset)
            const bool left_unset = path.rfind("AttachmentReplication.", 0) == 0 || path.rfind("ReplicatedBasedMovement.", 0) == 0 || path.rfind("RepRootMotion.", 0) == 0;
            if (!allowed_actor.count(path) && !left_unset) {
                ++bad;
                if (first_bad.empty()) first_bad = t.archetype_path + ": the actor's " + path + " differs";
            }
        }
        // the subobjects: all there, in order, with a NetGUID each; the NPC info's guid, level and the alignments are the instance's
        if (w->actor.subobjects.size() + 1 != t.blocks.size()) {
            ++bad;
            if (first_bad.empty()) first_bad = t.archetype_path + ": a subobject is missing";
        }
        const std::set<std::string> allowed_info = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D", "Level", "ServerId"};
        for (size_t i = 0; i + 1 < t.blocks.size() && i < w->actor.subobjects.size(); ++i) {
            const repl::Subobject& s = w->actor.subobjects[i];
            const std::string cls = s.obj.schema->name;
            for (const std::string& path : differing(t.blocks[i + 1].state, s.obj)) {
                const bool ok = (cls == "UNPCInfo" && allowed_info.count(path)) || (cls == "UAlignmentComponent" && (path == "Alignments" || path == "InheritedAlignments")) ||
                                (cls == "UNPCSecondaryInfo" && (path == "PopInstanceId" || path == "PopAssetId" || path == "AppearanceComponent")) || (cls == "UNPCCombatInfo" && path == "bIsDead");
                if (!ok) {
                    ++bad;
                    if (first_bad.empty()) first_bad = t.archetype_path + ": " + cls + "." + path + " differs";
                }
            }
        }
        // the open writes and reads back
        repl::ActorShadow shadow;
        repl::ExportAcks acks;
        bool failed = false;
        const auto open = repl::open_actor(w->actor, shadow, acks, &failed);
        if (!open || failed) {
            ++bad;
            if (first_bad.empty()) first_bad = t.archetype_path + ": the open does not build";
            continue;
        }
        ++writes;
        const auto views = repl::read_content_blocks(open->payload.data(), open->payload.bit_pos(), /*start=*/0);
        (void)views;
        if (open->payload.bit_pos() == 0) ++unreadable;
    }
    if (!first_bad.empty()) std::printf("    first problem: %s\n", first_bad.c_str());
    CHECK(checked > 30 && bad == 0, "every NPC and gatherable template instantiates and differs from its capture only in the instance's values");
    CHECK(writes == checked && unreadable == 0, "every instance's open builds (SerializeNewActor and a block per object)");
}
// [Cyb x C O A]

static void test_names_and_references(const spawns::CapturedData& captured) {
    std::printf("an instance's name, authority and object references\n");
    const spawns::OpenTemplate* vendor = captured.template_for(spawns::kGmVendorArchetype);
    CHECK(vendor != nullptr, "the vendor template exists");
    if (!vendor) return;
    spawns::InstanceParams p;
    p.x = -777000; p.y = 616000; p.z = 5000; p.server_id = 2; p.name = "GM Gear 0-9"; p.clear_population = true;
    std::string error;
    auto w = spawns::instantiate(*vendor, mint, p, error);
    CHECK(w.has_value(), "the vendor instantiates");
    if (!w) return;
    // the nameplate's name is UNPCInfo.CharacterName (every retail NPC open has it); CreatureOwnerName is a pet's owner and stays as the template had it
    const repl::Subobject* info = nullptr;
    for (const repl::Subobject& s : w->actor.subobjects) if (std::string(s.obj.schema->name) == "UNPCInfo") info = &s;
    const repl::Value* name = info ? info->obj.state.get(*info->obj.schema, "CharacterName") : nullptr;
    const repl::Value* owner_name = info ? info->obj.state.get(*info->obj.schema, "CreatureOwnerName") : nullptr;
    CHECK(name && name->get_if<std::string>() && *name->get_if<std::string>() == "GM Gear 0-9" && w->npc.name == "GM Gear 0-9", "the vendor's CharacterName is the label it was given (the retail template's 'Siege Vendor' is replaced)");
    CHECK(!owner_name, "CreatureOwnerName is not set: the NPC is no one's pet");
    const repl::Subobject* second_info = nullptr;
    for (const repl::Subobject& s : w->actor.subobjects) if (std::string(s.obj.schema->name) == "UNPCSecondaryInfo") second_info = &s;
    const repl::Value* pi = second_info ? second_info->obj.state.get(*second_info->obj.schema, "PopInstanceId") : nullptr;
    const repl::Value* pa = second_info ? second_info->obj.state.get(*second_info->obj.schema, "PopAssetId") : nullptr;
    CHECK(pi && pa && pi->get_if<int64_t>() && *pi->get_if<int64_t>() == 0 && pa->get_if<int64_t>() && *pa->get_if<int64_t>() == 0,
          "a GM vendor names no population records (the client would apply the retail instance's DisplayNameOverrides 'Siege Vendor' over its name)");
    const repl::Value* auth = w->actor.obj.state.get(*w->actor.obj.schema, "AuthServerIDReplicated");
    const uint64_t* a = auth ? auth->get_if<uint64_t>() : nullptr;
    CHECK(a && *a == 0, "AuthServerIDReplicated is the class default 0, as the player's actors and the retail NPCs have it (not the mesh's server id)");
    // every object a value names is 0 or one of this instance's own objects: the actor, its subobjects, its AI controller object
    std::set<uint64_t> own = {w->actor.guid.ObjectId, w->npc.controller};
    for (const repl::Subobject& s : w->actor.subobjects) own.insert(s.guid.ObjectId);
    size_t refs = 0, foreign = 0;
    std::string first;
    const auto scan = [&](const repl::ObjectState& o) {
        for (const auto& [h, v] : o.state.values()) {
            const auto* g = v.get_if<FIntrepidNetworkGUID>();
            if (!g || g->ObjectId == 0) continue;
            ++refs;
            if (!own.count(g->ObjectId)) {
                ++foreign;
                if (first.empty()) first = std::string(o.schema->name) + " handle " + std::to_string(h) + " names object " + std::to_string(g->ObjectId);
            }
        }
    };
    scan(w->actor.obj);
    for (const repl::Subobject& s : w->actor.subobjects) scan(s.obj);
    if (!first.empty()) std::printf("    first foreign reference: %s\n", first.c_str());
    CHECK(refs >= 3 && foreign == 0, "every object reference of a vendor names its own objects (the AppearanceComponent is the minted NPCAppearanceComponent, not the retail server's NetGUID)");
    // the same for every NPC template that has an appearance component
    size_t looked = 0, bad = 0;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        if (t.category != "npc" || t.find("UNPCAppearanceComponent") < 0) continue;
        spawns::InstanceParams q;
        q.x = -777000; q.y = 616000; q.z = 5000; q.server_id = 2;
        auto x = spawns::instantiate(t, mint, q, error);
        if (!x) { ++bad; continue; }
        const repl::Subobject* second = nullptr; const repl::Subobject* look = nullptr;
        for (const repl::Subobject& s : x->actor.subobjects) {
            if (std::string(s.obj.schema->name) == "UNPCSecondaryInfo") second = &s;
            if (std::string(s.obj.schema->name) == "UNPCAppearanceComponent") look = &s;
        }
        const repl::Value* v = second ? second->obj.state.get(*second->obj.schema, "AppearanceComponent") : nullptr;
        const auto* g = v ? v->get_if<FIntrepidNetworkGUID>() : nullptr;
        ++looked;
        if (!look || !g || g->ObjectId != look->guid.ObjectId) ++bad;
    }
    CHECK(looked >= 10 && bad == 0, "every NPC with an appearance component points its InteractInfo.AppearanceComponent at it");
}
// Cyb and C | O | A

static void test_population(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the population: the data's NPCs\n");
    std::string error;
    const auto t0 = std::chrono::steady_clock::now();
    const auto data = db.population_data(error);
    CHECK(data.has_value(), "content.db's population chain reads");
    if (!data) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    std::printf("    read in %s: %zu assets, %zu instances, %zu sets, %zu placements, %zu areas\n", ms_since(t0).c_str(), data->assets.size(), data->instances.size(),
                data->sets.size(), data->placements.size(), data->areas.size());
    CHECK(data->assets.size() == 4576 && data->instances.size() == 16902 && data->sets.size() == 4728 && data->placements.size() == 15179 && data->areas.size() == 608,
          "the chain is the research's: 4,576 assets, 16,902 instances, 4,728 sets, 15,179 placements, 608 areas");
    const spawns::AreaConfig area;
    spawns::PopulationStats stats;
    const auto t1 = std::chrono::steady_clock::now();
    const auto spawns_a = spawns::select_data_spawns(*data, spawns::TemplateSource{&captured}, area, stats);
    std::printf("    selected in %s\n", ms_since(t1).c_str());
    spawns::PopulationStats stats_b;
    const auto spawns_b = spawns::select_data_spawns(*data, spawns::TemplateSource{&captured}, area, stats_b);
    bool same = spawns_a.size() == spawns_b.size();
    for (size_t i = 0; same && i < spawns_a.size(); ++i) {
        same = spawns_a[i].x == spawns_b[i].x && spawns_a[i].y == spawns_b[i].y && spawns_a[i].level == spawns_b[i].level && spawns_a[i].open == spawns_b[i].open &&
               spawns_a[i].seed == spawns_b[i].seed;
    }
    CHECK(same && !spawns_a.empty(), "the same inputs give the same NPCs, in the same order, with the same assets and levels");
    CHECK(stats.points_in_area == 3781 && stats.area_sets == 101,
          "3,781 placement points are inside a kilometre of the login spot and 101 area sets keep their NPCs there (the research's 3,929 counted 148 offsets of the area sets' members)");
    CHECK(stats.area_points == 817, "the circles of the 101 area sets hold 817 random points in the area");
    CHECK(stats.points_in_area + stats.area_points == stats.spawned + stats.blacklisted + stats.no_asset + stats.no_template, "every point is counted once: spawned or dropped for a reason");
    bool inside = true, levels = true, templates = true;
    for (const spawns::DataSpawn& s : spawns_a) {
        inside = inside && area.contains(s.x, s.y);
        levels = levels && s.level >= 0 && s.level <= 25 + 60;
        templates = templates && s.open && s.asset && s.open == captured.template_for(s.asset->archetype_path);
    }
    CHECK(inside, "every NPC is inside the area");
    // A spawn carries the tags its instance, set, asset and asset set give, as the spawn filter unions them (the points of interest's reward tables read them at a kill)
    {
        bool tags_ok = true;
        size_t tagged = 0, checked = 0;
        for (const spawns::DataSpawn& s : spawns_a) {
            const auto set_it = data->sets.find(s.set);
            if (set_it == data->sets.end() || !s.instance || !s.asset) continue;
            const std::set<std::string> want = spawns::SpawnFilter::spawn_tags(*data, set_it->second, *s.instance, s.asset_set, *s.asset);
            ++checked;
            tags_ok = tags_ok && std::vector<std::string>(want.begin(), want.end()) == s.tags;
            tagged += want.empty() ? 0 : 1;
        }
        std::printf("    %zu of %zu spawns carry tags from their instance, set, asset or asset set\n", tagged, checked);
        CHECK(tags_ok && checked == spawns_a.size() && tagged > 0, "every spawn's tags are the union of its instance's, set's, asset's and asset set's, and some spawns carry some");
    }
    CHECK(templates, "every NPC's template is the one of its asset's archetype");
    CHECK(levels, "levels are drawn from the instance's range");
    std::printf("    captured archetypes only: %zu points and %zu area points: %zu spawned, %zu with no captured archetype, %zu blacklisted, %zu without an asset\n", stats.points_in_area,
                stats.area_points, stats.spawned, stats.no_template, stats.blacklisted, stats.no_asset);
    for (const auto& [leaf, n] : stats.by_archetype) std::printf("      %4zu %s\n", n, leaf.c_str());
    std::vector<std::pair<size_t, std::string>> missing;
    for (const auto& [leaf, n] : stats.missing) missing.push_back({n, leaf});
    std::sort(missing.rbegin(), missing.rend());
    std::printf("    the archetypes no capture opened, most points first (%zu archetypes):\n", missing.size());
    for (size_t i = 0; i < missing.size() && i < 12; ++i) std::printf("      %4zu %s\n", missing[i].first, missing[i].second.c_str());
    // a smaller radius has fewer
    spawns::AreaConfig small;
    small.radius_cm = 25000;
    spawns::PopulationStats stats_small;
    const auto few = spawns::select_data_spawns(*data, spawns::TemplateSource{&captured}, small, stats_small);
    CHECK(few.size() < spawns_a.size() && stats_small.points_in_area < stats.points_in_area, "a smaller radius selects fewer NPCs");

    // the generic NPCs (stage 2 fix): a Blueprint no capture opened is made from its path in the data (spawns/generic_npc.h)
    const char* env_motion = std::getenv("AOC_NPC_MOTION");
    const std::string motion_path = env_motion && *env_motion ? env_motion : "dist/content/npc_motion.tsv";
    npc::MotionTable table;
    std::string table_error;
    if (!table.load(motion_path, table_error)) {
        std::printf("  [skip] %s: the generic NPC tests need npc_motion.tsv (tools/mapc: mapc build)\n", table_error.c_str());
        return;
    }
    spawns::GenericNpcs generic(captured, &table, spawns::GenericConfig{});
    CHECK(!generic.donor().empty(), "a plain creature's open the captures hold is the donor of the generic NPCs (the Wolf's)");
    {   // a quest object made as a prop has a key of its own: the same Blueprint asked for as a pawn does not get the prop's open
        content::NpcAssetRow quest_object;
        quest_object.guid = 9000001;
        quest_object.archetype_path = "/Game/DesignAssets/Interactables/Quest/FTUE/FTUE_Crate.Default__FTUE_Crate_C";
        spawns::Verdict v_prop = spawns::Verdict::Generic, v_pawn = spawns::Verdict::Generic;
        const spawns::OpenTemplate* as_prop = generic.prop_template(quest_object, &v_prop);
        const spawns::OpenTemplate* as_pawn = generic.template_for(quest_object, &v_pawn);
        CHECK(as_prop && as_prop->category == "prop", "a quest object's Blueprint is made as a prop from a recorded quest object");
        CHECK(as_prop && (!as_pawn || as_pawn != as_prop), "the same Blueprint asked for as a pawn does not get the prop's open (the prop is kept under its own key)");
    }
    spawns::PopulationStats gs;
    const auto all = spawns::select_data_spawns(*data, spawns::TemplateSource{&captured, &generic}, area, gs);
    CHECK(gs.points_in_area + gs.area_points == gs.spawned + gs.blacklisted + gs.no_asset + gs.no_template, "with the generic NPCs every point is still counted once");
    CHECK(gs.spawned > 2 * stats.spawned && gs.generic_spawned > 0 && gs.spawned == all.size(), "the generic NPCs more than double the NPCs of the area");
    size_t lost_props = 0;
    for (const auto& [leaf, n] : gs.lost_props) lost_props += n;
    CHECK(gs.no_template == lost_props + gs.lost_by_verdict[spawns::Verdict::NoDonor] + gs.lost_by_verdict[spawns::Verdict::NoTable] + gs.lost_by_verdict[spawns::Verdict::NoPath] +
                              gs.lost_by_verdict[spawns::Verdict::Excluded] + gs.lost_by_verdict[spawns::Verdict::Disabled],
          "every point with no NPC lost it for a reason the loader names: a prop, no donor, no table, no path, excluded or switched off");
    CHECK(gs.lost_by_verdict[spawns::Verdict::NoDonor] == 0 && gs.lost_by_verdict[spawns::Verdict::NoTable] == 0 && gs.lost_by_verdict[spawns::Verdict::NoPath] == 0,
          "no point is lost for want of a donor, a table or a Blueprint path");
    std::printf("    with the generic NPCs: %zu spawned (%zu generic, %zu of them from area circles), %zu lost (%zu props)\n", gs.spawned, gs.generic_spawned, gs.area_spawned, gs.no_template, lost_props);
    bool paths_ok = true, checksum_ok = true, distinct = true;
    std::set<uint64_t> guid_of_archetype;
    std::map<std::string, uint64_t> guid_by_path;
    for (const spawns::DataSpawn& sp : all) {
        if (!sp.generic) continue;
        paths_ok = paths_ok && sp.open && sp.open->archetype_path == sp.asset->archetype_path && sp.open->archetype.size() == 2;
        if (!sp.open || sp.open->archetype.size() != 2) continue;
        checksum_ok = checksum_ok && sp.open->archetype[0].has_checksum && sp.open->archetype[0].checksum == 0;
        const uint64_t id = sp.open->archetype[0].guid.ObjectId;
        const auto [it, fresh] = guid_by_path.emplace(sp.open->archetype_path, id);
        distinct = distinct && it->second == id && (!fresh || guid_of_archetype.insert(id).second) && captured.template_for(sp.open->archetype_path) == nullptr;
    }
    CHECK(paths_ok, "a generic NPC's archetype is its Blueprint's path from the data");
    CHECK(checksum_ok, "its export carries NetworkChecksum 0, which the client does not compare");
    CHECK(distinct, "each Blueprint has one NetGUID of its own, no two share one, and none is a captured archetype's");
    // every generic Blueprint's open instantiates and builds, and its archetype export names the Blueprint with checksum 0
    {
        size_t built = 0, bad = 0, named = 0;
        std::string first_bad;
        std::set<std::string> seen;
        for (const spawns::DataSpawn& sp : all) {
            if (!sp.generic || !seen.insert(sp.open->archetype_path).second) continue;
            spawns::InstanceParams p;
            p.x = sp.x;
            p.y = sp.y;
            p.z = sp.z;
            p.level = sp.level;
            p.server_id = 60;
            p.pop_instance = sp.instance ? sp.instance->guid : 0;
            p.pop_asset = sp.asset ? sp.asset->guid : 0;
            p.seed = sp.seed;
            std::string why;
            auto w = spawns::instantiate(*sp.open, mint, p, why);
            if (!w) {
                ++bad;
                if (first_bad.empty()) first_bad = sp.open->archetype_path + ": " + why;
                continue;
            }
            repl::ActorShadow shadow;
            repl::ExportAcks acks;
            bool failed = false;
            const auto open = repl::open_actor(w->actor, shadow, acks, &failed);
            if (!open || failed || open->payload.bit_pos() == 0) {
                ++bad;
                if (first_bad.empty()) first_bad = sp.open->archetype_path + ": the open does not build";
                continue;
            }
            ++built;
            // the archetype's NetGUID is among the GUIDs the open exports (with its path), and the export names the Blueprint's package
            const uint64_t archetype_id = sp.open->archetype[0].guid.ObjectId;
            bool exported = false;
            for (const auto& g : open->exported) exported = exported || g.ObjectId == archetype_id;
            named += exported && sp.open->archetype[1].name == sp.asset->archetype_path.substr(0, sp.asset->archetype_path.rfind('.')) ? 1 : 0;
        }
        if (!first_bad.empty()) std::printf("    first problem: %s\n", first_bad.c_str());
        std::printf("    %zu generic Blueprints: %zu open builds, %zu export their archetype by the Blueprint's path\n", seen.size(), built, named);
        CHECK(seen.size() > 150 && bad == 0 && built == seen.size() && named == built, "the open of every generic Blueprint builds and exports the Blueprint's path (no NPC is refused)");
    }
    // the kill switch: one type by name, and all of them
    spawns::GenericConfig cfg;
    cfg.exclude = {"Goblin_Gravehide", "hawk_c"};
    spawns::GenericNpcs without(captured, &table, cfg);
    spawns::PopulationStats xs;
    const auto fewer = spawns::select_data_spawns(*data, spawns::TemplateSource{&captured, &without}, area, xs);
    size_t gravehide = 0;
    for (const auto& [leaf, n] : gs.generic_by_archetype) {
        if (leaf == "Goblin_Gravehide_C") gravehide = n;
    }
    size_t left = 0;
    for (const spawns::DataSpawn& sp : fewer) left += spawns::blueprint_leaf(sp.asset->archetype_path) == "Goblin_Gravehide" || spawns::blueprint_leaf(sp.asset->archetype_path) == "Hawk" ? 1 : 0;
    CHECK(gravehide > 100 && xs.lost_by_verdict[spawns::Verdict::Excluded] > 0 && left == 0 && fewer.size() < all.size(),
          "excluding a Blueprint by name (case apart, with or without _C) drops exactly its NPCs and no others");
    spawns::GenericConfig off;
    off.enabled = false;
    spawns::GenericNpcs disabled(captured, &table, off);
    spawns::PopulationStats os;
    const auto only = spawns::select_data_spawns(*data, spawns::TemplateSource{&captured, &disabled}, area, os);
    CHECK(only.size() == spawns_a.size() && os.generic_spawned == 0, "with the generic NPCs switched off the area is stage 1's");
    spawns::GenericNpcs no_table(captured, nullptr, spawns::GenericConfig{});
    spawns::PopulationStats ns;
    const auto bare = spawns::select_data_spawns(*data, spawns::TemplateSource{&captured, &no_table}, area, ns);
    // (a crafting station is no pawn and needs no table: the stations the data places are made either way, so the creatures are what is compared)
    const auto creatures = [](const std::vector<spawns::DataSpawn>& list) {
        size_t n = 0;
        for (const spawns::DataSpawn& s : list) n += s.open && s.open->category == "station" ? 0 : 1;
        return n;
    };
    CHECK(creatures(bare) == creatures(spawns_a) && ns.lost_by_verdict[spawns::Verdict::NoTable] > 0, "without npc_motion.tsv no generic NPC is made and the loader says so");
}
// CoA.C | Y | B

// ---- the mailbox -------------------------------------------------------------------------------------------------------------------------

static constexpr int64_t test_mailbox_icd = 6064634013971120329ll;
static constexpr int64_t test_mailbox_pid = 6064631686289752065ll;
static constexpr int64_t test_mailbox_asset_guid = 6064631958580297729ll;
static constexpr int64_t test_mailbox_instance = 6064631958589210627ll;
static constexpr int64_t test_mailbox_instance_2 = 6064631958992715776ll;
static constexpr int64_t test_mailbox_start_instance = 6064634013908533253ll;

static double test_mailbox_yaw(double yaw) {
    const double y = std::fmod(yaw, 360.0);
    return y < 0 ? y + 360.0 : y;
}

/// The population chain, the quest objects and the node tables, with the quest props the world would name.
struct test_mailbox_data {
    const content::ContentDb* db = nullptr;
    const spawns::CapturedData* captured = nullptr;
    std::string error;
    std::optional<content::PopulationData> population;
    std::optional<content::ObjectData> objects;
    std::set<int64_t> props;
    npc::MotionTable table;
    std::unique_ptr<world::CityNodes> nodes;
    std::unique_ptr<world::NodeWire> wire;
    std::unique_ptr<spawns::NodePopulationData> node_data;
    std::optional<spawns::GenericNpcs> generic;
    const content::NpcAssetRow* asset = nullptr;
    bool ok = false;

    bool load(const content::ContentDb& content_db, const spawns::CapturedData& captured_data) {
        db = &content_db;
        captured = &captured_data;
        population = db->population_data(error);
        if (!population) {
            error = "the population chain: " + error;
            return false;
        }
        objects = db->object_data(error);
        if (!objects) {
            error = "the quest objects: " + error;
            return false;
        }
        std::set<int64_t> asked;
        if (const auto quests = db->quest_data(error)) {
            for (const auto& [guid, q] : quests->quests) {
                if (q.disabled || q.flavor == "Destiny" || q.name.rfind("zLegacy", 0) == 0) continue;
                for (const content::QuestObjectiveRow& o : q.objectives) {
                    if (o.type == "Interact") props.insert(o.components.begin(), o.components.end());
                    if (o.type == "Collect" || o.type == "TurnIn") asked.insert(o.items.begin(), o.items.end());
                }
            }
        }
        for (const auto& [icd, row] : objects->interactables) {
            for (const auto& [item, quantity] : row.grants) {
                if (asked.count(item) != 0) props.insert(icd);
            }
        }
        for (auto it = props.begin(); it != props.end();) {
            if (objects->interactables.count(*it)) {
                ++it;
            } else {
                it = props.erase(it);
            }
        }
        const char* env_motion = std::getenv("AOC_NPC_MOTION");
        const std::string motion_path = env_motion && *env_motion ? env_motion : "dist/content/npc_motion.tsv";
        if (!table.load(motion_path, error)) {
            error = "npc_motion.tsv: " + error;
            return false;
        }
        nodes = world::CityNodes::load(db->path(), error);
        if (!nodes) return false;
        wire = world::NodeWire::load(db->path(), *nodes, error);
        if (!wire) return false;
        node_data = spawns::NodePopulationData::load(db->path(), error);
        if (!node_data) return false;
        for (const auto& [guid, a] : population->assets) {
            if (a.archetype_path.find("Mailbox.Default__Mailbox_C") != std::string::npos) {
                asset = &a;
                break;
            }
        }
        if (!asset) {
            error = "the warehouse mailbox asset is in no population asset";
            return false;
        }
        spawns::GenericConfig config;
        config.prop_components = props;
        generic.emplace(captured_data, &table, std::move(config));
        ok = true;
        return true;
    }

    spawns::TemplateSource templates() const { return spawns::TemplateSource{captured, &*generic}; }
};

static const spawns::NodeSpawn* test_mailbox_of(const std::vector<spawns::NodeSpawn>& list) {
    for (const spawns::NodeSpawn& n : list) {
        if (n.spawn.open && spawns::is_mailbox_path(n.spawn.open->archetype_path)) return &n;
    }
    return nullptr;
}

static int64_t test_mailbox_component_def(const world::WorldActor& w) {
    if (w.npc.interact_component == 0) return 0;
    FIntrepidNetworkGUID g = w.actor.guid;
    g.ObjectId = w.npc.interact_component;
    const repl::Subobject* sub = w.actor.find(g);
    if (!sub || !sub->obj.schema) return 0;
    const repl::Value* v = sub->obj.state.get(*sub->obj.schema, "ComponentDefId.Guid");
    const auto* n = v ? v->get_if<int64_t>() : nullptr;
    return n ? *n : 0;
}

static int64_t test_mailbox_interaction_def(const world::WorldActor& w) {
    if (w.npc.interact_component == 0) return 0;
    FIntrepidNetworkGUID g = w.actor.guid;
    g.ObjectId = w.npc.interact_component;
    const repl::Subobject* sub = w.actor.find(g);
    if (!sub || !sub->obj.schema) return 0;
    const repl::Value* data = sub->obj.state.get(*sub->obj.schema, "InteractionInputData");
    const auto* arr = data ? data->get_if<repl::ArrayValue>() : nullptr;
    if (!arr || arr->elements.empty()) return 0;
    const auto it = arr->elements.front().values.find(6);
    const auto* n = it == arr->elements.front().values.end() ? nullptr : it->second.get_if<int64_t>();
    return n ? *n : 0;
}

static void test_mailbox_spawns(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the mailbox: the warehouse's mailbox stands where its set puts it\n");
    test_mailbox_data d;
    const bool loaded = d.load(db, captured);
    CHECK(loaded, "the mailbox's data loads");
    if (!loaded) {
        if (!d.error.empty()) std::printf("    %s\n", d.error.c_str());
        return;
    }
    CHECK(d.props.count(test_mailbox_icd) == 0 && !d.props.empty(), "the quests name quest objects, and the mailbox is not one of them");
    CHECK(d.asset->guid == test_mailbox_asset_guid, "the warehouse mailbox's asset is the one in the data");
    const world::CityNodeInfo* joeva = d.nodes->by_name("Verra_RVR_Joeva");
    const world::CityNodeInfo* lionhold = d.nodes->by_name("Verra_RVR_Lionhold");
    const world::CityNodeInfo* samia = d.nodes->by_name("Verra_RVR_SamiasHope");
    const world::CityNodeInfo* halcyon = d.nodes->by_name("Verra_RVR_Halcyon");
    CHECK(joeva && lionhold && samia && halcyon, "Joeva, Lionhold, Samia's Hope and Halcyon are city nodes");
    if (!joeva || !lionhold || !samia || !halcyon) return;
    const auto select_at = [&](const world::CityNodeInfo& info, int level) {
        const spawns::NodeSite site = spawns::node_site_of(*d.nodes, *d.wire, info, level);
        const spawns::SpawnContext ctx = spawns::node_spawn_context(spawns::SpawnContext{}, site);
        const spawns::SpawnFilter filter(ctx, &d.table);
        spawns::AreaConfig area;
        area.center_x = info.x;
        area.center_y = info.y;
        area.radius_cm = 200000.0;
        spawns::NodePopStats stats;
        return spawns::select_node_spawns(*d.population, d.templates(), *d.node_data, *d.wire, site, area, filter, stats);
    };
    const auto near = [](const spawns::DataSpawn& s, double x, double y, double z) {
        return std::abs(s.x - x) <= 0.1 && std::abs(s.y - y) <= 0.1 && std::abs(s.z - z) <= 0.1;
    };
    const auto j3_list = select_at(*joeva, 3);
    const auto j3 = test_mailbox_of(j3_list);
    if (j3) std::printf("    Joeva level 3: (%.1f, %.1f, %.1f)\n", j3->spawn.x, j3->spawn.y, j3->spawn.z);
    CHECK(j3 && j3->source == spawns::PopSource::Building && j3->plot != 0 && j3->spawn.set == 6064630270761777481ll && j3->spawn.instance &&
              j3->spawn.instance->guid == test_mailbox_instance && near(j3->spawn, -1082271.4, 504122.1, 12534.1),
          "Joeva at level 3: the L3 warehouse's mailbox stands at the set's rotated offset");
    const auto j4_list = select_at(*joeva, 4);
    const auto j4 = test_mailbox_of(j4_list);
    if (j4) std::printf("    Joeva level 4: (%.1f, %.1f, %.1f) yaw %.3f\n", j4->spawn.x, j4->spawn.y, j4->spawn.z, j4->spawn.yaw);
    CHECK(j4 && j4->source == spawns::PopSource::Building && j4->spawn.set == 6064630270761777583ll && j4->spawn.instance &&
              j4->spawn.instance->guid == test_mailbox_instance && near(j4->spawn, -1082235.6, 504068.3, 12534.1) && std::abs(test_mailbox_yaw(j4->spawn.yaw) - 40.6) <= 0.1,
          "Joeva at level 4: the L4 warehouse's mailbox stands at the set's rotated offset, turned with the plot");
    const auto h3_list = select_at(*halcyon, 3);
    const auto h3 = test_mailbox_of(h3_list);
    if (h3) std::printf("    Halcyon level 3: (%.1f, %.1f, %.1f)\n", h3->spawn.x, h3->spawn.y, h3->spawn.z);
    CHECK(h3 && h3->source == spawns::PopSource::Building && h3->spawn.set == 6064630270761777481ll && h3->spawn.instance &&
              h3->spawn.instance->guid == test_mailbox_instance,
          "Halcyon at level 3: the L3 warehouse's mailbox is placed from the same set as Joeva's");
    const auto l0_list = select_at(*lionhold, 0);
    const auto l0 = test_mailbox_of(l0_list);
    if (l0) std::printf("    Lionhold level 0: (%.1f, %.1f, %.1f)\n", l0->spawn.x, l0->spawn.y, l0->spawn.z);
    CHECK(l0 && l0->source == spawns::PopSource::Building && l0->spawn.set == 6064630651209383956ll && l0->spawn.instance &&
              l0->spawn.instance->guid == test_mailbox_instance_2 && near(l0->spawn, -813869.7, 613620.1, 7898.5),
          "Lionhold at level 0: the station's mailbox stands at its building set's point");
    const auto s0_list = select_at(*samia, 0);
    const auto s0 = test_mailbox_of(s0_list);
    if (s0) std::printf("    Samia's Hope level 0: (%.1f, %.1f, %.1f)\n", s0->spawn.x, s0->spawn.y, s0->spawn.z);
    CHECK(s0 && s0->source == spawns::PopSource::Building && s0->spawn.set == 6064632496506470401ll && s0->spawn.instance &&
              s0->spawn.instance->guid == test_mailbox_instance_2 && near(s0->spawn, -737060.0, 636530.0, 8725.0),
          "Samia's Hope at level 0: the layout's mailbox stands at its building set's point");
    CHECK(!test_mailbox_of(select_at(*joeva, 5)) && !test_mailbox_of(select_at(*joeva, 6)), "Joeva at levels 5 and 6 stands no warehouse mailbox");
    CHECK(!test_mailbox_of(select_at(*lionhold, 1)) && !test_mailbox_of(select_at(*samia, 1)), "Lionhold and Samia's Hope at level 1 stand no mailbox");
    const world::CityNodeInfo* winstead = d.nodes->by_name("Verra_RVR_Winstead");
    CHECK(winstead && !test_mailbox_of(select_at(*winstead, 0)), "Winstead at level 0 stands no mailbox");
    const auto j3_again_list = select_at(*joeva, 3);
    const auto j3_again = test_mailbox_of(j3_again_list);
    CHECK(j3 && j3_again && j3_again->spawn.set == j3->spawn.set && j3_again->spawn.instance == j3->spawn.instance && j3_again->spawn.seed == j3->spawn.seed &&
              near(j3_again->spawn, j3->spawn.x, j3->spawn.y, j3->spawn.z),
          "a second load puts the same mailbox in the same place, from the same set and instance");

    const auto starting = [&](int64_t set_guid, int64_t instance_guid, double x, double y, double z, const char* label) {
        const std::string who(label);
        const auto& set = d.population->sets.at(set_guid);
        const auto& instance = d.population->instances.at(instance_guid);
        const content::NpcPlacement* place = nullptr;
        for (const content::NpcPlacement& p : d.population->placements) {
            if (p.set == set.guid) {
                place = &p;
                break;
            }
        }
        CHECK(place != nullptr, (who + ": the starting area's mailbox has an open-world placement").c_str());
        if (!place) return;
        spawns::Point point;
        bool found = false;
        for (const spawns::Point& p : spawns::placement_points(*place, set)) {
            if (p.instance == instance_guid) {
                point = p;
                found = true;
                break;
            }
        }
        CHECK(found, (who + ": the mailbox has a member point").c_str());
        if (!found) return;
        spawns::PopulationStats stats;
        spawns::DataSpawn out;
        const bool made = spawns::spawn_point(*d.population, d.templates(), nullptr, nullptr, set, instance, point, place->spawn, place->min_level, place->max_level, 0, false, stats, out);
        CHECK(made && out.open && spawns::is_mailbox_path(out.open->archetype_path), (who + ": the mailbox is made from its placement when nothing filters the point").c_str());
        if (made) CHECK(near(out, x, y, z), (who + ": the mailbox stands at the set's point (which no open-world load reaches)").c_str());
        const spawns::SpawnFilter open_world(spawns::SpawnContext{}, &d.table);
        CHECK(open_world.point(*d.population, nullptr, set, instance) == spawns::Why::Gated, (who + ": the set is gated without its building level").c_str());
    };
    starting(6064634013820452865ll, test_mailbox_start_instance, -990857.0, -678644.0, 22408.4, "Hammerrest");
    starting(6064634014087053638ll, test_mailbox_start_instance, -1178489.5, -699524.4, 4358.7, "Bonfire");
}

static void test_mailbox_fallback(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the mailbox: its definition is the row's, not the instance's\n");
    test_mailbox_data d;
    const bool loaded = d.load(db, captured);
    CHECK(loaded, "the mailbox's data loads");
    if (!loaded) {
        if (!d.error.empty()) std::printf("    %s\n", d.error.c_str());
        return;
    }
    const auto row = d.objects->interactables.find(test_mailbox_icd);
    CHECK(row != d.objects->interactables.end() && row->second.name == "ICD_OpenMailbox" && row->second.pid == test_mailbox_pid,
          "the data's ICD_OpenMailbox is the fallback component and its interaction definition");
    const auto a = d.population->instances.find(test_mailbox_instance);
    const auto b = d.population->instances.find(test_mailbox_instance_2);
    CHECK(a != d.population->instances.end() && b != d.population->instances.end() && a->second.interact_component == 0 && b->second.interact_component == 0 &&
              d.asset->interact_component == 0 && d.asset->interaction_def == 0,
          "the shared mailbox instances and their asset name no interactable definition");
    const spawns::OpenTemplate* open = d.generic->prop_template(*d.asset);
    CHECK(open != nullptr, "the mailbox Blueprint is made as a prop");
    if (!open) return;
    spawns::DataSpawn s;
    s.x = -813869.7;
    s.y = 613620.1;
    s.z = 7898.5;
    s.level = 1;
    s.asset = d.asset;
    s.instance = &a->second;
    s.open = open;
    s.seed = 0x51ed270b7a1c3d4eull;
    std::string error;
    auto w = spawns::make_data_actor(s, mint, 60, 0.0, nullptr, error, nullptr);
    CHECK(w.has_value(), "the mailbox actor is made without the object rows");
    if (!w) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    CHECK(w->npc.spawn_tags.empty(), "a spawn that carries no tags leaves its actor's spawn tags empty");
    s.tags = {"character.humanoid", "npc.disposition.enemy"};
    {
        std::string tag_error;
        auto tagged = spawns::make_data_actor(s, mint, 60, 0.0, nullptr, tag_error, nullptr);
        CHECK(tagged.has_value() && tagged->npc.spawn_tags == s.tags, "the spawn's tags are kept on its actor's info, beside its reward tables");
    }
    s.tags.clear();
    CHECK(w->prop.component_def == test_mailbox_icd && w->prop.interact_def == test_mailbox_pid && test_mailbox_component_def(*w) == test_mailbox_icd &&
              test_mailbox_interaction_def(*w) == test_mailbox_pid,
          "the mailbox actor names the row's component and interaction definition");
}

static void test_mailbox_without_object_data(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the mailbox: the fallback does not depend on the object rows\n");
    test_mailbox_data d;
    const bool loaded = d.load(db, captured);
    CHECK(loaded, "the mailbox's data loads");
    if (!loaded) {
        if (!d.error.empty()) std::printf("    %s\n", d.error.c_str());
        return;
    }
    const spawns::OpenTemplate* open = d.generic->prop_template(*d.asset);
    CHECK(open != nullptr, "the mailbox Blueprint is made as a prop");
    if (!open) return;
    const content::NpcInstanceRow& instance = d.population->instances.at(test_mailbox_instance);
    spawns::DataSpawn s;
    s.level = 1;
    s.asset = d.asset;
    s.instance = &instance;
    s.open = open;
    s.seed = 0x51ed270b7a1c3d4full;
    std::string error;
    auto without = spawns::make_data_actor(s, mint, 60, 0.0, nullptr, error, nullptr);
    auto with = spawns::make_data_actor(s, mint, 60, 0.0, nullptr, error, &*d.objects);
    CHECK(without.has_value() && with.has_value(), "the mailbox actor is made with and without the quest object data");
    if (!without || !with) return;
    CHECK(without->prop.component_def == with->prop.component_def && without->prop.interact_def == with->prop.interact_def && without->prop.component_def == test_mailbox_icd &&
              without->prop.interact_def == test_mailbox_pid && test_mailbox_component_def(*without) == test_mailbox_component_def(*with) &&
              test_mailbox_interaction_def(*without) == test_mailbox_interaction_def(*with),
          "both actors name the same mailbox component and interaction definition");
}

/// The handles a RepLayout block writes, ascending; false when the block does not read to its last bit with `o`'s schema.
static bool test_mailbox_block_handles(const repl::ObjectState& o, const uint8_t* data, size_t bits, std::vector<uint16_t>& handles) {
    handles.clear();
    if (!o.schema) return false;
    aoc::protocol::wire::PacketReader r(data, (bits + 7) / 8, bits);
    if (r.read_bit() != 0) return false;   // bDoChecksum: a checksum after every handle
    uint64_t last = 0;
    for (;;) {
        const auto h = r.read_sip();
        if (!h) return false;
        if (*h == 0) break;
        if (*h > o.schema->commands.size() || *h <= last) return false;
        last = *h;
        const schema::RepCommand& cmd = o.schema->commands[*h - 1];
        if (cmd.flags & schema::kRepCustomDelta) return false;
        if (!repl::read_value(cmd, o.schema->element_commands, r, o.opts)) return false;
        handles.push_back(static_cast<uint16_t>(*h));
    }
    return !r.overflowed() && r.pos() == bits;
}

/// Writes one object's RepLayout block; false when it does not build.
static bool test_mailbox_write_block(const repl::ObjectState& o, emit::BunchWriter& out, size_t& bits) {
    if (!o.schema) return false;
    repl::RepShadow shadow;
    bool failed = false;
    bits = repl::write_rep_block(*o.schema, o.state, shadow, out, o.opts, &failed);
    return bits != 0 && !failed;
}

static void test_mailbox_open_properties(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the mailbox: its open carries only the properties its class has\n");
    test_mailbox_data d;
    const bool loaded = d.load(db, captured);
    CHECK(loaded, "the mailbox's data loads");
    if (!loaded) {
        if (!d.error.empty()) std::printf("    %s\n", d.error.c_str());
        return;
    }
    const content::NpcInstanceRow& lionhold = d.population->instances.at(test_mailbox_instance_2);
    CHECK(lionhold.guid == test_mailbox_instance_2, "the Lionhold station's mailbox is the data's shared instance");
    const spawns::OpenTemplate* open = d.generic->prop_template(*d.asset);
    CHECK(open != nullptr && spawns::is_mailbox_path(open->archetype_path), "the mailbox Blueprint is made as a prop");
    if (!open) return;
    CHECK(d.generic->prop_template(*d.asset) == open, "every mailbox of the Blueprint shares the one template");
    {
        emit::BunchWriter out;
        size_t bits = 0;
        std::vector<uint16_t> handles;
        const bool wrote = test_mailbox_write_block(open->actor_block().state, out, bits);
        CHECK(wrote && test_mailbox_block_handles(open->actor_block().state, out.data(), bits, handles), "the mailbox template's actor block writes and reads back");
        CHECK(!handles.empty() && handles.back() <= 22, "the mailbox template's actor block writes no property above handle 22");
    }
    // the Lionhold station's mailbox, at the place where the player stood beside it
    spawns::DataSpawn s;
    s.x = -813869.7;
    s.y = 613620.1;
    s.z = 7898.5;
    s.level = 0;
    s.asset = d.asset;
    s.instance = &lionhold;
    s.open = open;
    s.seed = 0x51ed270b7a1c3d4eull;
    std::string error;
    auto w = spawns::make_data_actor(s, mint, 60, 0.0, nullptr, error, &*d.objects);
    CHECK(w.has_value(), "the Lionhold station mailbox is made at the place of the run");
    if (!w) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    CHECK(std::abs(w->x - s.x) <= 0.1 && std::abs(w->y - s.y) <= 0.1 && std::abs(w->z - s.z) <= 0.1, "the mailbox stands at the place of the run");
    std::vector<uint16_t> placed;
    {
        emit::BunchWriter out;
        size_t bits = 0;
        CHECK(test_mailbox_write_block(w->actor.obj, out, bits), "the mailbox actor's block writes");
        CHECK(test_mailbox_block_handles(w->actor.obj, out.data(), bits, placed), "the mailbox actor's block reads back to its last bit");
        CHECK(!placed.empty() && placed.back() <= 22, "the mailbox actor's block writes no property above handle 22");
        size_t pos = 0;
        const auto read = repl::read_rep_block(*w->actor.obj.schema, out.data(), bits, pos, w->actor.obj.opts);
        CHECK(read.has_value() && pos == bits, "the mailbox actor's block reads with its schema to its last bit");
    }
    const auto word = [&](const char* path) -> uint32_t {
        if (!w->actor.obj.schema) return 0;
        const repl::Value* v = w->actor.obj.state.get(*w->actor.obj.schema, path);
        const auto* n = v ? v->get_if<int64_t>() : nullptr;
        return n ? static_cast<uint32_t>(*n) : 0;
    };
    const repl::GuidValue base{word("InteractableBaseGuid.A"), word("InteractableBaseGuid.B"), word("InteractableBaseGuid.C"), word("InteractableBaseGuid.D")};
    CHECK(base != repl::GuidValue{}, "the mailbox keeps the four guid words its class reads");
    const repl::Subobject* inter = nullptr;
    for (const repl::Subobject& sub : w->actor.subobjects) {
        if (sub.obj.schema && std::string(sub.obj.schema->name) == "UInteractableComponent") {
            inter = &sub;
            break;
        }
    }
    CHECK(inter != nullptr, "the mailbox keeps its InteractableComponent block");
    if (inter) {
        CHECK(inter->name == "Interactable", "the mailbox's component is the Interactable subobject its Blueprint builds");
        CHECK(inter->checksum == 2170799233u, "the mailbox's component is the client's UInteractableComponent class");
        emit::BunchWriter out;
        size_t bits = 0;
        CHECK(test_mailbox_write_block(inter->obj, out, bits), "the mailbox's component block writes");
        size_t pos = 0;
        const auto read = repl::read_rep_block(*inter->obj.schema, out.data(), bits, pos, inter->obj.opts);
        CHECK(read.has_value() && pos == bits, "the mailbox's component block reads with UInteractableComponent to its last bit");
    }
    CHECK(test_mailbox_component_def(*w) == test_mailbox_icd && test_mailbox_interaction_def(*w) == test_mailbox_pid,
          "the mailbox's component carries ICD_OpenMailbox and its interaction");
    // the donor's own open: a quest object keeps the recorded state-machine actor's blocks
    const spawns::OpenTemplate* donor = nullptr;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        if (t.category != "prop" || t.blocks.size() != 2) continue;
        if (!donor || spawns::blueprint_leaf(t.archetype_path).rfind("SQ_0091_", 0) == 0) donor = &t;
    }
    CHECK(donor != nullptr, "the captured quest object that donates the blocks exists");
    if (donor) {
        CHECK(donor->blocks.size() == 2 && donor->blocks[1].name == "InteractableComponent", "a quest object's component keeps the recorded name");
        content::NpcAssetRow quest = *d.asset;
        quest.guid += 1;
        quest.archetype_path = donor->archetype_path;
        const spawns::OpenTemplate* q = d.generic->prop_template(quest);
        CHECK(q != nullptr, "a quest object is still made as a prop");
        if (q) {
            CHECK(q->actor_block().state.state == donor->actor_block().state.state, "a quest object's actor block is the donor's, block for block");
            CHECK(q->blocks[1].name == donor->blocks[1].name && q->blocks[1].checksum == donor->blocks[1].checksum,
                  "a quest object's component block keeps the donor's name and class");
            emit::BunchWriter out;
            size_t bits = 0;
            std::vector<uint16_t> handles;
            const bool wrote = test_mailbox_write_block(q->actor_block().state, out, bits);
            CHECK(wrote && test_mailbox_block_handles(q->actor_block().state, out.data(), bits, handles), "the quest object's actor block writes and reads back");
            CHECK(!handles.empty() && handles.back() > 22, "a quest object's actor block still carries the state machine's own properties");
        }
    }
    // a station's open is the captured station's, its component's name and class included
    const spawns::OpenTemplate* station = nullptr;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        if (t.category == "station" && t.blocks.size() == 4) {
            station = &t;
            break;
        }
    }
    CHECK(station != nullptr && station->blocks[1].name == "InteractableComponent", "a station's component keeps the recorded name");
    if (station) {
        content::NpcAssetRow station_asset = *d.asset;
        station_asset.guid += 2;
        station_asset.archetype_path = station->archetype_path;
        const spawns::OpenTemplate* made_station = d.generic->station_template(station_asset);
        CHECK(made_station != nullptr && made_station->blocks[1].name == station->blocks[1].name && made_station->blocks[1].checksum == station->blocks[1].checksum,
              "a station's component block keeps the recorded name and class");
    }
    // the same mailbox made again (the next login, or after a restart): the same block, bit for bit
    test_mailbox_data again;
    CHECK(again.load(db, captured), "the mailbox's data loads a second time");
    if (again.ok) {
        spawns::DataSpawn s2 = s;
        s2.asset = again.asset;
        s2.instance = &again.population->instances.at(test_mailbox_instance_2);
        s2.open = again.generic->prop_template(*again.asset);
        auto w2 = spawns::make_data_actor(s2, mint, 60, 0.0, nullptr, error, &*again.objects);
        CHECK(w2.has_value(), "the same mailbox is made again");
        if (w2) {
            emit::BunchWriter first;
            emit::BunchWriter second;
            size_t first_bits = 0, second_bits = 0;
            const bool both = test_mailbox_write_block(w->actor.obj, first, first_bits) && test_mailbox_write_block(w2->actor.obj, second, second_bits);
            CHECK(both && first_bits == second_bits && std::equal(first.data(), first.data() + (first_bits + 7) / 8, second.data()),
                  "a second login writes the same mailbox block, bit for bit");
            const repl::Subobject* again_inter = nullptr;
            for (const repl::Subobject& sub : w2->actor.subobjects) {
                if (sub.obj.schema && std::string(sub.obj.schema->name) == "UInteractableComponent") {
                    again_inter = &sub;
                    break;
                }
            }
            CHECK(again_inter != nullptr && inter != nullptr && again_inter->name == inter->name && again_inter->checksum == inter->checksum,
                  "a second login names the mailbox's component subobject the same way");
        }
    }
}

static void test_mailbox_allowlist(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the mailbox: it is the one package the allowlist takes by its path\n");
    test_mailbox_data d;
    const bool loaded = d.load(db, captured);
    CHECK(loaded, "the mailbox's data loads");
    if (!loaded) {
        if (!d.error.empty()) std::printf("    %s\n", d.error.c_str());
        return;
    }
    CHECK(spawns::is_mailbox_path(d.asset->archetype_path), "the warehouse mailbox's package is the mailbox path");
    CHECK(!spawns::is_mailbox_path("/Game/DesignAssets/Node/ServiceBuildings/Default/Warehouse/KAE/Mailbox_L2.Default__Mailbox_L2_C"),
          "a sibling warehouse package is not the mailbox path");
    spawns::GenericNpcs none(captured, &d.table, spawns::GenericConfig{});
    CHECK(none.prop_template(*d.asset) == nullptr, "with no quest prop named the mailbox is not made");
    CHECK(d.generic->prop_template(*d.asset) != nullptr, "with the quest props loaded the mailbox is made");
    content::NpcAssetRow sibling = *d.asset;
    sibling.guid += 1;
    sibling.archetype_path = "/Game/DesignAssets/Node/ServiceBuildings/Default/Warehouse/KAE/Mailbox_L2.Default__Mailbox_L2_C";
    CHECK(d.generic->prop_template(sibling) == nullptr, "the sibling package is no quest object the mailbox path admits");
}

static void test_quest_props_unchanged(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the quest props: the mailbox does not change them\n");
    test_mailbox_data d;
    const bool loaded = d.load(db, captured);
    CHECK(loaded, "the mailbox's data loads");
    if (!loaded) {
        if (!d.error.empty()) std::printf("    %s\n", d.error.c_str());
        return;
    }
    CHECK(!d.props.empty() && d.props.count(test_mailbox_icd) == 0, "the quests' prop set is not empty and does not take the mailbox");
    content::NpcAssetRow quest;
    quest.guid = 9000002;
    quest.archetype_path = "/Game/DesignAssets/Interactables/Quest/FTUE/FTUE_Crate.Default__FTUE_Crate_C";
    spawns::GenericNpcs none(captured, &d.table, spawns::GenericConfig{});
    CHECK(none.prop_template(quest) != nullptr, "a quest object outside the mailbox is still made with no quest prop component named");
}

static void test_load_area(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("load_area: the registry\n");
    std::string error;
    auto gm = vendor::GmVendors::load(db, error);
    CHECK(gm.has_value(), "the GM vendors load");
    if (!gm) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    spawns::AreaSources sources;
    sources.db = &db;
    sources.captured = &captured;
    sources.gm = &*gm;
    world::ActorRegistry registry;
    const spawns::AreaConfig area;
    const auto t0 = std::chrono::steady_clock::now();
    const auto report = spawns::load_area(registry, sources, area, mint, 60, 0.0, error);
    CHECK(report.has_value(), "the area loads");
    if (!report) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    std::printf("    loaded in %s\n    %s\n", ms_since(t0).c_str(), report->describe().c_str());
    for (const std::string& n : report->notes) std::printf("    note: %s\n", n.c_str());
    CHECK(report->refused == 0, "no spawn was refused");
    CHECK(registry.size() == report->total(), "the registry holds every actor the report counts");
    CHECK(report->data_npcs > 400 && report->captured_npcs > 0 && report->gatherables >= 20 && report->gm_vendors == gm->vendors().size(),
          "NPCs from the data and from the captures, resource nodes, and one GM vendor per PTR def");
    size_t npcs = registry.count(world::ActorKind::Npc), nodes = registry.count(world::ActorKind::Gatherable);
    CHECK(npcs == report->data_npcs + report->captured_npcs + report->gm_vendors && nodes == report->gatherables, "the registry's kinds match the report");
    bool even = true, inside = true, controllers = true, interact = true;
    std::set<uint64_t> ids, components;
    size_t gm_count = 0;
    double gm_min = 1e18, gm_max = 0;
    registry.for_each([&](const world::WorldActor& a) {
        even = even && (a.id & 1) == 0 && a.id == a.actor.guid.ObjectId && ids.insert(a.id).second;
        if (a.npc.is_gm_vendor) {
            ++gm_count;
            const double d = std::hypot(a.x - area.center_x, a.y - area.center_y);
            gm_min = std::min(gm_min, d);
            gm_max = std::max(gm_max, d);
            interact = interact && a.npc.interact_component != 0 && components.insert(a.npc.interact_component).second && gm->find(a.npc.vendor_guid) != nullptr;
            return;
        }
        inside = inside && area.contains(a.x, a.y);
        if (a.kind == world::ActorKind::Npc) controllers = controllers && a.npc.controller != 0;
    });
    CHECK(even, "every id is even, unique and the actor's own ObjectId");
    CHECK(inside, "every actor but the GM vendors is inside the area");
    CHECK(controllers, "every NPC has an AI controller object");
    CHECK(gm_count == gm->vendors().size() && interact, "every GM vendor has its own InteractableComponent and a vendor def the catalog knows");
    CHECK(gm_min >= 700 && gm_max <= 1400, "the GM vendors stand 8 to 12.5 m from the login spot");
    // the vendor window is found from the component
    const world::WorldActor* any = nullptr;
    registry.for_each([&](const world::WorldActor& a) {
        if (!any && a.npc.is_gm_vendor) any = &a;
    });
    CHECK(any && registry.find_by_component(any->npc.interact_component) == any, "an InteractableComponent finds its actor");
    CHECK(registry.find_by_component(1) == nullptr && registry.find_by_component(0) == nullptr, "an unknown component finds nothing");
    // a kilometre of NPCs near each other: the nearest-first query and the radius
    std::vector<uint64_t> near;
    registry.query(area.center_x, area.center_y, 15000, near);
    std::printf("    %zu actors within 150 m of the login spot, %zu within 350 m\n", near.size(), [&] { std::vector<uint64_t> v; registry.query(area.center_x, area.center_y, 35000, v); return v.size(); }());
    CHECK(near.size() >= gm->vendors().size(), "the GM vendors are within the awake ring of the login spot");
    // the radius is the one place the size is set
    world::ActorRegistry small_registry;
    spawns::AreaConfig small;
    small.radius_cm = 30000;
    const auto small_report = spawns::load_area(small_registry, sources, small, mint, 60, 0.0, error);
    CHECK(small_report && small_report->total() < report->total() && small_report->gm_vendors == report->gm_vendors, "a radius of 300 m loads fewer actors, the same GM vendors");
    // no GM sources: no vendors
    spawns::AreaSources none = sources;
    none.gm = nullptr;
    world::ActorRegistry no_gm;
    const auto r3 = spawns::load_area(no_gm, none, small, mint, 60, 0.0, error);
    CHECK(r3 && r3->gm_vendors == 0, "without a GM catalog there are no GM vendors");
    // and two loads of the same inputs make the same population (positions and levels)
    world::ActorRegistry again;
    g_next = 900000;
    const auto r4 = spawns::load_area(again, sources, small, mint, 60, 0.0, error);
    world::ActorRegistry again2;
    g_next = 900000;
    const auto r5 = spawns::load_area(again2, sources, small, mint, 60, 0.0, error);
    bool same = r4 && r5 && again.size() == again2.size();
    if (same) {
        again.for_each([&](const world::WorldActor& a) {
            const world::WorldActor* b = again2.find(a.id);
            same = same && b && b->x == a.x && b->y == a.y && b->npc.level == a.npc.level && b->npc.name == a.npc.name;
        });
    }
    CHECK(same, "the same inputs and ids make the same world, level for level");
}
// -- C | O | A x C | Y | B --

/// Mounts, stage 1: the donors of spawns/mount_donors.h (tools/capture/gen_mount.py), the opens stage 2 makes a summoned mount from: one per kind, the
/// actor block and eight subobjects each, the archetype exported (the Blueprint's Default__ object under /Game/GameBlueprints/Mounts/) and, where content.db
/// names the Blueprint of a mount item, the same Blueprint's path.
static void test_mount_donors(const content::ContentDb& db) {
    namespace md = spawns::mount_donors;
    std::printf("the mount donors\n");
    std::set<std::string> kinds;
    bool shape = true, archetypes = true, components = true;
    for (const md::Donor& d : md::kDonors) {
        kinds.insert(d.kind);
        const md::Open& o = md::kOpens[d.open];
        shape = shape && o.blocks == 9 && std::string(o.actor_class) == "ANPCCharacter" && o.location.present && md::kBlocks[o.first_block].kind == 0 &&
                std::string(md::kBlocks[o.first_block].cls) == "ANPCCharacter";
        const md::Chain& ac = md::kChains[o.archetype_chain];
        const md::Link& arch = md::kLinks[ac.first];
        archetypes = archetypes && std::string(o.archetype).rfind("/Game/GameBlueprints/Mounts/", 0) == 0 && std::string(arch.name).rfind("Default__Mount_", 0) == 0 &&
                     arch.checksum == 47039926u && ac.count == 2;
        const std::string want = std::string(d.kind) == "ground" ? "GroundMountComponent" : std::string(d.kind) == "aquatic" ? "AquaticMountComponent" : "FlyingMountComponent";
        bool has_mount_component = false;
        for (uint32_t i = 1; i < o.blocks; ++i) {
            const md::Block& b = md::kBlocks[o.first_block + i];
            if (std::string(b.cls) == "UMountComponent") has_mount_component = std::string(b.name) == want && b.checksum != 0 && b.kind == 1;
            components = components && b.kind == 1 && b.checksum != 0 && !std::string(b.name).empty();
        }
        components = components && has_mount_component;
    }
    CHECK(md::kDonors[0].open == 0 && sizeof(md::kDonors) / sizeof(md::kDonors[0]) == 3 && kinds.size() == 3 && kinds.count("ground") && kinds.count("aquatic") && kinds.count("flying"),
          "three donors: a ground, an aquatic and a flying mount");
    CHECK(shape && archetypes && components, "each is an ANPCCharacter open with eight stably named subobjects (the MountComponent named for its kind) and its archetype exported");
    // the donors' Blueprints are items of the data: the terror bird, the shoalskipper and the Dawnbreaker
    std::string error;
    const auto mounts = db.mount_data(error);
    std::set<std::string> from_data;
    if (mounts)
        for (const content::MountRow& m : mounts->mounts) from_data.insert(m.blueprint_path);
    bool all_in_data = mounts.has_value();
    for (const md::Donor& d : md::kDonors) {
        std::string path = md::kOpens[d.open].archetype;   // .../Mount_X.Default__Mount_X_C is the class default object of .../Mount_X.Mount_X_C
        if (const size_t at = path.find(".Default__"); at != std::string::npos) path.replace(at, 10, ".");
        all_in_data = all_in_data && from_data.count(path) == 1;
    }
    CHECK(all_in_data, "the donors' archetypes are the Blueprints content.db's mount items name (SummonNotifyClassPath)");
}

static void test_gm_vendors(const content::ContentDb& db) {
    std::printf("the GM vendors\n");
    std::string error;
    auto gm = vendor::GmVendors::load(db, error);
    if (!gm) {
        CHECK(false, "the GM vendors load");
        return;
    }
    const auto& defs = gm->vendors();
    std::printf("    %zu PTR vendor defs, %zu item records in their stock; %zu GM/PTR item records: %zu in a stock, %zu in none\n", defs.size(), gm->stocked_records(),
                gm->gm_item_count(), gm->gm_items_stocked(), gm->unstocked().size());
    CHECK(defs.size() == 26, "26 PTR_ONLY vendor defs");
    CHECK(vendor::label_of("PTR_ONLY_Vendor_Gear_0-9") == "GM Gear 0-9" && vendor::kind_of("PTR_ONLY_Vendor_Gear_0-9") == "Gear" &&
              vendor::kind_of("PTR_ONLY_Vendor_Recipes_Crafting_ANV") == "Recipes" && vendor::label_of("PTR_ONLY_Vendor_Materials") == "GM Materials",
          "labels and kinds from the def's name");
    bool stocked = true, labelled = true;
    std::set<std::string> labels;
    for (const vendor::GmVendor& v : defs) {
        stocked = stocked && !v.items.empty() && v.listings >= v.items.size() / 2;
        labelled = labelled && labels.insert(v.label).second && gm->find(v.guid) == &v;
    }
    CHECK(stocked && labelled, "every def has a stock and a label of its own");
    CHECK(gm->gm_item_count() > 400 && gm->gm_items_stocked() + gm->unstocked().size() == gm->gm_item_count(), "the GM / PTR item records are counted: stocked and not");

    // mounts, stage 1: the mounts def sells every mount item (the def lists 20 ground mounts; the 81 others are added to its stock)
    {
        std::string merror;
        const auto md = db.mount_data(merror);
        const auto it = std::find_if(defs.begin(), defs.end(), [](const vendor::GmVendor& v) { return v.name == vendor::kMountsVendorName; });
        CHECK(md && md->mounts.size() == 101 && it != defs.end() && gm->mount_error().empty() && gm->mounts_total() == 101, "the mount tables are read and the mounts def is among the 26");
        if (md && it != defs.end()) {
            bool all = true;
            for (const content::MountRow& m : md->mounts) all = all && it->items.count(m.item) == 1;
            CHECK(all, "the mounts def's stock holds all 101 mount items (51 ground, 46 flying, 4 aquatic, the GM Eagle Gryphon among them)");
            CHECK(gm->mounts_added() == 81, "81 of them are added to the 20 the def lists");
            // a cart for a flying mount the game's own def does not list is accepted by the mounts vendor; the same cart is refused by another def
            const content::MountRow* flyer = nullptr;
            const content::MountRow* gryphon = nullptr;
            for (const content::MountRow& m : md->mounts) {
                if (m.item_name == "Mount_Flying_Dawnbreaker_1") flyer = &m;
                if (m.item_name == "Mount_Flying_PTR_ONLY") gryphon = &m;
            }
            repl::VendorPurchaseCart c1;
            c1.vendor = it->guid;
            c1.items.push_back({flyer ? flyer->item : 0, 1, std::nullopt, std::nullopt});
            c1.items.push_back({gryphon ? gryphon->item : 0, 1, std::nullopt, std::nullopt});
            const auto p1 = gm->plan_purchase(db, *it, c1, 70);
            CHECK(flyer && gryphon && p1.ok && p1.stacks.size() == 2 && p1.stacks[0].record == flyer->item && p1.stacks[0].quantity == 1 && p1.stacks[1].record == gryphon->item,
                  "a cart of a Dawnbreaker and the GM Eagle Gryphon: two stacks of one");
            const auto other = std::find_if(defs.begin(), defs.end(), [](const vendor::GmVendor& v) { return v.name == "PTR_ONLY_Vendor_Materials"; });
            repl::VendorPurchaseCart c2;
            c2.vendor = other->guid;
            c2.items.push_back({flyer->item, 1, std::nullopt, std::nullopt});
            CHECK(other != defs.end() && !other->items.count(flyer->item) && !gm->plan_purchase(db, *other, c2, 70).ok, "the materials vendor does not sell a mount");
            repl::VendorPurchaseCart c3;
            c3.vendor = it->guid;
            for (size_t i = 0; i < 3; ++i) c3.items.push_back({md->mounts[i].item, 1, std::nullopt, std::nullopt});
            CHECK(!gm->plan_purchase(db, *it, c3, 2).ok, "three mounts do not fit two free slots: the cart is refused whole");
        }
    }
// (CoA + C | Y | B)

    // the layout
    const spawns::AreaConfig area;
    const auto layout = vendor::gm_layout(defs.size(), area, spawns::kLoginSpotYaw, spawns::kLoginSpotZ);
    bool spaced = layout.size() == defs.size();
    double nearest = 1e18;
    for (size_t i = 0; i < layout.size(); ++i) {
        for (size_t j = i + 1; j < layout.size(); ++j) nearest = std::min(nearest, std::hypot(layout[i].x - layout[j].x, layout[i].y - layout[j].y));
    }
    CHECK(spaced && nearest > 150.0, "the layout puts every NPC at least 1.5 m from every other");
    CHECK(vendor::gm_layout(0, area, 0, 0).empty() && vendor::gm_layout(1, area, 0, 0).size() == 1 && vendor::gm_layout(13, area, 0, 0).size() == 13, "layouts of 0, 1 and 13");

    // the purchase plans on the real records
    const vendor::GmVendor& gear = *std::find_if(defs.begin(), defs.end(), [](const vendor::GmVendor& v) { return v.name == "PTR_ONLY_Vendor_Gear_0-9"; });
    const vendor::GmVendor& materials = *std::find_if(defs.begin(), defs.end(), [](const vendor::GmVendor& v) { return v.name == "PTR_ONLY_Vendor_Materials"; });
    const int64_t gear_item = *gear.items.begin();
    repl::VendorPurchaseCart cart;
    cart.vendor = gear.guid;
    cart.items.push_back({gear_item, 1, std::nullopt, std::nullopt});
    auto plan = gm->plan_purchase(db, gear, cart, 70);
    CHECK(plan.ok && plan.stacks.size() == 1 && plan.stacks[0].record == gear_item && plan.stacks[0].quantity == 1, "one item of the gear def: one stack of one");
    // materials: stacks of MaxStackSize
    int64_t stackable = 0;
    int32_t max_stack = 1;
    for (const int64_t item : materials.items) {
        std::string e;
        const auto rec = db.item(item, e);
        if (rec && rec->max_stack_size > 1) {
            stackable = item;
            max_stack = rec->max_stack_size;
            break;
        }
    }
    CHECK(stackable != 0, "the materials def lists an item that stacks");
    repl::VendorPurchaseCart mats;
    mats.vendor = materials.guid;
    mats.items.push_back({stackable, max_stack * 2 + 1, std::nullopt, std::nullopt});
    plan = gm->plan_purchase(db, materials, mats, 70);
    CHECK(plan.ok && plan.stacks.size() == 3 && plan.stacks[0].quantity == max_stack && plan.stacks[1].quantity == max_stack && plan.stacks[2].quantity == 1,
          "a quantity of two stacks and one is three stacks: MaxStackSize, MaxStackSize, 1");
    // the stacks of materials go to the material bags, which the item bag's free slots do not count (the grant checks the room those bags have); the stacks of items are counted
    std::string material_error;
    const auto material_rec = db.item(stackable, material_error);
    CHECK(material_rec && material_rec->resource, "the item that stacks in the materials def is a material");
    plan = gm->plan_purchase(db, materials, mats, 2);
    CHECK(plan.ok && plan.stacks.size() == 3, "three stacks of materials are planned although the item bag has two free slots");
    const auto gear_rec = db.item(gear_item, material_error);
    repl::VendorPurchaseCart three = cart;
    three.items[0].quantity = (gear_rec && gear_rec->max_stack_size > 1 ? gear_rec->max_stack_size : 1) * 2 + 1;
    plan = gm->plan_purchase(db, gear, three, 2);
    CHECK(!plan.ok && plan.stacks.empty() && plan.refusal.find("free slot") != std::string::npos, "three stacks of items do not fit two free slots: the cart is refused whole");
    // refusals
    repl::VendorPurchaseCart wrong = cart;
    wrong.vendor = materials.guid;
    CHECK(!gm->plan_purchase(db, gear, wrong, 70).ok, "a cart naming another vendor is refused");
    repl::VendorPurchaseCart unlisted = cart;
    unlisted.items[0].item_record = 1;
    CHECK(!gm->plan_purchase(db, gear, unlisted, 70).ok, "an item no listing has is refused");
    for (const int32_t q : {0, -1, vendor::kMaxQuantity + 1, INT32_MIN, INT32_MAX}) {
        repl::VendorPurchaseCart c = cart;
        c.items[0].quantity = q;
        CHECK(!gm->plan_purchase(db, gear, c, 70).ok, ("a quantity of " + std::to_string(q) + " is refused").c_str());
    }
    repl::VendorPurchaseCart empty;
    empty.vendor = gear.guid;
    CHECK(!gm->plan_purchase(db, gear, empty, 70).ok, "an empty cart is refused");
    repl::VendorPurchaseCart many = cart;
    many.items.assign(vendor::kMaxCartItems + 1, cart.items[0]);
    CHECK(!gm->plan_purchase(db, gear, many, 70).ok, "a cart of 71 items is refused");
    repl::VendorPurchaseCart huge = mats;
    huge.items[0].quantity = vendor::kMaxQuantity;
    const auto big = gm->plan_purchase(db, materials, huge, 70);
    const int64_t material_cells = static_cast<int64_t>(items::kResourceContainers) * items::kMaxResourceCells;   // the most stacks of materials the material bags can hold
    CHECK(big.ok == (static_cast<int64_t>(vendor::kMaxQuantity + max_stack - 1) / max_stack <= material_cells), "the largest quantity costs stacks, never a loop over the quantity");
    repl::VendorPurchaseCart zero = cart;
    CHECK(!gm->plan_purchase(db, gear, zero, 0).ok, "no free slot at all refuses even one item");
    // hidden listings are not sold
    size_t listed = 0;
    for (const vendor::GmVendor& v : defs) listed += v.listings;
    CHECK(listed > 5000, "the defs list thousands of listings");
}

static void test_player_world(const content::ContentDb& db) {
    std::printf("PlayerWorld::load_area on the real content.db\n");
    aoc::protocol::ServerGuidAllocator guids(60, 0x6ee87ee4u);
    PlayerWorld world(&db, "", bootstrap::GameStateMode::Tier2, 60, guids);
    CHECK(world.ready() && world.registry().size() == 0 && world.area_report() == nullptr, "a world with content.db is ready and has no other actors until the area is loaded");
    std::string error;
    spawns::AreaConfig small;
    small.radius_cm = 40000;
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = world.load_area(small, error);
    CHECK(ok, "load_area loads a 400 m area");
    if (!ok) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    std::printf("    %s in %s\n", world.area_report()->describe().c_str(), ms_since(t0).c_str());
    CHECK(world.registry().size() == world.area_report()->total() && world.gm_vendors() && world.gm_vendors()->vendors().size() == 26, "the registry holds what the report counts; the GM catalog is the world's");
    CHECK(world.area().radius_cm == 40000.0 && !world.load_area(small, error), "the area is the world's, and loading it twice is refused");
    std::set<uint64_t> ids;
    bool unique = true;
    world.registry().for_each([&](const world::WorldActor& a) { unique = unique && ids.insert(a.id).second && a.actor.guid.ServerId == 60; });
    CHECK(unique, "every id is unique and under the world's ServerId");
    // a world whose content.db has no population tables does not load an area and says why
    aoc::protocol::ServerGuidAllocator guids2(60, 0x6ee87ee4u);
    PlayerWorld bare(nullptr, "no content.db", bootstrap::GameStateMode::Tier2, 60, guids2);
    CHECK(!bare.load_area(small, error) && error.find("content.db") != std::string::npos && bare.registry().size() == 0, "a world with no content.db refuses to load an area");
}

// (CoA | C_Y_B)

/// plan E1 stage 2: the ground.  The NPCs of the real area stand on the extracted ground (dist/content/area_nav.bin, tools/mapc) one capsule half height up, wander and
/// patrol when a player is near and stand still when none is; without the file they stay where stage 1 put them.
static void test_ground(const content::ContentDb& db) {
    std::printf("the ground (stage 2): the NPCs on the real area's navmesh\n");
    const char* env_nav = std::getenv("AOC_AREA_NAV");
    const std::string nav_path = env_nav && *env_nav ? env_nav : "dist/content/area_nav.bin";
    const char* env_motion = std::getenv("AOC_NPC_MOTION");
    const std::string motion_path = env_motion && *env_motion ? env_motion : "dist/content/npc_motion.tsv";
    std::string error;
    spawns::AreaConfig area;
    const auto make_world = [&](aoc::protocol::ServerGuidAllocator& g) {
        auto w = std::make_unique<PlayerWorld>(&db, "", bootstrap::GameStateMode::Tier2, 60, g);
        std::string e, table_error;
        if (!w->load_blueprints(motion_path, table_error)) std::printf("    (no Blueprint table: %s)\n", table_error.c_str());
        if (!w->load_area(area, e)) { std::printf("    the area does not load: %s\n", e.c_str()); std::exit(2); }
        return w;
    };
    aoc::protocol::ServerGuidAllocator guids(60, 0x6ee87ee4u);
    auto w = make_world(guids);
    std::map<uint64_t, std::array<double, 3>> before;
    w->registry().for_each([&](const world::WorldActor& a) { before[a.id] = {a.x, a.y, a.z}; });
    // no ground: nothing changes, the NPCs stand where stage 1 put them, and the error says what is missing
    CHECK(!w->load_ground("no/such/area_nav.bin", motion_path, error) && error.find("cannot open") != std::string::npos && w->npcs() == nullptr && w->nav() == nullptr,
          "a missing navmesh file: no ground, no NPC world, a message");
    bool same = true;
    w->registry().for_each([&](const world::WorldActor& a) { same = same && before[a.id] == std::array<double, 3>{a.x, a.y, a.z}; });
    CHECK(!before.empty() && same, "...and every actor is where it was");
    w->tick_world(10.0);
    w->note_player(1, area.center_x, area.center_y);
    w->forget_player(1);
    bool still_same = true;
    w->registry().for_each([&](const world::WorldActor& a) { still_same = still_same && before[a.id] == std::array<double, 3>{a.x, a.y, a.z}; });
    CHECK(!before.empty() && still_same && w->npcs() == nullptr && w->nav() == nullptr,
          "tick_world, note_player and forget_player without a ground leave every actor where it was and make no NPC world");
    {
        FILE* f = std::fopen(nav_path.c_str(), "rb");
        if (!f) {
            std::printf("  [skip] %s is not there (tools/mapc: mapc build): the rest of the ground tests need it\n", nav_path.c_str());
            return;
        }
        std::fclose(f);
    }
    const auto t0 = std::chrono::steady_clock::now();
    CHECK(w->load_ground(nav_path, motion_path, error), "the real ground loads");
    if (!w->npcs()) { std::printf("    %s\n", error.c_str()); return; }
    const npc::GroundReport rep = *w->ground_report();
    std::printf("    loaded and populated in %s: %s\n", ms_since(t0).c_str(), rep.describe().c_str());
    CHECK(!w->load_ground(nav_path, motion_path, error), "the ground is loaded once");
    const size_t npcs = w->registry().count(world::ActorKind::Npc);
    CHECK(rep.npcs == npcs && rep.on_ground + rep.no_ground == npcs, "every NPC of the registry is under the NPC world's care");
    CHECK(rep.on_ground >= npcs * 0.95, "at least 95 % of the NPCs found a ground (the rest are outside the extracted terrain or over a hole)");
    CHECK(rep.wander > 100 && rep.stationary > 100, "wanderers and standing NPCs both");
    // the answer key (tools/capture/gen_npc_motion.py): every archetype the retail captures show moving in most of its observed epochs (of instances that may
    // move) must walk here; where the data's instances of it are all Stationary it stands, as the retail captures' Stationary instances do (their epochs are in
    // the key too).  Fliers stay in the air: there are none, retail's creatures all walk (GroundReport::by_type)
    {
        size_t keyed = 0, present = 0, still_epochs = 0, still_moved = 0;
        std::vector<std::string> never_walks, stands_by_data;
        for (size_t i = 0; i < npc::kRetailMotionCount; ++i) {
            const npc::RetailMotion& rm = npc::kRetailMotion[i];
            still_epochs += static_cast<size_t>(rm.still);
            still_moved += static_cast<size_t>(rm.still_moving);
            if (rm.epochs < 3 || rm.moving * 2 < rm.epochs) continue;
            ++keyed;
            const auto it = rep.by_type.find(npc::archetype_leaf(rm.archetype));
            if (it == rep.by_type.end()) continue;
            ++present;
            const auto& c = it->second;
            if (c.wander + c.patrol > 0) continue;
            const std::string what = it->first + " (" + std::to_string(c.total) + " NPCs: " + std::to_string(c.stand_by_data) + " Stationary by the data, " + std::to_string(c.stand_no_life) +
                                     " with no life of their own; retail: " + std::to_string(rm.moving) + " of " + std::to_string(rm.epochs) + " epochs moved, its Stationary instances " +
                                     std::to_string(rm.still_moving) + " of " + std::to_string(rm.still) + ")";
            (c.stand_no_life > 0 ? never_walks : stands_by_data).push_back(what);
        }
        std::printf("    the answer key: %zu archetypes moved in most of their observed retail epochs, %zu of them are in the area; the Stationary instances' epochs: %zu, %zu moved%s", keyed, present,
                    still_epochs, still_moved, chr_n());
        for (const std::string& s : stands_by_data) std::printf("      stands, as retail's Stationary instances do: %s%s", s.c_str(), chr_n());
        for (const std::string& s : never_walks) std::printf("      STANDS: %s%s", s.c_str(), chr_n());
        CHECK(keyed >= 20 && present >= 10, "the answer key names many archetypes of the area");
        CHECK(never_walks.empty(), "every archetype of the area that retail moves in most of its epochs walks here, but where the data's instances of it are Stationary");
        std::map<std::string, size_t> modes;
        for (const auto& [name, c] : rep.by_type) { modes["stand"] += c.stand; modes["wander"] += c.wander; modes["patrol"] += c.patrol; }
        CHECK(rep.fly == 0 && modes["stand"] == rep.stationary && modes["wander"] == rep.wander && modes["patrol"] == rep.patrol,
              "the per-type counts add up to the stand / wander / patrol / fly counts (no NPC flies: retail's creatures all walk, hawks and ravens included)");
        std::printf("    stand / wander / patrol / fly: %zu / %zu / %zu / %zu in %zu types%s", rep.stationary, rep.wander, rep.patrol, rep.fly, rep.by_type.size(), chr_n());
        for (const std::string& line : rep.describe_types(10)) std::printf("      %s%s", line.c_str(), chr_n());
    }
    // the standing: terrain + the capsule's half height times the scale, to 1.5 cm, for every NPC that stands on the terrain
    size_t on_terrain = 0, off_terrain = 0, gm_checked = 0, gm_exact = 0;
    double worst = 0;
    w->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || !w->npcs()->has(a.id)) return;
        double tz = 0;
        const bool has = w->nav()->terrain_height(a.x, a.y, &tz);
        const double foot = w->npcs()->mover(a.id)->foot_offset();
        if (has && std::fabs(a.z - foot - tz) < 1.5) ++on_terrain;
        else { ++off_terrain; worst = std::max(worst, has ? std::fabs(a.z - foot - tz) : 0.0); }
        if (a.npc.is_gm_vendor) {
            ++gm_checked;
            double gz = 0;
            const bool exact = w->nav()->ground_height(a.x, a.y, a.z - foot, &gz, 100, 100) && std::fabs(a.z - foot - gz) < 1.5;   // the terrain, or a floor (a step of the ruins)
            gm_exact += exact ? 1 : 0;
            if (!exact) std::printf("    GM vendor %s at (%.0f, %.0f): origin %.1f, foot %.1f, terrain %s%.1f\n", a.npc.name.c_str(), a.x, a.y, a.z, foot, has ? "" : "none ", has ? tz : 0.0);
        }
    });
    std::printf("    %zu NPCs stand on the terrain exactly, %zu elsewhere (a floor, no ground; the most %.0f cm off the terrain)\n", on_terrain, off_terrain, worst);
    CHECK(on_terrain >= npcs * 0.80, "most NPCs stand on the terrain: origin = its height + the half height times the scale (to 1.5 cm)");
    CHECK(gm_checked == 26 && gm_exact == 26, "all 26 GM vendors stand on the ground (the terrain or a floor) at the login spot");
    // replicated state agrees with the registry's
    size_t rm_bad = 0;
    w->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || !a.actor.obj.schema) return;
        const repl::Value* v = a.actor.obj.state.get(*a.actor.obj.schema, "ReplicatedMovement");
        const auto* m = v ? v->get_if<repl::RepMovement>() : nullptr;
        if (!m) return;
        const auto loc = repl::dequantize_location(a.actor.obj.opts, m->location);
        if (std::fabs(loc.x - a.x) > 0.02 || std::fabs(loc.y - a.y) > 0.02 || std::fabs(loc.z - a.z) > 0.02) ++rm_bad;
    });
    CHECK(rm_bad == 0, "every NPC's ReplicatedMovement is where the registry puts it (to 0.01 cm)");

    // E1 review A1: a respawn is a fresh actor with its OWN CollisionCylinder (the actor's + 4), made while the corpse still stands (an unlooted corpse
    // outlives most respawn times). The first generation's cylinder stayed in the respawn's NpcInfo: the registry refused the respawn while the corpse
    // held that GUID (the spawn point never refilled), and once the corpse was gone the first hit exported it under the new actor (the fix-3
    // NetGuidMismatch disconnect again).
    // (in a world of its own: the two-world comparison below must not see the kill)
    {
        aoc::protocol::ServerGuidAllocator guids_r(60, 0x6ee87ee4u);
        auto rw = make_world(guids_r);
        std::string e_r;
        CHECK(rw->load_ground(nav_path, motion_path, e_r) && rw->combat() != nullptr && rw->aftermath() != nullptr, "a world of its own for the respawn, with its ground, its fights and its aftermath");
        uint64_t victim = 0;
        if (rw->combat() && rw->aftermath()) {
            rw->registry().for_each([&](const world::WorldActor& a) {
                if (victim == 0 && a.kind == world::ActorKind::Npc && a.npc.spawn_ref != 0 && a.npc.respawn_rule != "NoRespawn" && !a.npc.is_gm_vendor &&
                    a.npc.collision_cylinder == a.id + 4 && rw->npcs()->has(a.id))
                    victim = a.id;
            });
        }
        CHECK(victim != 0, "a data NPC with a spawn point, its cylinder at its id + 4");
        if (victim != 0) {
            const uint32_t ref = rw->registry().find(victim)->npc.spawn_ref;
            const uint64_t old_cylinder = rw->registry().find(victim)->npc.collision_cylinder, old_interact = rw->registry().find(victim)->npc.interact_component;
            rw->registry().modify(victim, world::Change::State, [](world::WorldActor& a) {
                a.npc.respawn_seconds = 2.0;
                a.npc.respawn_variance = 0.0;
                a.npc.respawn_rule = "Refill";
            });
            combat::Resolved r;
            r.mods.push_back({1, content::kGuidHealth, -1.0e9});
            double now = 50.0;
            rw->tick_world(now);
            const combat::Delivery d = rw->combat()->apply_hit_to_npc(victim, 0, r, now);
            CHECK(d.applied && d.lethal && rw->aftermath()->respawns_pending() == 1, "a hit of a billion kills it, and its spawn point is due to refill in 2 s");
            for (int i = 0; i < 30; ++i) rw->tick_world(now += 0.1);   // 3 s: the respawn comes while the corpse (15 s, nobody fought it) still stands
            uint64_t fresh = 0;
            rw->registry().for_each([&](const world::WorldActor& a) {
                if (a.id != victim && a.npc.spawn_ref == ref) fresh = a.id;
            });
            const world::WorldActor* corpse = rw->registry().find(victim);
            CHECK(corpse != nullptr && fresh != 0 && rw->aftermath()->stats().respawns == 1, "the spawn point refilled while the corpse still stands");
            const world::WorldActor* f = fresh ? rw->registry().find(fresh) : nullptr;
            // (a generic Blueprint's NPC has no InteractableComponent: 0 both times)
            const bool own_interact = f && (old_interact == 0 ? f->npc.interact_component == 0 : f->npc.interact_component != old_interact);
            CHECK(f && f->npc.collision_cylinder == fresh + 4 && f->npc.collision_cylinder != old_cylinder && f->npc.controller == fresh + 2 && own_interact,
                  "the respawn's cylinder, controller and interactable are its own block's, not the first generation's");
            CHECK(f && rw->registry().find_by_component(f->npc.collision_cylinder) == f && rw->combat()->hit_component_of(fresh) == f->npc.collision_cylinder,
                  "...and the registry and the combat world name the new cylinder");
            CHECK(f && corpse && f->npc.level == corpse->npc.level && f->npc.name == corpse->npc.name && f->npc.spawn_ref == ref && f->npc.loot_tables == corpse->npc.loot_tables && f->npc.spawn_tags == corpse->npc.spawn_tags &&
                      rw->npcs()->has(fresh),
                  "the recipe's data came along, and the NPC world walks it");
        }
    }
// (Cyb + C | O | A)

    // a wander target gives a path: from where each of a sample of the NPCs stands, eight targets 6 to 17 m away
    {
        size_t tried = 0, no_start = 0, no_target = 0, no_path = 0, partial = 0, too_long = 0, ok = 0, npcs_ok = 0, npcs_sampled = 0, i = 0;
        w->registry().for_each([&](const world::WorldActor& a) {
            if (a.kind != world::ActorKind::Npc || !w->npcs()->has(a.id) || (++i % 7) != 0) return;
            const auto* m = w->npcs()->mover(a.id);
            const nav::Vec3 g = m->ground();
            ++npcs_sampled;
            bool any = false;
            for (int k = 0; k < 8; ++k) {
                const double ang = (k + 0.5) * 0.7853981633974483, r = 600.0 + 150.0 * k;
                nav::Vec3 np;
                ++tried;
                if (!w->nav()->nearest_point({g.x, g.y, g.z}, 200, 400, &np)) { ++no_start; continue; }
                if (!w->nav()->nearest_point({g.x + std::cos(ang) * r, g.y + std::sin(ang) * r, g.z}, 150, 300, &np)) { ++no_target; continue; }
                const auto pr = w->nav()->find_path(g, np, 200, 400);
                if (!pr.found) { ++no_path; continue; }
                if (!pr.complete) { ++partial; continue; }
                if (pr.length > r * 3.0 + 500.0) { ++too_long; continue; }
                ++ok;
                any = true;
            }
            npcs_ok += any ? 1 : 0;
        });
        std::printf("    %zu NPCs sampled, %zu with a wander path: of %zu targets %zu are off the navmesh (%zu at the start), %zu have no path, %zu a partial one, %zu a long detour, %zu are good\n", npcs_sampled,
                    npcs_ok, tried, no_target, no_start, no_path, partial, too_long, ok);
        CHECK(npcs_sampled > 100 && npcs_ok * 100 >= npcs_sampled * 90, "from where it stands 90 % of the NPCs can walk to a wander target");
    }
    // life: a player at the login spot for two minutes
    std::map<uint64_t, std::array<double, 3>> start;
    w->registry().for_each([&](const world::WorldActor& a) { start[a.id] = {a.x, a.y, a.z}; });
    double t = 100.0, total_us = 0, max_us = 0;
    size_t steps = 0;
    // the NPCs near the player that have a life of their own (the data wanders or patrols them and they found a ground): each walks at least once
    std::vector<uint64_t> lively;
    w->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::Npc && w->npcs()->has(a.id) && !w->npcs()->stands(a.id) && std::hypot(a.x - area.center_x, a.y - area.center_y) <= 15000.0) lively.push_back(a.id);
    });
    std::sort(lively.begin(), lively.end());
    std::set<uint64_t> walked;
    for (int i = 0; i < 1800; ++i) {
        t += 1.0 / 15.0;
        if (i % 15 == 0) {
            for (const uint64_t id : lively) {
                const world::WorldActor* a = w->registry().find(id);
                const auto& s = start[id];
                if (a && std::hypot(a->x - s[0], a->y - s[1]) > 100.0) walked.insert(id);
            }
        }
        w->note_player(1, area.center_x, area.center_y);
        const auto s0 = std::chrono::steady_clock::now();
        w->tick_world(t);
        const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - s0).count();
        total_us += us;
        max_us = std::max(max_us, us);
        ++steps;
    }
    size_t moved = 0, moved_far = 0, awake = 0;
    double farthest = 0;
    w->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc) return;
        const auto& s = start[a.id];
        const double d0 = std::hypot(s[0] - area.center_x, s[1] - area.center_y);
        const double moved_by = std::hypot(a.x - s[0], a.y - s[1]);
        if (d0 <= 17000.0) ++awake;
        if (moved_by > 100.0) {
            ++moved;
            farthest = std::max(farthest, moved_by);
            if (d0 > 17000.0 + 2000.0 + 2500.0) ++moved_far;   // (it can only have walked in from the edge of the margin)
        }
    });
    std::printf("    a player at the login spot for 120 s: %zu NPCs within 170 m, %zu of the area moved more than 1 m (up to %.0f cm), %zu of those began beyond the margin\n", awake, moved,
                farthest, moved_far);
    std::printf("    %zu steps: %.0f us on average, %.0f us at most; %llu legs, %llu registry writes\n", steps, total_us / static_cast<double>(steps), max_us,
                static_cast<unsigned long long>(w->npcs()->stats().moves_started), static_cast<unsigned long long>(w->npcs()->stats().writes));
    {
        const auto st = w->npcs()->stats();
        std::printf("    NPCs now: %zu standing, %zu idling, %zu wandering, %zu patrolling, %zu pausing on a patrol, %zu returning; %zu active now, %llu wander/patrol targets with no path\n", st.standing, st.idling,
                    st.wandering, st.patrolling, st.patrol_pausing, st.returning, st.active_now, static_cast<unsigned long long>(st.no_path));
    }
    {
        const auto st = w->npcs()->stats();
        std::printf("    wander: %llu asks, %llu no point, %llu no path, %llu deferred; patrol: %llu asks, %llu no path, %llu deferred\n", (unsigned long long)st.wander_asks, (unsigned long long)st.wander_no_point,
                    (unsigned long long)st.wander_no_path, (unsigned long long)st.wander_deferred, (unsigned long long)st.patrol_asks, (unsigned long long)st.patrol_no_path, (unsigned long long)st.patrol_deferred);
    }
    std::printf("    of the %zu NPCs within 150 m that have a life of their own, %zu walked more than 1 m in the two minutes%s", lively.size(), walked.size(), chr_n());
    CHECK(lively.size() > 50 && walked.size() * 100 >= lively.size() * 90, "90 % of the NPCs near the player that wander or patrol walked within two minutes");
    CHECK(moved > 5, "NPCs near the player walked");
    CHECK(moved_far == 0, "NPCs far from the player did not");
    CHECK(total_us / static_cast<double>(steps) < 3000.0, "a step takes under 3 ms on average with the area's crowd");
    // the walkers stayed on the ground
    size_t off_ground = 0, checked = 0;
    w->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Npc || !w->npcs()->has(a.id)) return;
        const auto& s = start[a.id];
        if (std::hypot(a.x - s[0], a.y - s[1]) < 100.0) return;
        ++checked;
        double gz = 0;
        const double foot = w->npcs()->mover(a.id)->foot_offset();
        if (!w->nav()->ground_height(a.x, a.y, a.z - foot, &gz, 100, 100) || std::fabs(a.z - foot - gz) > 1.5) {
            ++off_ground;
            if (off_ground <= 6) {
                double tz2 = 0;
                const bool has_t = w->nav()->terrain_height(a.x, a.y, &tz2);
                std::printf("    off the ground: %s (%.0f, %.0f) origin %.1f foot %.1f ground %.1f (misses %zu), started at (%.0f, %.0f, %.1f), terrain %s%.1f\n", a.npc.name.c_str(), a.x, a.y, a.z, foot, gz,
                            w->npcs()->mover(a.id)->ground_misses(), s[0], s[1], s[2], has_t ? "" : "none ", has_t ? tz2 : 0.0);
            }
        }
    });
    CHECK(checked > 0 && off_ground * 20 <= checked, "(nearly) every NPC that walked stands on the ground where it stopped");
    // and the same world gives the same walks
    aoc::protocol::ServerGuidAllocator guids2(60, 0x6ee87ee4u);
    auto w2 = make_world(guids2);
    std::string e2;
    w2->load_ground(nav_path, motion_path, e2);
    double t2 = 100.0;
    for (int i = 0; i < 1800; ++i) {
        t2 += 1.0 / 15.0;
        w2->note_player(1, area.center_x, area.center_y);
        w2->tick_world(t2);
    }
    bool identical = true;
    w->registry().for_each([&](const world::WorldActor& a) {
        const world::WorldActor* b = w2->registry().find(a.id);
        identical = identical && b && b->x == a.x && b->y == a.y && b->z == a.z;
    });
    CHECK(identical, "a second world, built the same way and run the same, ends with every NPC where the first has it");
}

/// plan E1 stage 1, fix 3: the interaction gate's state.  Every GM vendor is allowed its four inputs (CanInputActivate), the other NPCs are not; the
/// per-player part, the player's CharacterGuid in the two state maps, is made on a copy (world/interaction_state.h) and never touches the registry's actor.
static void test_interaction_state(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the interaction gate: CanInputActivate and the per-player maps\n");
    std::string error;
    auto gm = vendor::GmVendors::load(db, error);
    if (!gm) {
        std::printf("  [FAIL] the GM vendors do not load: %s\n", error.c_str());
        g_fail++;
        return;
    }
    spawns::AreaSources sources;
    sources.db = &db;
    sources.captured = &captured;
    sources.gm = &*gm;
    spawns::AreaConfig area;
    area.radius_cm = 40000.0;
    world::ActorRegistry reg;
    const auto report = spawns::load_area(reg, sources, area, mint, 60, 0.0, error);
    CHECK(report && report->gm_vendors == 26 && report->refused == 0, "the area loads with its 26 GM vendors and nothing refused");
    if (!report) return;

    const auto can_input = [](const world::WorldActor& a) -> std::vector<bool> {
        std::vector<bool> out;
        for (const repl::Subobject& s : a.actor.subobjects) {
            if (!s.obj.schema || std::string(s.obj.schema->name) != "UInteractableComponent") continue;
            const repl::Value* v = s.obj.state.get(*s.obj.schema, "CanInputActivate");
            const auto* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
            if (!arr) continue;
            for (const auto& el : arr->elements) {
                const auto it = el.values.find(1);
                out.push_back(it != el.values.end() && it->second.get_if<bool>() && *it->second.get_if<bool>());
            }
        }
        return out;
    };
    const auto listed = [](const repl::Actor& a, const char* map) {
        std::vector<size_t> out;   // players listed per item
        for (const repl::Subobject& s : a.subobjects) {
            if (!s.obj.schema || std::string(s.obj.schema->name) != "UInteractableComponent") continue;
            const repl::FastArrayState* arr = s.obj.arrays.find(s.obj.schema->field(map)->index);
            if (!arr) continue;
            for (const repl::FastArrayItem& it : arr->items()) {
                const auto v = it.values.values.find(2);
                const auto* w = v == it.values.values.end() ? nullptr : v->second.get_if<repl::GuidToBoolWrapper>();
                out.push_back(w ? w->pairs.size() : 0);
            }
        }
        return out;
    };
// [C_Y_B :: C O A]

    size_t vendors = 0, allowed = 0, defined = 0;
    size_t others = 0, others_interactable = 0, others_allowed = 0;
    reg.for_each([&](const world::WorldActor& a) {
        if (a.npc.is_gm_vendor) {
            ++vendors;
            allowed += can_input(a) == std::vector<bool>({true, true, true, true}) ? 1 : 0;
            defined += world::is_interactable(a.actor) ? 1 : 0;
        } else if (a.kind == world::ActorKind::Npc) {
            ++others;
            if (world::is_interactable(a.actor)) ++others_interactable;
            const auto c = can_input(a);
            others_allowed += std::find(c.begin(), c.end(), true) != c.end() ? 1 : 0;
        }
    });
    CHECK(vendors == 26 && allowed == 26 && defined == 26, "all 26 GM vendors have CanInputActivate true for the four inputs and an input with an interaction definition");
    CHECK(others_allowed == 0, "no other NPC is given CanInputActivate");
    std::printf("    %zu other NPCs, %zu with an interaction definition\n", others, others_interactable);

    // the per-player maps are made on a copy
    const world::WorldActor* vend = nullptr;
    reg.for_each([&](const world::WorldActor& a) {
        if (!vend && a.npc.is_gm_vendor) vend = &a;
    });
    if (!vend) return;
    const repl::GuidValue me{0xD8B2FE19u, 0x95FB4DF9u, 0x9B1E3958u, 0x6C2B2BD4u}, other{1, 2, 3, 4};
    const std::vector<int64_t> keys = world::interaction_inputs(vend->actor);
    CHECK(!keys.empty() && listed(vend->actor, "InteractVisibleStateMap").empty() && listed(vend->actor, "InteractGameplayStateMap").empty(),
          "a GM vendor has inputs with definitions and its registry maps are empty");
    repl::Actor mine = vend->actor;
    CHECK(world::set_player(mine, me, true), "the player is added to a copy");
    const auto v1 = listed(mine, "InteractVisibleStateMap"), g1 = listed(mine, "InteractGameplayStateMap");
    CHECK(v1.size() == keys.size() && g1 == v1 && v1.front() == 1, "...each input with a definition lists the player once in both maps");
    CHECK(listed(vend->actor, "InteractVisibleStateMap").empty() && listed(vend->actor, "InteractGameplayStateMap").empty(), "...and the registry's actor is as it was");
    repl::Actor again = mine;
    world::set_player(again, me, true);
    CHECK(listed(again, "InteractVisibleStateMap") == v1, "adding the same player twice lists it once");
    repl::Actor two = mine;
    world::set_player(two, other, true);
    CHECK(listed(two, "InteractVisibleStateMap").front() == 2, "a second player is listed beside the first");
    world::set_player(two, other, false);
    world::set_player(two, me, false);
    CHECK(listed(two, "InteractVisibleStateMap").front() == 0 && listed(two, "InteractGameplayStateMap").front() == 0, "taking both off leaves the lists empty");
    // a copy made twice from the same actor is the same state, item ids included (an update then sends nothing again)
    repl::Actor first = vend->actor, second = vend->actor;
    world::set_player(first, me, true);
    world::set_player(second, me, true);
    bool same_ids = true;
    for (size_t i = 0; i < first.subobjects.size(); ++i) {
        for (const auto& [field, st] : first.subobjects[i].obj.arrays.all()) {
            const repl::FastArrayState* o = second.subobjects[i].obj.arrays.find(field);
            same_ids = same_ids && o && o->items().size() == st.items().size();
            for (size_t k = 0; same_ids && k < st.items().size(); ++k) same_ids = st.items()[k].id == o->items()[k].id && st.items()[k].values == o->items()[k].values;
        }
    }
    CHECK(same_ids, "the same player on the same actor always gives the same state and item ids");
    // an actor with no interactable component is left alone
    repl::Actor plain;
    bool found_plain = false;
    reg.for_each([&](const world::WorldActor& a) {
        if (!found_plain && a.kind == world::ActorKind::Gatherable && !world::is_interactable(a.actor)) {
            plain = a.actor;
            found_plain = true;
        }
    });
    if (found_plain) CHECK(!world::set_player(plain, me, true) && !world::allow_inputs(plain), "an actor with no interaction definition is not changed");
}
// ~ CoA - C:Y:B ~

// ---- the quest objects' classes ----------------------------------------------------------------------------------------------------------

static constexpr int64_t test_furnace_asset_guid = 6064634568794898480ll;
static constexpr double test_briarmoor_x = -682693.0, test_briarmoor_y = 564748.0;

/// The folders the quest object spawner admits (GenericNpcs::prop_template), and the mailbox's package.
static bool test_in_quest_folder(const std::string& path) {
    for (const char* folder : {"/Game/DesignAssets/Interactables/Quest/", "/Game/DesignAssets/Quests/", "/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding."}) {
        if (path.rfind(folder, 0) == 0) return true;
    }
    return spawns::is_mailbox_path(path);
}

/// The last handle a quest object's class lets its actor block write: the plain actor's 18, the mailbox's 22, the state machine's 29 (every command of its schema).
static size_t test_layout_limit(const std::string& archetype_path, const repl::ObjectState& state) {
    const std::string_view native = spawns::quest_object_native_class(archetype_path);
    if (native == spawns::kPlainActorClass) return 18;
    if (native == spawns::kMailboxActorClass) return spawns::kMailboxLastActorHandle;
    return state.schema ? state.schema->commands.size() : 0;
}

static void test_quest_object_classes(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the quest objects: each one is sent the properties its own class has\n");
    test_mailbox_data d;
    const bool loaded = d.load(db, captured);
    CHECK(loaded, "the quest object data loads");
    if (!loaded) {
        if (!d.error.empty()) std::printf("    %s\n", d.error.c_str());
        return;
    }
    // the forge furnace of Echoes of the Unbroken (Briarmoor Workshops): its Blueprint's parent class is the plain actor, whose 18 properties are all its client's layout has
    const auto it = d.population->assets.find(test_furnace_asset_guid);
    CHECK(it != d.population->assets.end() && spawns::blueprint_leaf(it->second.archetype_path) == "JUN_HAR_ARCQ_1204_ForgingFurnace", "the forge furnace's asset is in the data");
    if (it == d.population->assets.end()) return;
    spawns::Verdict why = spawns::Verdict::Generic;
    const spawns::OpenTemplate* open = d.generic->prop_template(it->second, &why);
    CHECK(open != nullptr, "the forge furnace is made, as a plain actor");
    if (!open) return;
    {
        emit::BunchWriter out;
        size_t bits = 0;
        std::vector<uint16_t> handles;
        const bool wrote = test_mailbox_write_block(open->actor_block().state, out, bits);
        CHECK(wrote && test_mailbox_block_handles(open->actor_block().state, out.data(), bits, handles), "the furnace template's actor block writes and reads back");
        CHECK(!handles.empty() && handles.back() <= 18, "the furnace template's actor block writes no property above handle 18, the last of the plain actor's layout");
        CHECK(open->actor_block().schema == schema::gen::find_class_schema("AActor") && open->actor_block().state.schema == open->actor_block().schema,
              "the furnace template's actor block reads with the plain actor's schema");
        CHECK(open->blocks.size() == 1, "the furnace has no interactable component to send: its Blueprint builds none");
    }
    // the class table is the game's parent-class data: the furnace is a child of the plain actor, a sparkly rock is a state machine's grandchild, the donor and the scaffold are state machines
    const std::string& furnace_path = it->second.archetype_path;
    CHECK(spawns::quest_object_native_class(furnace_path) == spawns::kPlainActorClass && !spawns::quest_object_derives_from(furnace_path, spawns::kStateMachineClass),
          "the forge furnace's Blueprint derives from the plain actor and not from the state machine");
    CHECK(spawns::quest_object_derives_from("/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_SparklyRock_Red.Default__CSQ_INT_DSP_SparklyRock_Red_C", spawns::kStateMachineClass) &&
              spawns::quest_object_parents("/Game/DesignAssets/Quests/SidequestAssets/CSQ_INTS_NEW/CSQ_INT_DSP_SparklyRock_Red.Default__CSQ_INT_DSP_SparklyRock_Red_C").find("Example_Despawning_Interactable_C") == 0,
          "a sparkly rock derives from the state machine through the Blueprint it is a child of");
    CHECK(spawns::quest_object_derives_from("/Game/DesignAssets/Node/ServiceBuildings/ServiceBuilding_Scaffolding.Default__ServiceBuilding_Scaffolding_C", spawns::kStateMachineClass),
          "the scaffold derives from the state machine");
    // a Blueprint the table has no row for is left out: its class is not known, so the recorded state machine's properties are not sent for it
    {
        content::NpcAssetRow unlisted = it->second;
        unlisted.guid += 1;
        unlisted.archetype_path = "/Game/DesignAssets/Quests/ArcQuestAssets/Unlisted/Unlisted_Prop.Default__Unlisted_Prop_C";
        spawns::Verdict v = spawns::Verdict::Generic;
        CHECK(d.generic->prop_template(unlisted, &v) == nullptr && v == spawns::Verdict::NotPawn, "a quest object whose class the data does not give is left out, not sent the state machine's properties");
    }

    // every quest object of the real data, found the way the world finds them (TemplateSource::find on each instance's assets): made from the template of its class, the actor block fits the class's layout
    const spawns::OpenTemplate* donor = nullptr;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        if (t.category != "prop" || t.blocks.size() != 2) continue;
        if (!donor || spawns::blueprint_leaf(t.archetype_path).rfind("SQ_0091_", 0) == 0) donor = &t;
    }
    CHECK(donor != nullptr, "the captured quest object that donates the state machine's blocks exists");
    if (!donor) return;
    const spawns::TemplateSource source{&captured, &*d.generic};
    std::set<std::pair<int64_t, int64_t>> seen;
    std::map<std::string, size_t> state_machines, plains, mailboxes, left_out;
    size_t checked = 0, refused = 0, unfit = 0, changed = 0, plain_wrong = 0;
    uint64_t seed = 0x51ed270b7a1c3d4eull;
    for (const auto& [instance_guid, instance] : d.population->instances) {
        for (const int64_t set_guid : instance.asset_sets) {
            const auto members = d.population->asset_sets.find(set_guid);
            if (members == d.population->asset_sets.end()) continue;
            for (const auto& [asset_guid, weight] : members->second) {
                const auto a = d.population->assets.find(asset_guid);
                if (a == d.population->assets.end() || !seen.insert({instance_guid, asset_guid}).second) continue;
                const content::NpcAssetRow& asset = a->second;
                const int64_t component = instance.interact_component != 0 ? instance.interact_component : asset.interact_component;
                if (!(d.generic->is_prop_component(component) || spawns::is_mailbox_path(asset.archetype_path)) || !test_in_quest_folder(asset.archetype_path)) continue;
                spawns::Verdict v = spawns::Verdict::Generic;
                bool is_generic = false;
                const spawns::OpenTemplate* t = source.find(asset, &is_generic, &v, &instance);
                if (!t) {
                    ++left_out[spawns::blueprint_leaf(asset.archetype_path)];
                    continue;
                }
                if (t->category != "prop" || t->board) continue;   // (a pawn of a quest folder, or a commission board: their own cases)
                const std::string leaf = spawns::blueprint_leaf(asset.archetype_path);
                const std::string_view native = spawns::quest_object_native_class(asset.archetype_path);
                ++checked;
                if (native == spawns::kPlainActorClass) ++plains[leaf];
                else if (native == spawns::kMailboxActorClass) ++mailboxes[leaf];
                else ++state_machines[leaf];
                spawns::DataSpawn s;
                s.x = test_briarmoor_x;
                s.y = test_briarmoor_y;
                s.z = 13691.0;
                s.level = 1;
                s.asset = &asset;
                s.instance = &instance;
                s.open = t;
                s.seed = seed++;
                std::string error;
                auto w = spawns::make_data_actor(s, mint, 60, 0.0, nullptr, error, &*d.objects);
                if (!w) {
                    ++refused;
                    std::printf("    %s (instance %lld) is refused: %s\n", leaf.c_str(), static_cast<long long>(instance_guid), error.c_str());
                    continue;
                }
                emit::BunchWriter out;
                size_t bits = 0;
                std::vector<uint16_t> handles;
                const bool fits = test_mailbox_write_block(w->actor.obj, out, bits) && test_mailbox_block_handles(w->actor.obj, out.data(), bits, handles) && !handles.empty() &&
                                  handles.back() <= test_layout_limit(asset.archetype_path, w->actor.obj);
                if (!fits) {
                    ++unfit;
                    std::printf("    %s (instance %lld): its actor block does not fit its class (last handle %u)\n", leaf.c_str(), static_cast<long long>(instance_guid), handles.empty() ? 0u : handles.back());
                }
                if (native == spawns::kPlainActorClass) {
                    size_t pos = 0;
                    const auto read = repl::read_rep_block(*schema::gen::find_class_schema("AActor"), out.data(), bits, pos, w->actor.obj.opts);
                    if (!(w->actor.subobjects.empty() && w->actor.obj.schema == schema::gen::find_class_schema("AActor") && read.has_value() && pos == bits && w->kind == world::ActorKind::Prop)) ++plain_wrong;
                } else if (native != spawns::kMailboxActorClass) {
                    // a state machine's child keeps the recorded open: the donor's blocks, as before
                    const bool as_recorded = t->blocks.size() == 2 && t->actor_block().state.state == donor->actor_block().state.state && t->blocks[1].name == donor->blocks[1].name &&
                                             t->blocks[1].checksum == donor->blocks[1].checksum && w->actor.subobjects.size() == 1;
                    if (!as_recorded) ++changed;
                }
            }
        }
    }
    const auto names = [](const std::map<std::string, size_t>& m) {
        std::string out;
        for (const auto& [leaf, n] : m) out += (out.empty() ? "" : ", ") + leaf + " " + std::to_string(n);
        return out.empty() ? std::string("none") : out;
    };
    size_t plain_objects = 0;
    for (const auto& [leaf, n] : plains) plain_objects += n;
    std::printf("    %zu quest objects of the data: %zu Blueprints that derive from the state machine, %zu Blueprints that are plain actors (%zu objects: %s), %zu mailbox Blueprint(s)\n", checked,
                state_machines.size(), plains.size(), plain_objects, names(plains).c_str(), mailboxes.size());
    CHECK(checked > 0 && !state_machines.empty() && !mailboxes.empty(), "the data has quest objects of the state machine's class and the warehouse mailbox");
    CHECK(left_out.empty(), "no quest object of the data is left out for want of a class");
    if (!left_out.empty()) std::printf("    left out: %s\n", names(left_out).c_str());
    CHECK(refused == 0, "every quest object of the data is made");
    CHECK(unfit == 0, "every quest object's actor block fits the layout of its class");
    CHECK(changed == 0, "every state machine's child keeps the recorded open, block for block");
    CHECK(plain_wrong == 0, "every plain actor is sent the actor's block alone, read with the actor's schema, and no component");
    CHECK(plains.size() == 2 && plains.count("JUN_HAR_ARCQ_1204_ForgingFurnace") == 1 && plains.count("JUN_HAR_ARCQ_1200_CorruptedFlora") == 1,
          "two Blueprints of the data are plain actors: the forge furnace and the corrupted flora");
}

/// The world's start on the real data, around Briarmoor Workshops: the forge furnace stands as a plain actor, and the log says so.
static void test_quest_objects_at_briarmoor(const content::ContentDb& db) {
    std::printf("the quest objects: the world's start at Briarmoor Workshops\n");
    const char* env_motion = std::getenv("AOC_NPC_MOTION");
    const std::string motion_path = env_motion && *env_motion ? env_motion : "dist/content/npc_motion.tsv";
    aoc::protocol::ServerGuidAllocator guids(60, 0x6ee87ee4u);
    PlayerWorld world(&db, "", bootstrap::GameStateMode::Tier2, 60, guids);
    std::string error;
    if (!world.load_blueprints(motion_path, error)) {
        CHECK(false, "the Blueprint table loads");
        std::printf("    %s\n", error.c_str());
        return;
    }
    spawns::AreaConfig area;
    area.center_x = test_briarmoor_x;
    area.center_y = test_briarmoor_y;
    area.radius_cm = 30000.0;
    std::ostringstream log;
    const auto sink = std::make_shared<spdlog::sinks::ostream_sink_mt>(log);
    spdlog::default_logger()->sinks().push_back(sink);
    const bool ok = world.load_area(area, error);
    spdlog::default_logger()->sinks().pop_back();
    CHECK(ok, "the area around Briarmoor Workshops loads");
    if (!ok) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    const spawns::AreaReport* report = world.area_report();
    CHECK(report && report->refused == 0, "no spawn is refused");
    if (!report) return;
    const spawns::PropRecipe* furnace = nullptr;
    for (const spawns::PropRecipe& r : report->props) {
        if (r.open && spawns::blueprint_leaf(r.open->archetype_path) == "JUN_HAR_ARCQ_1204_ForgingFurnace") furnace = &r;
    }
    CHECK(furnace != nullptr, "the forge furnace stands in the world");
    if (furnace) {
        const world::WorldActor* a = world.registry().find(furnace->actor);
        CHECK(a != nullptr && a->kind == world::ActorKind::Prop && a->actor.subobjects.empty(), "the furnace is a quest object with no component");
        if (a) {
            emit::BunchWriter out;
            size_t bits = 0;
            std::vector<uint16_t> handles;
            const bool wrote = test_mailbox_write_block(a->actor.obj, out, bits) && test_mailbox_block_handles(a->actor.obj, out.data(), bits, handles);
            CHECK(wrote && !handles.empty() && handles.back() <= 18, "the furnace's open writes no property above handle 18");
            CHECK(std::abs(a->x - -686633.7) <= 1.0 && std::abs(a->y - 573823.6) <= 1.0, "the furnace stands where the data puts it, 99 m from the workshops");
        }
    }
    size_t props = 0, unfit = 0;
    world.registry().for_each([&](const world::WorldActor& a) {
        if (a.kind != world::ActorKind::Prop) return;
        ++props;
        emit::BunchWriter out;
        size_t bits = 0;
        std::vector<uint16_t> handles;
        const bool fits = test_mailbox_write_block(a.actor.obj, out, bits) && test_mailbox_block_handles(a.actor.obj, out.data(), bits, handles) && !handles.empty() &&
                          handles.back() <= test_layout_limit(a.npc.archetype, a.actor.obj);
        if (!fits) ++unfit;
    });
    std::printf("    %zu quest objects around the workshops\n", props);
    CHECK(props > 0 && unfit == 0, "every quest object around the workshops is sent only the properties its class has");
    const std::string text = log.str();
    CHECK(text.find("quest objects sent as a plain actor") != std::string::npos && text.find("JUN_HAR_ARCQ_1204_ForgingFurnace 1") != std::string::npos,
          "the log names the furnace among the quest objects sent as a plain actor");
}
// ---- the stations made from a recorded one: the states the client's gate asks for (artisan t3-crafting, J6) --------------------------------

/// One input of a station's CurrentInputStates as its open holds it: the current and the cached interaction state (-1: the element does not carry the member) and whether it lists players.
struct test_input_state {
    int64_t current = -1, cached = -1;
    bool    players = false;
    bool    operator==(const test_input_state&) const = default;
};

static int64_t test_state_of(const repl::Value& v) {
    if (const int64_t* i = v.get_if<int64_t>()) return *i;
    if (const uint64_t* u = v.get_if<uint64_t>()) return static_cast<int64_t>(*u);
    return -2;
}

/// The inputs' states an open's interactable holds, read back with the class's schema; nullopt when the open has no interactable or the block does not name the array.
static std::optional<std::vector<test_input_state>> test_input_states(const spawns::OpenTemplate& t) {
    const int at = t.find("UInteractableComponent");
    if (at <= 0) return std::nullopt;
    const spawns::ParsedBlock& b = t.blocks[static_cast<size_t>(at)];
    if (!b.schema) return std::nullopt;
    const repl::Value* v = b.state.state.get(*b.schema, "CurrentInputStates");
    const auto* array = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!array) return std::nullopt;
    std::vector<test_input_state> out;
    for (const repl::ElementState& e : array->elements) {
        test_input_state s;
        if (const auto it = e.values.find(1); it != e.values.end()) s.current = test_state_of(it->second);
        if (const auto it = e.values.find(3); it != e.values.end()) s.cached = test_state_of(it->second);
        s.players = e.values.count(2) != 0 || e.values.count(4) != 0;
        out.push_back(s);
    }
    return out;
}

/// What retail sends for a station whose Blueprint sets no states: four inputs, each current state 1 (public), the first one's cached state 1 as well, no players listed.
static const std::vector<test_input_state> test_public_states = {{1, 1, false}, {1, -1, false}, {1, -1, false}, {1, -1, false}};

static bool test_is_station_blueprint(const std::string& path) {
    if (path.find("/Artisanship/") == std::string::npos) return false;
    const std::string leaf = spawns::blueprint_leaf(path);
    return leaf.rfind("CraftingStation_", 0) == 0 || leaf.rfind("ProcessingStation_", 0) == 0;
}

static void test_station_interaction_states(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the stations made from a recorded one: each opens with the four public interaction states the client's gate asks for; a recorded station's open is as it was\n");
    std::string error;
    const auto population = db.population_data(error);
    CHECK(population.has_value(), "the population chain loads");
    if (!population) return;
    std::map<std::string, const content::NpcAssetRow*> by_path;   // the station Blueprints of the data, once each
    for (const auto& [guid, a] : population->assets) {
        if (test_is_station_blueprint(a.archetype_path)) by_path.emplace(a.archetype_path, &a);
    }
    const auto asset_named = [&](const std::string& leaf) -> const content::NpcAssetRow* {
        for (const auto& [path, a] : by_path) {
            if (spawns::blueprint_leaf(path) == leaf) return a;
        }
        return nullptr;
    };
    // the recorded opens the stations are made from (the first of each family's Apprentice stations) and the recorded Weaponsmithing station whose states are the pattern
    const spawns::OpenTemplate *fast_donor = nullptr, *processing_donor = nullptr;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        if (t.category != "station" || t.blocks.size() != 4) continue;
        const std::string leaf = spawns::blueprint_leaf(t.archetype_path);
        if (leaf.size() < 3 || leaf.compare(leaf.size() - 3, 3, "_T2") != 0) continue;
        const bool processing = leaf.rfind("ProcessingStation_", 0) == 0;
        if (processing && !processing_donor) processing_donor = &t;
        if (!processing && !fast_donor) fast_donor = &t;
    }
    const content::NpcAssetRow* recorded = asset_named("CraftingStation_Weaponsmithing_T2");
    const spawns::OpenTemplate* weaponsmithing_t2 = recorded ? captured.template_for(recorded->archetype_path) : nullptr;
    CHECK(fast_donor && processing_donor && weaponsmithing_t2 && !by_path.empty(), "the recorded Apprentice stations and the data's station Blueprints are there");
    if (!fast_donor || !processing_donor || !weaponsmithing_t2 || by_path.empty()) return;
    const auto pattern = test_input_states(*weaponsmithing_t2);
    CHECK(pattern && *pattern == test_public_states, "the recorded Weaponsmithing station sends four public states, the first one's cached state as well: the pattern");
    CHECK(!test_input_states(*fast_donor).has_value(), "the recorded station the crafting stations are made from sends none (its Blueprint sets them)");

    // a recorded station's open, as it is before any station is made
    std::vector<std::pair<const spawns::OpenTemplate*, std::vector<repl::ObjectState>>> before;
    for (const spawns::OpenTemplate& t : captured.opens()) {
        if (t.category != "station") continue;
        std::vector<repl::ObjectState> states;
        for (const spawns::ParsedBlock& b : t.blocks) states.push_back(b.state);
        before.emplace_back(&t, std::move(states));
    }

    spawns::GenericNpcs generic(captured, nullptr, spawns::GenericConfig{});
    // the stations the owner named, and one of each kind that was dead on a client: a made station sends the public states, and nothing else of it differs from its donor's open
    const char* kNamed[] = {"CraftingStation_Weaponsmithing_T1", "CraftingStation_Weaponsmithing_T3", "CraftingStation_Weaponsmithing_T4", "CraftingStation_Scribing_T1", "CraftingStation_Scribing_T3",
                            "CraftingStation_Scribing_T4", "CraftingStation_Tailoring_T4", "CraftingStation_BefallenForge", "CraftingStation_GatheringTools_Mining_T1", "CraftingStation_GatheringTools_Fishing_T2"};
    for (const char* name : kNamed) {
        const content::NpcAssetRow* asset = asset_named(name);
        CHECK(asset != nullptr, (std::string(name) + " is a station Blueprint of the data").c_str());
        if (!asset) continue;
        spawns::Verdict why = spawns::Verdict::Generic;
        const spawns::OpenTemplate* made = generic.station_template(*asset, &why);
        CHECK(made != nullptr, (std::string(name) + " is made").c_str());
        if (!made) continue;
        const auto states = test_input_states(*made);
        CHECK(states && *states == test_public_states, (std::string("the made ") + name + " sends four public interaction states (the recorded Weaponsmithing station's)").c_str());
        std::set<std::string> others;
        for (size_t i = 0; i < made->blocks.size() && i < fast_donor->blocks.size(); ++i) {
            const std::set<std::string> d = differing(made->blocks[i].state, fast_donor->blocks[i].state);
            others.insert(d.begin(), d.end());
        }
        CHECK(made->blocks.size() == fast_donor->blocks.size() && others == std::set<std::string>{"CurrentInputStates"},
              (std::string("the made ") + name + " differs from its donor's open in the interaction states only").c_str());
    }

    // every station Blueprint of the data that no capture opened (crafting and processing): its made open carries four public states; a processing station keeps its donor's own
    size_t made_count = 0, carrying = 0, processing_made = 0, processing_kept = 0, captured_paths = 0;
    const auto donor_states = test_input_states(*processing_donor);
    for (const auto& [path, asset] : by_path) {
        if (captured.template_for(path)) {
            ++captured_paths;
            continue;
        }
        const spawns::OpenTemplate* made = generic.station_template(*asset);
        if (!made) continue;
        ++made_count;
        const auto states = test_input_states(*made);
        const bool processing = spawns::blueprint_leaf(path).rfind("ProcessingStation_", 0) == 0;
        if (processing) {
            ++processing_made;
            processing_kept += states && donor_states && *states == *donor_states ? 1 : 0;
        }
        bool all_public = states && states->size() == 4;
        for (size_t i = 0; all_public && i < states->size(); ++i) all_public = (*states)[i].current == 1 && !(*states)[i].players;
        carrying += all_public ? 1 : 0;
    }
    std::printf("    %zu station Blueprints made (%zu processing), %zu recorded ones\n", made_count, processing_made, captured_paths);
    CHECK(made_count > 60 && carrying == made_count, "every station Blueprint no capture opened is made with four public interaction states (nothing is dead)");
    CHECK(processing_made > 0 && processing_kept == processing_made, "a processing station keeps the states its donor's open carries");

    // the recorded stations are not touched: not their open, and not the donor the others are copied from
    size_t same = 0;
    for (const auto& [t, states] : before) {
        bool equal = states.size() == t->blocks.size();
        for (size_t i = 0; equal && i < states.size(); ++i) equal = differing(states[i], t->blocks[i].state).empty();
        same += equal ? 1 : 0;
    }
    CHECK(!before.empty() && same == before.size(), "every recorded station's open is what it was before the others were made");
    CHECK(!test_input_states(*fast_donor).has_value(), "the donor of the crafting stations still sends no states of its own");
    bool is_generic = true;
    const spawns::TemplateSource source{&captured, &generic};
    const spawns::OpenTemplate* found = recorded ? source.find(*recorded, &is_generic) : nullptr;
    CHECK(recorded && found == weaponsmithing_t2 && !is_generic, "a recorded station is made from its own open, as before");
}
// ~ Cyb | C.O.A ~

// ---- the open world's goblin camps: the camp at the 2nd Sword shows its props (City Nodes) ---------------------------------------------------------------

/// The 25 props of the PopulationSet RVR_Small_POIs_2nd_Sword_Goblin_Encampment, each worked out apart from worldd: the place and heading from content.db (the placement's origin and yaw turned onto the
/// set members' offsets), the data's height, and the baked landscape's height at the place from a reader of the extracted terrain of its own (to a tenth of a centimetre).  `mesh` is the object in the
/// Sotari structures' mesh folder.
struct OpenCampProp {
    const char* mesh;
    double      x, y, data_z, landscape_z, yaw;
};
static const OpenCampProp kSecondSwordProps[] = {
    {"Sotari_Prop_Totem", -937784.7, 611619.4, 15344.2, 15375.6, -60.0},
    {"Sotari_Prop_Totem", -937335.7, 612983.9, 15357.4, 15375.6, 20.0},
    {"Sotari_Prop_Totem", -935915.0, 614043.1, 15324.5, 15362.4, 20.0},
    {"Sotari_Prop_Totem", -935731.2, 612239.1, 15417.5, 15431.2, 0.0},
    {"Sotari_Prop_Totem", -935444.0, 609825.4, 15336.0, 15364.3, -110.0},
    {"Sotari_Prop_Totem", -935073.0, 607938.0, 15176.7, 15199.8, -40.0},
    {"Sotari_Prop_Totem", -934477.6, 613086.8, 15341.7, 15359.8, -40.0},
    {"Sotari_Prop_Banner", -937070.4, 610374.6, 15230.8, 15260.3, 0.0},
    {"Sotari_Tent01", -937331.1, 615490.1, 15411.3, 15438.2, 90.0},
    {"Sotari_Tent01", -936263.1, 608908.1, 15184.8, 15205.2, -90.0},
    {"Sotari_Tent01", -936089.6, 606577.7, 15125.6, 15141.6, 150.0},
    {"Sotari_Tent01", -935959.2, 604499.9, 15048.5, 15065.7, -70.0},
    {"Sotari_Tent01", -935583.6, 603522.6, 15058.9, 15074.9, -10.0},
    {"Sotari_Tent02", -939091.8, 610593.4, 15317.5, 15325.2, -40.0},
    {"Sotari_Tent02", -938697.3, 613790.9, 15247.1, 15260.6, -150.0},
    {"Sotari_Tent02", -938088.7, 611514.2, 15359.5, 15366.3, 110.0},
    {"Sotari_Tent02", -937557.5, 612911.2, 15371.2, 15362.9, 140.0},
    {"Sotari_Tent02", -936630.0, 615900.5, 15348.8, 15381.0, 0.0},
    {"Sotari_Tent02", -936114.9, 614152.5, 15366.0, 15371.3, 170.0},
    {"Sotari_Tent02", -935437.9, 612318.5, 15417.2, 15431.1, 150.0},
    {"Sotari_Tent02", -935311.1, 603276.2, 15088.2, 15087.8, -20.0},
    {"Sotari_Tent02", -935305.3, 611491.5, 15448.1, 15450.5, 60.0},
    {"Sotari_Tent02", -935204.6, 609984.7, 15378.0, 15379.6, 30.0},
    {"Sotari_Tent02", -935145.4, 607705.5, 15154.4, 15183.2, -80.0},
    {"Sotari_Tent02", -934473.3, 613293.8, 15346.7, 15344.4, 100.0},
};
static constexpr size_t kSecondSwordCount = sizeof(kSecondSwordProps) / sizeof(kSecondSwordProps[0]);
/// Where a player stands to look at the camp: 10.6 m from the nearest prop, on the baked landscape at 15,404.8 cm.
static constexpr double kSecondSwordStandX = -936785.0, kSecondSwordStandY = 611972.0;

/// One camp of the open Riverlands: its PopulationSet, its props by kind (the contract's table; the mix of the data), how many of them stand more than 1 m off the data's height, and the point a player is put
/// at to look at it (cm; the landscape's height there) with the number of props within 45 m of it.
struct OpenCamp {
    const char* set;
    size_t      props, tent01, tent01x2, tent02, leanto, tower, banner, totem;
    size_t      over_1m;
    double      stand_x, stand_y, stand_z;
    size_t      near_45;
    size_t      left_out;   // the points with no ground at all: no prop stands there
    bool        floor;      // the standing point is on a floor (a placed mesh's top), not on the landscape
};
static const OpenCamp kOpenCamps[] = {
    {"RVR_Small_POIs_2nd_Sword_Goblin_Encampment", 25, 5, 0, 12, 0, 0, 1, 7, 0, kSecondSwordStandX, kSecondSwordStandY, 15404.8, 20, 0, false},
    {"PopSet_Samias_Hope_North_Goblin_Props_01", 17, 4, 2, 4, 3, 4, 0, 0, 5, -733050, 590740, 13378.0, 10, 0, false},
    {"PopSet_Halcyon_West_Wilderness_Tents", 5, 5, 0, 0, 0, 0, 0, 0, 5, -1021592, 348305, 18743.0, 5, 0, false},
    {"RVR_Small_POIs_Jarraks_Throne_Goblin_Props", 26, 22, 0, 2, 0, 0, 2, 0, 5, -847154, 589338, 11876.0, 5, 0, false},
    {"RVR_Killing_Fields_Goblin_Destructible_Props", 20, 9, 0, 8, 2, 0, 0, 1, 4, -816625, 574919, 12568.0, 10, 0, false},
    {"RVR_Lake_Bountiful_Minotaur_Island", 13, 0, 13, 0, 0, 0, 0, 0, 0, -1178798, 736537, 10621.0, 7, 0, false},
    {"RVR_Steel_Bloom_Island_Minotaur_Camp_Props", 11, 0, 7, 0, 0, 0, 3, 1, 3, -765090, 397036, 16402.0, 6, 0, false},
    {"PopSet_Wilderness_Sephillion_West_Tents", 9, 9, 0, 0, 0, 0, 0, 0, 0, -1054402, 750884, 12129.0, 4, 0, false},
    {"RVR_Oakenbane_Goblin_Destructibles_Outer", 8, 2, 0, 2, 3, 0, 0, 1, 1, -556369, 614028, 12015.2, 6, 0, false},
    {"Ursine_Goblin_Lvl_15_Outskirts_Camp", 8, 6, 0, 0, 0, 0, 0, 2, 0, -901785, 434507, 12302.0, 5, 0, false},
    {"RVR_Cyclops_Altar_Destructibles", 7, 0, 5, 0, 0, 0, 2, 0, 1, -991957, 604172, 13277.0, 5, 0, false},
    {"RVR_Small_PoI_KyronDun_Destructibles", 7, 4, 0, 0, 0, 0, 0, 3, 0, -563247, 593420, 15331.0, 6, 0, false},
    {"RVR_Small_PoI_Minotaur_Titans_Ring_Destructibles", 7, 3, 0, 0, 0, 0, 0, 4, 0, -544927, 583965, 13745.0, 2, 0, false},
    {"RVR_Aelan_Ruins_Upper_Goblin_Destructibles", 47, 14, 0, 11, 0, 1, 9, 12, 2, -771517, 592336, 15819.4, 8, 0, false},
    {"RVR_AldricsMount_ThunderSteppesProps", 9, 0, 1, 0, 7, 0, 0, 1, 0, -944614, 539599, 27605.2, 5, 0, false},
    {"RVR_Citadel_Wilds_Goblin_Props", 13, 2, 0, 5, 0, 0, 4, 2, 0, -858373, 494439, 14371.2, 11, 0, false},
    {"RVR_Daragal_Goblin_Props", 28, 1, 0, 6, 0, 9, 1, 11, 0, -1068089, 656668, 12322.2, 24, 0, false},
    {"RVR_Hall_of_Judication_Destructibles", 31, 0, 0, 5, 5, 8, 0, 13, 2, -967895, 542024, 21404.4, 13, 0, true},
    {"RVR_Small_PoI_Goblin_Korra'Loch_Destructibles", 28, 5, 0, 3, 7, 1, 0, 12, 0, -709060, 521968, 12174.5, 14, 4, false},
};
static constexpr size_t kOpenCampCount = sizeof(kOpenCamps) / sizeof(kOpenCamps[0]);
static size_t open_camp_total_props() {
    size_t n = 0;
    for (const OpenCamp& c : kOpenCamps) n += c.props;
    return n;
}
/// The props that stand: the points of the camps less the ones with no ground.
static size_t open_camp_total_standing() {
    size_t n = 0;
    for (const OpenCamp& c : kOpenCamps) n += c.props - c.left_out;
    return n;
}
static size_t open_camp_total_over_1m() {
    size_t n = 0;
    for (const OpenCamp& c : kOpenCamps) n += c.over_1m;
    return n;
}
/// The kind of a camp prop by its asset: 0 Tent01, 1 Tent01 double size, 2 Tent02, 3 lean-to, 4 tower top, 5 banner, 6 totem; -1 for any other asset.
static int open_camp_kind(const std::string& asset_name) {
    if (asset_name == "Destructible_Sotari_Tent01") return 0;
    if (asset_name == "Destructible_Sotari_Tent01_scale_x2") return 1;
    if (asset_name == "Destructible_Sotari_Tent02") return 2;
    if (asset_name == "Destructible_Goblin_Tent01_LeanTo" || asset_name == "Destructible_Sotari_Tent01_Leanto") return 3;
    if (asset_name == "Destructible_Structure_Tower_Top") return 4;
    if (asset_name == "Destructible_Sotari_Prop_Banner") return 5;
    if (asset_name == "Destructible_Goblin_Totem") return 6;
    return -1;
}
static const char* open_camp_kind_name(int kind) {
    static const char* names[] = {"Tent01", "Tent01 double size", "Tent02", "lean-to", "tower top", "banner", "totem"};
    return kind >= 0 && kind < 7 ? names[kind] : "?";
}
/// The camp (index in kOpenCamps) of a set's record name; kOpenCampCount for none.
static size_t open_camp_of(const std::string& set_name) {
    for (size_t i = 0; i < kOpenCampCount; ++i) {
        if (set_name == kOpenCamps[i].set) return i;
    }
    return kOpenCampCount;
}

/// A prop the data puts in a camp, known from content.db alone: the set's placement turned onto the set members' offsets (spawns/population.h placement_points), the one mesh asset the member can be, and
/// the point's identity (the WorldSpawn, the set and the member's key).
struct OpenCampPoint {
    size_t                      camp = 0;
    const content::NpcAssetRow* asset = nullptr;
    double                      x = 0, y = 0, z = 0, yaw = 0;
    int64_t                     placement = 0, set = 0, key = 0;
};
/// Every mesh point of the camps' sets (kOpenCamps).  `problems` gets a line for a camp whose set name is not exactly one set of the data, and for a mesh point with more than one candidate asset.
static std::vector<OpenCampPoint> open_camp_points(const content::PopulationData& data, std::vector<std::string>* problems) {
    std::vector<OpenCampPoint> out;
    for (size_t c = 0; c < kOpenCampCount; ++c) {
        const content::NpcSetRow* set = nullptr;
        size_t named = 0;
        for (const auto& [guid, s] : data.sets) {
            if (s.name == kOpenCamps[c].set) {
                set = &s;
                ++named;
            }
        }
        if (named != 1) {
            problems->push_back(std::string(kOpenCamps[c].set) + " names " + std::to_string(named) + " sets of the data");
            continue;
        }
        for (const content::NpcPlacement& placement : data.placements) {
            if (placement.set != set->guid) continue;
            for (const spawns::Point& pt : spawns::placement_points(placement, *set)) {
                const auto inst = data.instances.find(pt.instance);
                if (inst == data.instances.end()) continue;
                std::vector<const content::NpcAssetRow*> candidates;
                for (const int64_t set_guid : inst->second.asset_sets) {
                    const auto as = data.asset_sets.find(set_guid);
                    if (as == data.asset_sets.end()) continue;
                    for (const auto& [asset_guid, weight] : as->second) {
                        const auto a = data.assets.find(asset_guid);
                        if (a != data.assets.end()) candidates.push_back(&a->second);
                    }
                }
                bool mesh = false;
                for (const content::NpcAssetRow* a : candidates) mesh = mesh || spawns::is_camp_prop_asset(*a);
                if (!mesh) continue;
                if (candidates.size() != 1) {
                    problems->push_back(std::string(kOpenCamps[c].set) + ": the mesh point " + std::to_string(pt.key) + " has " + std::to_string(candidates.size()) + " candidate assets");
                    continue;
                }
                out.push_back({c, candidates[0], pt.x, pt.y, pt.z, pt.yaw, placement.spawn, set->guid, pt.key});
            }
        }
    }
    return out;
}

/// The landscape and the placed collision meshes of the real area_geom.bin (the file the ground is built from), for the checks of what a player sees at a prop's foot: the landscape from the file's own
/// terrain grids (not the walking map's copy) and the vertical line through every placed mesh.  Read with the reader the navmesh builder uses (nav/nav_build.h).
struct OpenCampSolid {
    nav::Geometry                      geom;
    std::vector<std::array<double, 4>> box;   // per placement: the world rectangle (x0, y0, x1, y1) its mesh covers, cm
    std::vector<double>                det;   // per placement: the determinant of its matrix (a mirror turns the faces over)
    double                             read_ms = 0;
    struct Hit {
        std::string mesh;
        double      z = 0;
        bool        up = false;   // the face looks up (the top of a solid); else down (its underside)
    };
    struct Query {
        double x = 0, y = 0, z_lo = 0, z_hi = 0;
    };

    bool load(const std::string& path, std::string* error) {
        const auto t0 = std::chrono::steady_clock::now();
        if (!nav::read_geometry(path, &geom, nullptr, error)) return false;
        std::vector<std::array<double, 6>> mesh_box(geom.meshes.size());
        for (size_t i = 0; i < geom.meshes.size(); ++i) {
            const std::vector<float>& v = geom.meshes[i].v;
            std::array<double, 6> b = {1e30, 1e30, 1e30, -1e30, -1e30, -1e30};
            for (size_t k = 0; k + 2 < v.size(); k += 3) {
                for (size_t a = 0; a < 3; ++a) {
                    b[a] = std::min(b[a], static_cast<double>(v[k + a]));
                    b[3 + a] = std::max(b[3 + a], static_cast<double>(v[k + a]));
                }
            }
            mesh_box[i] = b;
        }
        box.assign(geom.placements.size(), {1.0, 1.0, -1.0, -1.0});
        det.assign(geom.placements.size(), 1.0);
        for (size_t p = 0; p < geom.placements.size(); ++p) {
            const nav::GeomPlacement& pl = geom.placements[p];
            const std::array<double, 6>& b = mesh_box[pl.mesh];
            double r[9];
            for (size_t i = 0; i < 9; ++i) r[i] = pl.r[i];
            det[p] = r[0] * (r[4] * r[8] - r[5] * r[7]) - r[1] * (r[3] * r[8] - r[5] * r[6]) + r[2] * (r[3] * r[7] - r[4] * r[6]);
            if (b[0] > b[3]) continue;   // (a mesh with no vertices)
            const double c[3] = {(b[0] + b[3]) * 0.5, (b[1] + b[4]) * 0.5, (b[2] + b[5]) * 0.5}, h[3] = {(b[3] - b[0]) * 0.5, (b[4] - b[1]) * 0.5, (b[5] - b[2]) * 0.5};
            double wc[2], wh[2];
            for (size_t a = 0; a < 2; ++a) {
                wc[a] = r[3 * a] * c[0] + r[3 * a + 1] * c[1] + r[3 * a + 2] * c[2] + pl.t[a];
                wh[a] = std::fabs(r[3 * a]) * h[0] + std::fabs(r[3 * a + 1]) * h[1] + std::fabs(r[3 * a + 2]) * h[2];
            }
            box[p] = {wc[0] - wh[0], wc[1] - wh[1], wc[0] + wh[0], wc[1] + wh[1]};
        }
        read_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return true;
    }

    /// The landscape's height at (x, y) from the file's terrain grids.
    bool terrain(double x, double y, double* z) const {
        for (const nav::TerrainGrid& g : geom.terrain) {
            if (g.height(x, y, z)) return true;
        }
        return false;
    }

    /// Every face of a placed mesh that the vertical line at (x, y) crosses between z_lo and z_hi, lowest first (a face on a shared edge, or one that lies in the plane of another, counts once).
    std::vector<std::vector<Hit>> scan(const std::vector<Query>& q) const {
        std::vector<std::vector<Hit>> out(q.size());
        std::vector<double> w;
        std::vector<size_t> qs;
        for (size_t p = 0; p < geom.placements.size(); ++p) {
            const std::array<double, 4>& b = box[p];
            qs.clear();
            for (size_t k = 0; k < q.size(); ++k) {
                if (q[k].x >= b[0] - 1 && q[k].x <= b[2] + 1 && q[k].y >= b[1] - 1 && q[k].y <= b[3] + 1) qs.push_back(k);
            }
            if (qs.empty()) continue;
            const nav::GeomPlacement& pl = geom.placements[p];
            const nav::GeomMesh& m = geom.meshes[pl.mesh];
            const size_t nv = m.v.size() / 3;
            w.resize(nv * 3);
            for (size_t i = 0; i < nv; ++i) {
                const double x = m.v[3 * i], y = m.v[3 * i + 1], z = m.v[3 * i + 2];
                for (size_t a = 0; a < 3; ++a) w[3 * i + a] = pl.r[3 * a] * x + pl.r[3 * a + 1] * y + pl.r[3 * a + 2] * z + pl.t[a];
            }
            const double sign = det[p] >= 0 ? 1.0 : -1.0;
            for (size_t t = 0; t + 2 < m.i.size(); t += 3) {
                const double* a = &w[3 * static_cast<size_t>(m.i[t])];
                const double* bb = &w[3 * static_cast<size_t>(m.i[t + 1])];
                const double* c = &w[3 * static_cast<size_t>(m.i[t + 2])];
                const double mnx = std::min({a[0], bb[0], c[0]}), mxx = std::max({a[0], bb[0], c[0]});
                const double mny = std::min({a[1], bb[1], c[1]}), mxy = std::max({a[1], bb[1], c[1]});
                for (const size_t k : qs) {
                    const double x = q[k].x, y = q[k].y;
                    if (x < mnx || x > mxx || y < mny || y > mxy) continue;
                    const double ux = bb[0] - a[0], uy = bb[1] - a[1], uz = bb[2] - a[2], vx = c[0] - a[0], vy = c[1] - a[1], vz = c[2] - a[2];
                    const double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
                    if (std::fabs(nz) <= 1e-9) continue;
                    const double d1 = (bb[0] - a[0]) * (y - a[1]) - (bb[1] - a[1]) * (x - a[0]);
                    const double d2 = (c[0] - bb[0]) * (y - bb[1]) - (c[1] - bb[1]) * (x - bb[0]);
                    const double d3 = (a[0] - c[0]) * (y - c[1]) - (a[1] - c[1]) * (x - c[0]);
                    if ((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0)) continue;   // (outside the triangle; its edges count as inside)
                    const double z = a[2] - (nx * (x - a[0]) + ny * (y - a[1])) / nz;
                    if (z < q[k].z_lo || z > q[k].z_hi) continue;
                    out[k].push_back({m.name, z, nz * sign > 0});
                }
            }
        }
        for (std::vector<Hit>& hits : out) {
            std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return a.z != b.z ? a.z < b.z : a.mesh < b.mesh; });
            std::vector<Hit> kept;
            for (const Hit& h : hits) {
                bool twin = false;
                for (const Hit& o : kept) twin = twin || (o.mesh == h.mesh && o.up == h.up && std::fabs(o.z - h.z) <= 0.002);
                if (!twin) kept.push_back(h);
            }
            hits = std::move(kept);
        }
        return out;
    }
};

/// A file of the content the test reads, beside the content.db it runs on.  A file that is not there is a failure of its test, never a skip.
static std::string open_camp_file(const char* name) {
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string db = env && *env ? env : AREA_CONTENT_DB_PATH;
    return (std::filesystem::path(db).parent_path() / name).string();
}

/// One world as worldd starts it, up to the point the test asks for.  Declared so that the allocator outlives the world.
struct OpenCampWorld {
    aoc::protocol::ServerGuidAllocator guids{60, 0x6ee87ee4u};
    std::unique_ptr<PlayerWorld>       world;
    std::string                        error;
};

/// The Riverlands as the live server loads them (the world's start hour, the filter on) with the open world's camps `props` on or off (what --no-camp-props switches), up to the end of load_area.
static bool load_open_camp_world(OpenCampWorld& w, const content::ContentDb& db, bool props) {
    w.world = std::make_unique<PlayerWorld>(&db, "", bootstrap::GameStateMode::Tier2, 60, w.guids);
    spawns::SpawnContext context;
    context.hour = 12.0;
    context.open_camp_props = props;
    w.world->set_spawn_context(context);
    if (!w.world->load_blueprints(open_camp_file("npc_motion.tsv"), w.error)) return false;
    return w.world->load_area(spawns::AreaConfig::riverlands(), w.error);
}

/// ... then the real ground (worldd's order: the area first, the ground after it).
static bool load_open_camp_ground(OpenCampWorld& w) { return w.world->load_ground(open_camp_file("area_nav.bin"), open_camp_file("npc_motion.tsv"), w.error); }

/// What an actor is, for a comparison of two worlds: every field a player or a test could tell it by.
struct OpenCampRow {
    uint64_t    id = 0;
    int         kind = 0;
    double      x = 0, y = 0, z = 0, yaw = 0;
    std::string name, archetype;
    int         level = 0;
    uint32_t    spawn_ref = 0;
    int64_t     asset = 0, instance = 0;
    bool operator==(const OpenCampRow& o) const {
        return std::tie(id, kind, x, y, z, yaw, name, archetype, level, spawn_ref, asset, instance) == std::tie(o.id, o.kind, o.x, o.y, o.z, o.yaw, o.name, o.archetype, o.level, o.spawn_ref, o.asset, o.instance);
    }
};

/// Every actor of the registry that is no camp prop, by id.
static std::vector<OpenCampRow> open_camp_rows(const world::ActorRegistry& registry) {
    std::vector<OpenCampRow> out;
    registry.for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::MeshProp) return;
        out.push_back({a.id, static_cast<int>(a.kind), a.x, a.y, a.z, a.yaw_degrees, a.npc.name, a.npc.archetype, a.npc.level, a.npc.spawn_ref, a.npc.asset_guid, a.npc.instance_guid});
    });
    std::sort(out.begin(), out.end(), [](const OpenCampRow& a, const OpenCampRow& b) { return a.id < b.id; });
    return out;
}

/// How many rows of two sorted lists differ (by id and by value), and the first of them for the message.
static size_t open_camp_row_diff(const std::vector<OpenCampRow>& a, const std::vector<OpenCampRow>& b, std::string* first) {
    size_t diff = 0, i = 0, j = 0;
    while (i < a.size() || j < b.size()) {
        const bool same_id = i < a.size() && j < b.size() && a[i].id == b[j].id;
        if (same_id && a[i] == b[j]) {
            ++i;
            ++j;
            continue;
        }
        if (diff == 0 && first) {
            const OpenCampRow& r = i < a.size() && (j >= b.size() || a[i].id <= b[j].id) ? a[i] : b[j];
            *first = "actor " + std::to_string(r.id) + " (" + r.name + ", kind " + std::to_string(r.kind) + ") at (" + std::to_string(r.x) + ", " + std::to_string(r.y) + ", " + std::to_string(r.z) + ")";
        }
        ++diff;
        if (same_id) {
            ++i;
            ++j;
        } else if (j >= b.size() || (i < a.size() && a[i].id < b[j].id)) {
            ++i;
        } else {
            ++j;
        }
    }
    return diff;
}

/// What the area report holds of a world, for the comparison of the world with the camps on and off.
struct OpenCampFacts {
    size_t data_npcs = 0, captured_npcs = 0, gatherables = 0, gm_vendors = 0, shrines_made = 0, recipes = 0, quest_objects = 0, refused = 0, duplicates = 0, camp_points = 0, registry = 0, mesh_props = 0;
    std::map<std::string, size_t> by_archetype;
    spawns::PopulationStats       pop;
    /// The creatures (and everything else with a recipe) the camps' own sets make, by the set's name: how many, and a hash of where and what they are.
    std::map<std::string, std::pair<size_t, uint64_t>> camp_creatures;
};
static OpenCampFacts open_camp_facts(const PlayerWorld& world) {
    OpenCampFacts f;
    const spawns::AreaReport& r = *world.area_report();
    f.data_npcs = r.data_npcs;
    f.captured_npcs = r.captured_npcs;
    f.gatherables = r.gatherables;
    f.gm_vendors = r.gm_vendors;
    f.shrines_made = r.shrines_made;
    f.recipes = r.recipes.size();
    f.quest_objects = r.props.size();
    f.refused = r.refused;
    f.duplicates = r.duplicates;
    f.camp_points = r.camp_props.size();
    f.registry = world.registry().size();
    f.mesh_props = world.registry().count(world::ActorKind::MeshProp);
    f.by_archetype = r.npcs_by_archetype;
    f.pop = r.population;
    if (r.data) {
        for (const spawns::SpawnRecipe& rec : r.recipes) {
            const auto it = r.data->sets.find(rec.spawn.set);
            if (it == r.data->sets.end() || open_camp_of(it->second.name) >= kOpenCampCount) continue;
            std::pair<size_t, uint64_t>& e = f.camp_creatures[it->second.name];
            ++e.first;
            uint64_t h = e.second ? e.second : 1469598103934665603ull;
            for (const uint64_t v : {std::bit_cast<uint64_t>(rec.spawn.x), std::bit_cast<uint64_t>(rec.spawn.y), std::bit_cast<uint64_t>(rec.spawn.z), std::bit_cast<uint64_t>(rec.spawn.yaw),
                                     static_cast<uint64_t>(rec.spawn.level), static_cast<uint64_t>(rec.spawn.asset ? rec.spawn.asset->guid : 0)}) {
                h ^= v;
                h *= 1099511628211ull;
            }
            e.second = h;
        }
    }
    return f;
}

/// One line of the difference between the filter's totals of two worlds.
struct OpenCampDelta {
    std::string field, key;
    long long   off = 0, on = 0;
};
static void open_camp_delta(std::vector<OpenCampDelta>& out, const std::string& field, const std::string& key, long long off, long long on) {
    if (off != on) out.push_back({field, key, off, on});
}
static void open_camp_delta_map(std::vector<OpenCampDelta>& out, const std::string& field, const std::map<std::string, size_t>& a, const std::map<std::string, size_t>& b) {
    std::set<std::string> keys;
    for (const auto& [k, n] : a) keys.insert(k);
    for (const auto& [k, n] : b) keys.insert(k);
    for (const std::string& k : keys) {
        const auto x = a.find(k), y = b.find(k);
        open_camp_delta(out, field, k, x == a.end() ? 0 : static_cast<long long>(x->second), y == b.end() ? 0 : static_cast<long long>(y->second));
    }
}
/// Every counter of the selection that differs between `off` and `on`.
static std::vector<OpenCampDelta> open_camp_pop_deltas(const spawns::PopulationStats& a, const spawns::PopulationStats& b) {
    std::vector<OpenCampDelta> out;
    const auto scalar = [&](const char* name, size_t x, size_t y) { open_camp_delta(out, name, "", static_cast<long long>(x), static_cast<long long>(y)); };
    scalar("placements", a.placements, b.placements);
    scalar("points_in_area", a.points_in_area, b.points_in_area);
    scalar("blacklisted", a.blacklisted, b.blacklisted);
    scalar("area_sets", a.area_sets, b.area_sets);
    scalar("area_points", a.area_points, b.area_points);
    scalar("area_spawned", a.area_spawned, b.area_spawned);
    scalar("generic_spawned", a.generic_spawned, b.generic_spawned);
    scalar("no_asset", a.no_asset, b.no_asset);
    scalar("no_template", a.no_template, b.no_template);
    scalar("spawned", a.spawned, b.spawned);
    scalar("camp_props", a.camp_props, b.camp_props);
    open_camp_delta_map(out, "by_archetype", a.by_archetype, b.by_archetype);
    open_camp_delta_map(out, "missing", a.missing, b.missing);
    open_camp_delta_map(out, "generic_by_archetype", a.generic_by_archetype, b.generic_by_archetype);
    open_camp_delta_map(out, "lost_props", a.lost_props, b.lost_props);
    open_camp_delta_map(out, "lost_excluded", a.lost_excluded, b.lost_excluded);
    std::map<std::string, size_t> za, zb, va, vb, fa, fb, ba, bb;
    for (const auto& [k, n] : a.by_zoi) za[std::to_string(k)] = n;
    for (const auto& [k, n] : b.by_zoi) zb[std::to_string(k)] = n;
    for (const auto& [k, n] : a.lost_by_verdict) va[spawns::verdict_name(k)] = n;
    for (const auto& [k, n] : b.lost_by_verdict) vb[spawns::verdict_name(k)] = n;
    for (const auto& [k, n] : a.filtered) fa[spawns::why_name(k)] = n;
    for (const auto& [k, n] : b.filtered) fb[spawns::why_name(k)] = n;
    for (const auto& [why, m] : a.filtered_by_blueprint) {
        for (const auto& [leaf, n] : m) ba[std::string(spawns::why_name(why)) + "/" + leaf] = n;
    }
    for (const auto& [why, m] : b.filtered_by_blueprint) {
        for (const auto& [leaf, n] : m) bb[std::string(spawns::why_name(why)) + "/" + leaf] = n;
    }
    open_camp_delta_map(out, "by_zoi", za, zb);
    open_camp_delta_map(out, "lost_by_verdict", va, vb);
    open_camp_delta_map(out, "filtered", fa, fb);
    open_camp_delta_map(out, "filtered_by_blueprint", ba, bb);
    return out;
}
/// The total change (on - off) of one field over its keys, and how many keys changed.
static long long open_camp_total(const std::vector<OpenCampDelta>& d, const std::string& field, size_t* keys = nullptr) {
    long long sum = 0;
    size_t n = 0;
    for (const OpenCampDelta& x : d) {
        if (x.field != field) continue;
        sum += x.on - x.off;
        ++n;
    }
    if (keys) *keys = n;
    return sum;
}

/// The leaf the selection counts an asset's Blueprint by ("Default__Sotari_Tent01_C" -> "Sotari_Tent01_C").
static std::string open_camp_leaf(const std::string& archetype_path) {
    std::string leaf = archetype_path.substr(archetype_path.rfind('.') == std::string::npos ? 0 : archetype_path.rfind('.') + 1);
    if (leaf.rfind("Default__", 0) == 0) leaf = leaf.substr(9);
    return leaf;
}

/// The counters of a selection over the mesh assets of the Sotari folder: how many points were dropped as a prop and how many as "no pawn".
static void open_camp_folder_losses(const content::PopulationData& data, const spawns::PopulationStats& pop, size_t* prop, size_t* no_pawn) {
    std::set<std::string> leaves;
    for (const auto& [guid, a] : data.assets) {
        if (spawns::is_camp_prop_asset(a)) leaves.insert(open_camp_leaf(a.archetype_path));
    }
    *prop = *no_pawn = 0;
    const auto it = pop.filtered_by_blueprint.find(spawns::Why::Prop);
    if (it != pop.filtered_by_blueprint.end()) {
        for (const auto& [leaf, n] : it->second) *prop += leaves.count(leaf) ? n : 0;
    }
    for (const auto& [leaf, n] : pop.lost_props) *no_pawn += leaves.count(leaf) ? n : 0;
}

/// The id every "[camp props]" open line of a log names, with how many lines name it.
static std::map<uint64_t, size_t> open_camp_opens_in(const std::string& log) {
    std::map<uint64_t, size_t> out;
    const std::string key = "[camp props] the open of the camp prop ";
    for (size_t at = log.find(key); at != std::string::npos; at = log.find(key, at + 1)) ++out[std::strtoull(log.c_str() + at + key.size(), nullptr, 10)];
    return out;
}

static size_t open_camp_lines_with(const std::string& log, const std::string& text) {
    size_t n = 0;
    for (size_t at = log.find(text); at != std::string::npos; at = log.find(text, at + 1)) ++n;
    return n;
}

/// A log of its own for the length of a scope: what the server says at info and debug while it runs.
struct OpenCampLog {
    std::ostringstream                  text;
    std::shared_ptr<spdlog::logger>     logger;
    std::shared_ptr<spdlog::logger>     previous;
    OpenCampLog() {
        logger = std::make_shared<spdlog::logger>("open_camp_props", std::make_shared<spdlog::sinks::ostream_sink_mt>(text));
        logger->set_level(spdlog::level::debug);
        previous = spdlog::default_logger();
        spdlog::set_default_logger(logger);
    }
    ~OpenCampLog() { spdlog::set_default_logger(previous); }
    std::string str() const { return text.str(); }
};

/// The selection's own rules, on the real records: the open world's context keeps the mesh assets of the listed set and nothing else; a town's context and the switches are as they were.
static void test_open_camp_filter(const content::PopulationData& data) {
    std::printf("the spawn filter: the open world's context keeps the mesh props of the listed camps only\n");
    const auto set_named = [&](const char* name) -> const content::NpcSetRow* {
        for (const auto& [guid, s] : data.sets) {
            if (s.name == name) return &s;
        }
        return nullptr;
    };
    const auto asset_named = [&](const char* name) -> const content::NpcAssetRow* {
        for (const auto& [guid, a] : data.assets) {
            if (a.name == name) return &a;
        }
        return nullptr;
    };
    const content::NpcSetRow* camp = set_named("RVR_Small_POIs_2nd_Sword_Goblin_Encampment");
    const content::NpcSetRow* sibling = set_named("RVR_Small_POIs_2nd_Sword_Goblin_Encampment_Pop");
    const content::NpcSetRow* jarraks = set_named("RVR_Small_POIs_Jarraks_Throne_Goblin_Props");
    const content::NpcSetRow* oakenbane = set_named("RVR_Oakenbane_Goblin_Destructibles_Front");
    const content::NpcSetRow* oakenbane_back = set_named("RVR_Oakenbane_Goblin_Destructibles_Back");
    const content::NpcAssetRow* tent = asset_named("Destructible_Sotari_Tent01");
    const content::NpcAssetRow* totem = asset_named("Destructible_Goblin_Totem");
    const content::NpcAssetRow* sign = asset_named("Destructible_Goblin_Sign");
    CHECK(camp && sibling && jarraks && oakenbane && oakenbane_back && tent && totem && sign,
          "the records the checks name are in the data (the 2nd Sword's set, its sibling set, Jarraks Throne's, Oakenbane Front's and Back's, a tent, a totem and the red banner)");
    if (!camp || !sibling || !jarraks || !oakenbane || !oakenbane_back || !tent || !totem || !sign) return;
    CHECK(camp->guid == 6064631431755661312ll && spawns::camp_props_in_set(camp->name) && spawns::camp_props_in_set(jarraks->name) && !spawns::camp_props_in_set(sibling->name) &&
              !spawns::camp_props_in_set(oakenbane->name) && !spawns::camp_props_in_set(oakenbane_back->name) && !spawns::camp_props_in_set(""),
          "the list names the camp at the 2nd Sword (the set of guid 6064631431755661312) and Jarraks Throne's by their record names, not the 2nd Sword's sibling set, not Oakenbane Front or Back");
    CHECK(spawns::is_camp_prop_asset(*tent) && spawns::is_camp_prop_asset(*totem) && !spawns::is_camp_prop_asset(*sign), "a tent and a totem are meshes of the Sotari folder, the red goblin banner is a Blueprint");
    spawns::SpawnContext open;
    open.open_camp_props = true;
    const spawns::SpawnFilter keeps(open, nullptr);
    CHECK(keeps.keeps_camp_prop(*tent, *camp) && keeps.keeps_camp_prop(*totem, *camp) && keeps.keeps_camp_prop(*tent, *jarraks) && keeps.keeps_camp_prop(*totem, *jarraks),
          "the open world's context keeps a tent and a totem of a listed camp");
    CHECK(!keeps.keeps_camp_prop(*sign, *camp) && !keeps.keeps_camp_prop(*sign, *jarraks), "... not a camp's red banner (no mesh)");
    CHECK(!keeps.keeps_camp_prop(*tent, *sibling) && !keeps.keeps_camp_prop(*tent, *oakenbane) && !keeps.keeps_camp_prop(*totem, *oakenbane) && !keeps.keeps_camp_prop(*tent, *oakenbane_back),
          "... and no mesh of an unlisted set: not the sibling set, not Oakenbane Front's or Back's");
    spawns::SpawnContext off = open;
    off.open_camp_props = false;
    CHECK(!spawns::SpawnFilter(off, nullptr).keeps_camp_prop(*tent, *camp), "with the switch off (--no-camp-props) nothing is kept");
    spawns::SpawnContext unfiltered = open;
    unfiltered.enabled = false;
    CHECK(!spawns::SpawnFilter(unfiltered, nullptr).keeps_camp_prop(*tent, *camp), "with the spawn filter off (--no-spawn-filter) nothing is kept");
    spawns::SpawnContext town;
    town.camp_props = true;
    const spawns::SpawnFilter towns(town, nullptr);
    CHECK(towns.keeps_camp_prop(*tent, *oakenbane) && towns.keeps_camp_prop(*tent, *camp) && !towns.keeps_camp_prop(*sign, *oakenbane),
          "a town's context (camp_props) keeps the meshes of every set of its layout, as before");
    spawns::NodeSite site;
    site.name = "Verra_RVR_Winstead";
    const spawns::SpawnContext node = spawns::node_spawn_context(open, site, {});
    spawns::NodeSite elsewhere;
    elsewhere.name = "Verra_RVR_Aela";
    const spawns::SpawnContext other = spawns::node_spawn_context(open, elsewhere, {});
    CHECK(node.camp_props && !node.open_camp_props && !other.camp_props && !other.open_camp_props && !spawns::SpawnFilter(other, nullptr).keeps_camp_prop(*tent, *camp),
          "a node's context never carries the open world's switch: Winstead's has its own list, another node's keeps nothing, even in a listed camp's set");
}

/// What the selection keeps of the whole Riverlands with every set allowed (a town's switch): the 319 points of the research, all of them in the nineteen listed camps, and none Oakenbane's (held by the
/// node level).  So the listed camps are every set whose mesh points pass the filter.
static void test_open_camp_selection(const content::PopulationData& data, const spawns::CapturedData& captured, PlayerWorld& world) {
    std::printf("the selection over the Riverlands: 319 mesh points pass the filter, all of them are the listed camps'\n");
    npc::MotionTable table;
    std::string error;
    CHECK(table.load(open_camp_file("npc_motion.tsv"), error), "the Blueprint table loads");
    const spawns::TemplateSource templates{&captured, world.generic_npcs(), nullptr};
    spawns::SpawnContext every;
    every.hour = 12.0;
    every.camp_props = true;   // (what a town's context has: every set)
    const spawns::SpawnFilter every_filter(every, &table);
    spawns::PopulationStats all_stats;
    const std::vector<spawns::DataSpawn> all = spawns::select_data_spawns(data, templates, spawns::AreaConfig::riverlands(), all_stats, &every_filter);
    std::map<std::string, size_t> by_set;
    for (const spawns::DataSpawn& s : all) {
        if (!s.camp_prop) continue;
        const auto it = data.sets.find(s.set);
        ++by_set[it == data.sets.end() ? std::string("?") : it->second.name];
    }
    std::printf("    with every set allowed %zu mesh points pass, in %zu sets\n", static_cast<size_t>(all_stats.camp_props), by_set.size());
    size_t in_camps = 0;
    for (const OpenCamp& c : kOpenCamps) in_camps += by_set[c.set];
    CHECK(all_stats.camp_props == 319 && in_camps == open_camp_total_props() && by_set["RVR_Small_POIs_Jarraks_Throne_Goblin_Props"] == 26 && by_set["RVR_Small_POIs_2nd_Sword_Goblin_Encampment"] == 25,
          "with every set allowed the selection keeps the research's 319 points of the Sotari meshes, and every one is a listed camp's (25 the 2nd Sword's, 26 Jarraks Throne's)");
    CHECK(by_set.count("RVR_Oakenbane_Goblin_Destructibles_Front") == 0 && by_set.count("RVR_Oakenbane_Goblin_Destructibles_Back") == 0,
          "... and none is Oakenbane Front's or Back's (held by the node level)");
    // the open world's own context keeps the listed camps' points and nothing else
    spawns::SpawnContext open;
    open.hour = 12.0;
    open.open_camp_props = true;
    const spawns::SpawnFilter open_filter(open, &table);
    spawns::PopulationStats open_stats;
    const std::vector<spawns::DataSpawn> kept = spawns::select_data_spawns(data, templates, spawns::AreaConfig::riverlands(), open_stats, &open_filter);
    size_t props = 0, in_listed = 0;
    std::map<std::string, size_t> kept_by_set;
    for (const spawns::DataSpawn& s : kept) {
        if (!s.camp_prop) continue;
        ++props;
        const auto it = data.sets.find(s.set);
        const std::string name = it == data.sets.end() ? std::string("?") : it->second.name;
        ++kept_by_set[name];
        in_listed += open_camp_of(name) < kOpenCampCount ? 1 : 0;
    }
    bool each_camp = true;
    for (const OpenCamp& c : kOpenCamps) each_camp = each_camp && kept_by_set[c.set] == c.props;
    CHECK(props == open_camp_total_props() && in_listed == props && open_stats.camp_props == props && each_camp,
          "the open world's context keeps exactly the listed camps' 319 points (each camp's own number), and no point of another set");
}

/// What the world holds once the props are on: 25 MeshProp actors, at the 25 places, on the landscape, the way the town's props are made.
static void test_open_camp_props_stand(PlayerWorld& world) {
    std::printf("the 2nd Sword's props stand on the real ground (the first camp's table, worked out apart from the server)\n");
    const world::ActorRegistry& registry = world.registry();
    const PlayerWorld::OpenCampProps& made = world.open_camp_props();
    size_t table_shown = 0, table_hidden = 0;
    for (const spawns::CampPropHeight& r : spawns::kCampPropHeights) (r.shown ? table_shown : table_hidden) += 1;
    CHECK(registry.count(world::ActorKind::MeshProp) == open_camp_total_standing() && made.actors.size() == open_camp_total_standing() && made.camps == kOpenCampCount &&
              made.on_surface == table_shown && made.left_out == table_hidden && made.on_ground == open_camp_total_standing() - table_shown && made.at_data_height == 0,
          "loading the Riverlands makes exactly 315 MeshProp actors, in 19 camps: 238 on the landscape, 77 on a ruin's floor, a rubble heap or a rock (the table's rows), none at the data's height, and 4 left out");
    std::map<std::string, size_t> by_mesh;
    std::set<uint64_t> used;
    size_t matched = 0, within_landscape = 0, within_data = 0, same_as_terrain = 0, same_open = 0;
    double worst_landscape = 0, worst_data = 0, worst_yaw = 0;
    std::printf("    %-18s %12s %12s %10s %10s %10s %10s\n", "mesh", "x", "y", "data z", "landscape", "stands at", "open z");
    for (const OpenCampProp& want : kSecondSwordProps) {
        const std::string mesh_path = std::string(spawns::kCampPropMeshFolder) + want.mesh + "." + want.mesh;
        const world::WorldActor* a = nullptr;
        for (const uint64_t id : made.actors) {
            const world::WorldActor* c = registry.find(id);
            if (!c || used.count(id) || c->npc.archetype != mesh_path || std::fabs(c->x - want.x) > 0.1 || std::fabs(c->y - want.y) > 0.1) continue;
            a = c;
            used.insert(id);
            break;
        }
        char msg[420];
        std::snprintf(msg, sizeof(msg), "%s at (%.1f, %.1f) has its prop", want.mesh, want.x, want.y);
        CHECK(a != nullptr, msg);
        if (!a) continue;
        ++matched;
        ++by_mesh[want.mesh];
        double terrain = 0;
        const bool have_terrain = world.nav()->terrain_height(a->x, a->y, &terrain);
        const double open_z = a->actor.open.spawn.location ? repl::dequantize_vector(*a->actor.open.spawn.location, 10).z : -1.0e18;
        std::printf("    %-18s %12.1f %12.1f %10.1f %10.1f %10.1f %10.1f\n", want.mesh, want.x, want.y, want.data_z, want.landscape_z, a->z, open_z);
        const double off_landscape = a->z - want.landscape_z, off_data = a->z - want.data_z;
        worst_landscape = std::max(worst_landscape, std::fabs(off_landscape));
        worst_data = std::max(worst_data, std::fabs(off_data));
        within_landscape += std::fabs(off_landscape) <= 0.5 ? 1 : 0;
        within_data += std::fabs(off_data) <= 40.0 ? 1 : 0;
        same_as_terrain += have_terrain && a->z == terrain ? 1 : 0;
        same_open += std::fabs(open_z - a->z) <= 0.1 ? 1 : 0;
        // (the data holds a heading as a float: -60 comes out a few millionths of a degree off, which the open's 16-bit heading does not show)
        worst_yaw = std::max(worst_yaw, std::fabs(a->yaw_degrees - want.yaw));
        const bool heading = std::fabs(a->yaw_degrees - want.yaw) <= 0.001 && a->actor.open.spawn.rotation && a->actor.open.spawn.rotation->pitch == 0 && a->actor.open.spawn.rotation->roll == 0 &&
                             a->actor.open.spawn.rotation->yaw == spawns::util::angle16(a->yaw_degrees) &&
                             std::abs(static_cast<int>(spawns::util::angle16(a->yaw_degrees)) - static_cast<int>(spawns::util::angle16(want.yaw))) <= 1;
        std::snprintf(msg, sizeof(msg), "%s at (%.1f, %.1f): on the landscape within 0.5 cm (%+.2f), within 40 cm of the data's height (%+.2f), the open at the actor's height, the data's heading %.0f, scale 1", want.mesh, want.x,
                      want.y, off_landscape, off_data, want.yaw);
        CHECK(std::fabs(off_landscape) <= 0.5 && std::fabs(off_data) <= 40.0 && std::fabs(open_z - a->z) <= 0.1 && heading && !a->actor.open.spawn.scale && a->kind == world::ActorKind::MeshProp,
              msg);
    }
    CHECK(matched == kSecondSwordCount && used.size() == kSecondSwordCount, "each of the 25 places has one prop and no prop stands twice");
    CHECK(by_mesh["Sotari_Tent01"] == 5 && by_mesh["Sotari_Tent02"] == 12 && by_mesh["Sotari_Prop_Banner"] == 1 && by_mesh["Sotari_Prop_Totem"] == 7, "5 tents, 12 bigger tents (Tent02), 1 banner and 7 totems");
    std::printf("    the most off the landscape %.2f cm, the most off the data's height %.2f cm, the most off the data's heading %.6f degrees\n", worst_landscape, worst_data, worst_yaw);
    CHECK(within_landscape == kSecondSwordCount && within_data == kSecondSwordCount && same_as_terrain == kSecondSwordCount && same_open == kSecondSwordCount,
          "all 25 stand on the baked landscape within 0.5 cm and within 40 cm of the data's height; actor and open agree");
    size_t all_in_registry = 0, no_controller = 0, no_ref = 0;
    for (const uint64_t id : made.actors) {
        const world::WorldActor* a = registry.find(id);
        all_in_registry += a ? 1 : 0;
        no_controller += a && a->npc.controller == 0 && a->npc.collision_cylinder == 0 && a->npc.interact_component == 0 ? 1 : 0;
        no_ref += a && a->npc.spawn_ref == 0 && a->prop.slot == 0 ? 1 : 0;
    }
    CHECK(all_in_registry == open_camp_total_standing() && no_controller == open_camp_total_standing() && no_ref == open_camp_total_standing(), "none has a controller, a collision cylinder, an interactable, a spawn reference or a recipe");
    CHECK(world.area_report()->recipes.size() == open_camp_facts(world).recipes && world.area_report()->camp_props.size() == open_camp_total_props() && world.area_report()->data_npcs + world.area_report()->captured_npcs +
              world.area_report()->gatherables + world.area_report()->gm_vendors + world.area_report()->shrines_made == world.area_report()->total(),
          "the area's report counts the 319 apart: they are in no NPC total and make no recipe");
}


/// The names the list is built from: each is exactly one set of the data, the server's list is this test's list, every mesh point of them has one candidate asset, and a mistyped or renamed name shows nothing.
static void test_open_camp_names(const std::vector<OpenCampPoint>& points, const std::vector<std::string>& problems) {
    std::printf("the open world's camps: the names, and what the data puts in each\n");
    for (const std::string& p : problems) std::printf("    %s\n", p.c_str());
    CHECK(problems.empty(), "each camp's name is exactly one set of the data, and each of their mesh points has exactly one candidate asset");
    const size_t listed = sizeof(spawns::kCampPropSets) / sizeof(spawns::kCampPropSets[0]);
    bool each_known = true, each_listed = true;
    for (const std::string_view n : spawns::kCampPropSets) each_known = each_known && open_camp_of(std::string(n)) < kOpenCampCount;
    for (const OpenCamp& c : kOpenCamps) each_listed = each_listed && spawns::camp_props_in_set(c.set);
    CHECK(listed == kOpenCampCount && each_known && each_listed, "the server's list of camps (spawns/camp_props.h kCampPropSets) is exactly this test's list of 19 camps: the same names, the same number");
    CHECK(!spawns::camp_props_in_set("RVR_Cyclops_Altar_Destructible") && !spawns::camp_props_in_set("rvr_cyclops_altar_destructibles") && !spawns::camp_props_in_set("RVR_Cyclops_Altar_Destructibles ") &&
              !spawns::camp_props_in_set("") && !spawns::camp_props_in_set("RVR_Oakenbane_Goblin_Destructibles_Front") && !spawns::camp_props_in_set("RVR_Oakenbane_Goblin_Destructibles_Back"),
          "a name with a letter missing, in another case, with a space after it, or empty is no camp (a mistyped name shows nothing, and the list-and-data check above fails on it); Oakenbane Front and Back are not on the list");
    size_t count[kOpenCampCount] = {}, kinds[kOpenCampCount][7] = {};
    for (const OpenCampPoint& p : points) {
        ++count[p.camp];
        const int k = open_camp_kind(p.asset->name);
        if (k >= 0) ++kinds[p.camp][k];
    }
    size_t total = 0;
    for (size_t c = 0; c < kOpenCampCount; ++c) {
        const OpenCamp& w = kOpenCamps[c];
        const size_t want[7] = {w.tent01, w.tent01x2, w.tent02, w.leanto, w.tower, w.banner, w.totem};
        bool mix = true;
        size_t sum = 0;
        for (size_t k = 0; k < 7; ++k) {
            mix = mix && kinds[c][k] == want[k];
            sum += kinds[c][k];
        }
        total += count[c];
        char msg[400];
        std::snprintf(msg, sizeof(msg), "%s: %zu props: %zu Tent01, %zu Tent01 double size, %zu Tent02, %zu lean-tos, %zu tower tops, %zu banners, %zu totems", w.set, count[c], kinds[c][0], kinds[c][1], kinds[c][2],
                      kinds[c][3], kinds[c][4], kinds[c][5], kinds[c][6]);
        CHECK(count[c] == w.props && sum == count[c] && mix, msg);
    }
    CHECK(total == open_camp_total_props() && points.size() == total && total == 319, "the data's mesh points of the camps are the contract's 319: all of them are of the seven kinds");
}

/// What a prop stands on, from the real area_geom.bin, by the rule of tools/capture/gen_camp_prop_heights.py (written again here, with this test's own reader): the highest up-facing surface (the landscape
/// and the placed meshes) between 60 cm under and 120 cm over the data's height at the prop's own place; none: the same at the four points 1 m around (the meshes only); none: the landscape, if it is not
/// more than 2 m under the data's height and not more than 10 m over it; else nothing.  A mesh top that is at or under the landscape (up to 0.5 cm over it) is not seen: it is the landscape.
struct OpenCampGround {
    enum Kind { Landscape, Mesh, None };
    Kind   kind = None;
    double z = 0;      // the ground's height (cm)
    double land = 0;   // the landscape of the file at the place
};
static std::vector<OpenCampGround> open_camp_grounds(const OpenCampSolid& solid, const std::vector<OpenCampPoint>& points) {
    std::vector<OpenCampSolid::Query> queries;
    for (const OpenCampPoint& p : points) {
        const double lo = p.z - 60.0, hi = p.z + 120.0;
        queries.push_back({p.x, p.y, lo, hi});
        queries.push_back({p.x + 100.0, p.y, lo, hi});
        queries.push_back({p.x - 100.0, p.y, lo, hi});
        queries.push_back({p.x, p.y + 100.0, lo, hi});
        queries.push_back({p.x, p.y - 100.0, lo, hi});
    }
    const std::vector<std::vector<OpenCampSolid::Hit>> hits = solid.scan(queries);
    std::vector<OpenCampGround> out(points.size());
    for (size_t i = 0; i < points.size(); ++i) {
        const OpenCampPoint& p = points[i];
        OpenCampGround& g = out[i];
        if (!solid.terrain(p.x, p.y, &g.land)) continue;
        const double lo = p.z - 60.0, hi = p.z + 120.0;
        double top = -1.0e30;
        for (const OpenCampSolid::Hit& h : hits[5 * i]) {
            if (h.up) top = std::max(top, h.z);
        }
        if (g.land >= lo && g.land <= hi) top = std::max(top, g.land);
        if (top < -1.0e29) {
            for (size_t k = 1; k < 5; ++k) {
                for (const OpenCampSolid::Hit& h : hits[5 * i + k]) {
                    if (h.up) top = std::max(top, h.z);
                }
            }
        }
        if (top > -1.0e29) {
            if (top <= g.land + 0.5) {
                g.kind = OpenCampGround::Landscape;
                g.z = g.land;
            } else {
                g.kind = OpenCampGround::Mesh;
                g.z = top;
            }
        } else if (g.land >= p.z - 200.0 && g.land <= p.z + 1000.0) {
            g.kind = OpenCampGround::Landscape;
            g.z = g.land;
        }
    }
    return out;
}

/// The table the server reads (spawns/camp_prop_heights.h) against the real area_geom.bin: every row is what the rule gives now (not stale), every point whose ground is not the landscape has its row (none
/// missing), no row is for a point that stands on the landscape (none not needed), and the points with no ground are rows that say so.
static void test_open_camp_table(const std::vector<OpenCampPoint>& points, const std::vector<OpenCampGround>& grounds) {
    std::printf("the heights table (spawns/camp_prop_heights.h) against the real area_geom.bin\n");
    size_t rows_mesh = 0, rows_none = 0;
    for (const spawns::CampPropHeight& r : spawns::kCampPropHeights) (r.shown ? rows_mesh : rows_none) += 1;
    size_t wanted_mesh = 0, wanted_none = 0, stale = 0, missing = 0, not_needed = 0, landscape = 0;
    std::set<std::tuple<int64_t, int64_t, int64_t>> used;
    for (size_t i = 0; i < points.size(); ++i) {
        const OpenCampPoint& p = points[i];
        const spawns::CampPropHeight* row = spawns::camp_prop_height(p.placement, p.set, p.key);
        if (row) used.insert({row->placement, row->set, row->key});
        switch (grounds[i].kind) {
        case OpenCampGround::Landscape:
            ++landscape;
            not_needed += row ? 1 : 0;
            break;
        case OpenCampGround::Mesh:
            ++wanted_mesh;
            missing += row ? 0 : 1;
            stale += row && (!row->shown || std::fabs(row->z - grounds[i].z) > 0.5) ? 1 : 0;
            break;
        case OpenCampGround::None:
            ++wanted_none;
            missing += row ? 0 : 1;
            stale += row && row->shown ? 1 : 0;
            break;
        }
    }
    const size_t strays = (sizeof(spawns::kCampPropHeights) / sizeof(spawns::kCampPropHeights[0])) - used.size();   // (a row no point of the camps has)
    std::printf("    %zu points: %zu on the landscape, %zu on a mesh, %zu with no ground; the table has %zu rows (%zu on a mesh, %zu left out): %zu stale, %zu missing, %zu not needed, %zu with no point\n",
                points.size(), landscape, wanted_mesh, wanted_none, rows_mesh + rows_none, rows_mesh, rows_none, stale, missing, not_needed, strays);
    CHECK(wanted_mesh == 77 && wanted_none == 4 && landscape == 238 && points.size() == 319,
          "of the 319 points, 77 stand on a ruin's floor, a rubble heap or a rock, 4 have no ground at all (the Korra'Loch totems that hang 75 to 118 m over it), and the other 238 stand on the landscape");
    CHECK(stale == 0 && missing == 0 && not_needed == 0 && strays == 0 && rows_mesh == wanted_mesh && rows_none == wanted_none,
          "the table is what the rule gives over the real area_geom.bin: no row is stale, none is missing, none is for a point that stands on the landscape, none is for a point of no camp, and the four with no ground are rows that say so");
    // the four left out, by name
    static const double kNoGround[4][2] = {{-710579.8, 534853.3}, {-705453.5, 530732.0}, {-698641.1, 538018.7}, {-698039.3, 536756.2}};
    size_t named = 0;
    for (size_t i = 0; i < points.size(); ++i) {
        if (grounds[i].kind != OpenCampGround::None) continue;
        for (const double* n : kNoGround) {
            named += std::fabs(points[i].x - n[0]) <= 0.1 && std::fabs(points[i].y - n[1]) <= 0.1 && points[i].asset->name == "Destructible_Goblin_Totem" &&
                             std::string(kOpenCamps[points[i].camp].set) == "RVR_Small_PoI_Goblin_Korra'Loch_Destructibles"
                         ? 1
                         : 0;
        }
    }
    CHECK(named == 4, "the four left out are the Korra'Loch totems at (-710579.8, 534853.3), (-705453.5, 530732.0), (-698641.1, 538018.7) and (-698039.3, 536756.2)");
}

/// Every prop of every camp, from content.db: where it must stand, what it is, its heading and scale, and the height it stands at (the rule's ground over the real area_geom.bin).
static void test_open_camp_props_all(PlayerWorld& world, const OpenCampSolid& solid, const std::vector<OpenCampPoint>& points, const std::vector<OpenCampGround>& grounds) {
    std::printf("every camp's props: the places, the kinds, the scales and the heights, each from content.db and area_geom.bin\n");
    const world::ActorRegistry& registry = world.registry();
    const PlayerWorld::OpenCampProps& made = world.open_camp_props();
    struct Stat {
        size_t found = 0, kinds[7] = {}, over = 0, above = 0, below = 0;
        double lo = 1e30, hi = -1e30;
    };
    std::vector<Stat> stats(kOpenCampCount);
    std::set<uint64_t> used;
    size_t standing = 0, left_out = 0, named = 0, on_terrain = 0, open_same = 0, headed = 0, scales_ok = 0, at_ground = 0, not_under = 0;
    double worst_up = 0, worst_down = 0;
    std::vector<std::string> over_lines;
    for (size_t i = 0; i < points.size(); ++i) {
        const OpenCampPoint& p = points[i];
        if (grounds[i].kind == OpenCampGround::None) {   // (no ground: no prop)
            ++left_out;
            continue;
        }
        ++standing;
        const world::WorldActor* a = nullptr;
        for (const uint64_t id : made.actors) {
            const world::WorldActor* c = registry.find(id);
            if (!c || used.count(id) || c->npc.archetype != p.asset->asset_ref || std::fabs(c->x - p.x) > 0.1 || std::fabs(c->y - p.y) > 0.1) continue;
            a = c;
            used.insert(id);
            break;
        }
        char msg[300];
        std::snprintf(msg, sizeof(msg), "%s: %s at (%.1f, %.1f) has its prop", kOpenCamps[p.camp].set, p.asset->name.c_str(), p.x, p.y);
        CHECK(a != nullptr, msg);
        if (!a) continue;
        Stat& s = stats[p.camp];
        ++s.found;
        const int kind = open_camp_kind(p.asset->name);
        if (kind >= 0) ++s.kinds[kind];
        named += a->npc.name == p.asset->name && a->kind == world::ActorKind::MeshProp ? 1 : 0;
        double terrain = 0;
        const bool have_terrain = world.nav()->terrain_height(a->x, a->y, &terrain);
        // on the landscape of the walking map to the bit where the ground is the landscape; at the table's height where it is a mesh's top
        on_terrain += grounds[i].kind == OpenCampGround::Landscape ? (have_terrain && a->z == terrain ? 1 : 0) : 1;
        at_ground += std::fabs(a->z - grounds[i].z) <= 0.5 ? 1 : 0;
        not_under += a->z >= grounds[i].land - 0.5 ? 1 : 0;   // (a prop is never under the landscape at its own place)
        const double open_z = a->actor.open.spawn.location ? repl::dequantize_vector(*a->actor.open.spawn.location, 10).z : -1.0e18;
        open_same += std::fabs(open_z - a->z) <= 0.1 ? 1 : 0;
        headed += std::fabs(a->yaw_degrees - p.yaw) <= 0.001 && a->actor.open.spawn.rotation && a->actor.open.spawn.rotation->yaw == spawns::util::angle16(a->yaw_degrees) ? 1 : 0;
        const auto& scale = a->actor.open.spawn.scale;
        const bool plain = p.asset->scale_min == 1.0 && p.asset->scale_max == 1.0;
        const bool scale_ok = plain ? !scale
                                    : (scale && p.asset->scale_max == p.asset->scale_min && scale->mode == repl::QuantVec::Mode::RawDouble &&
                                       std::bit_cast<double>(static_cast<uint64_t>(scale->x)) == p.asset->scale_min && std::bit_cast<double>(static_cast<uint64_t>(scale->y)) == p.asset->scale_min &&
                                       std::bit_cast<double>(static_cast<uint64_t>(scale->z)) == p.asset->scale_min);
        scales_ok += scale_ok ? 1 : 0;
        const double delta = a->z - p.z;   // the ground over the data's height
        s.lo = std::min(s.lo, delta);
        s.hi = std::max(s.hi, delta);
        if (std::fabs(delta) > 100.0) {
            ++s.over;
            ++(delta > 0 ? s.above : s.below);
            if (p.camp < 13) {
                worst_up = std::max(worst_up, delta);
                worst_down = std::min(worst_down, delta);
            }
            char line[400];
            std::snprintf(line, sizeof(line), "%s: %s at (%.1f, %.1f): data z %.1f, stands at %.1f (%+.1f cm)", kOpenCamps[p.camp].set, p.asset->name.c_str(), p.x, p.y, p.z, a->z, delta);
            over_lines.push_back(line);
        }
    }
    CHECK(standing == open_camp_total_standing() && left_out == 4 && used.size() == standing && made.actors.size() == standing,
          "each of the 315 places that has a ground has one prop and no prop stands twice or stands where the data has none; the four with no ground have none");
    CHECK(named == standing && open_same == standing && headed == standing && scales_ok == standing && on_terrain == standing,
          "each is the asset's mesh prop (MeshProp, the asset's name), with the open at the actor's height, the data's heading and the asset's scale (none for 1, 2 on three axes for the double tents), standing on the walking map's landscape where its ground is the landscape");
    CHECK(at_ground == standing && not_under == standing,
          "each stands within 0.5 cm of the ground the rule gives over area_geom.bin, and none stands under the landscape at its own place (more than 0.5 cm): a surface under the landscape is never seen");
    std::printf("    %-52s %5s  %-70s %9s %9s %5s\n", "camp", "props", "mix", "min", "max", "> 1 m");
    size_t over_total = 0, over_13 = 0, up_13 = 0, down_13 = 0;
    for (size_t c = 0; c < kOpenCampCount; ++c) {
        const Stat& s = stats[c];
        const OpenCamp& w = kOpenCamps[c];
        char mix[200] = "";
        for (size_t k = 0; k < 7; ++k) {
            if (s.kinds[k] == 0) continue;
            char one[60];
            std::snprintf(one, sizeof(one), "%s%zu %s", mix[0] ? ", " : "", s.kinds[k], open_camp_kind_name(static_cast<int>(k)));
            std::strncat(mix, one, sizeof(mix) - std::strlen(mix) - 1);
        }
        std::printf("    %-52s %5zu  %-70s %+9.1f %+9.1f %5zu\n", w.set, s.found, mix, s.lo, s.hi, s.over);
        char msg[300];
        std::snprintf(msg, sizeof(msg), "%s: %zu props stand, %zu of them more than 1 m off the data's height", w.set, w.props - w.left_out, w.over_1m);
        CHECK(s.found == w.props - w.left_out && s.over == w.over_1m, msg);
        over_total += s.over;
        if (c < 13) {
            over_13 += s.over;
            up_13 += s.above;
            down_13 += s.below;
        }
    }
    for (const std::string& l : over_lines) std::printf("    over 1 m: %s\n", l.c_str());
    std::printf("    %zu props stand more than 1 m off the data's height; in the first 13 camps %zu (%zu on the landscape above it, %zu on the landscape under it), the most up %.1f cm, the most down %.1f cm\n", over_total,
                over_13, up_13, down_13, worst_up, worst_down);
    CHECK(over_13 == 24 && up_13 == 23 && down_13 == 1 && over_total == open_camp_total_over_1m(),
          "in the 13 camps of the open Riverlands that are not on ruins, exactly 24 props stand more than 1 m off the data's height: Halcyon West 5, Samia's Hope 5, Jarraks Throne 5 (one of them 106.6 cm lower), Killing Fields 4, Steel Bloom 3, Cyclops Altar 1, Oakenbane Outer 1");
    CHECK(worst_up > 884.0 && worst_up < 885.0 && worst_down < -106.0 && worst_down > -107.0, "the most lifted is 8.85 m (Halcyon West), the one put down is 1.07 m (Jarraks Throne)");
    (void)solid;
}

/// What a player sees at each prop's foot and at each camp's standing point, read from the real area_geom.bin with a reader that is not the server's: the landscape under every prop, the solid things the
/// vertical line through the place crosses over the foot, the standing points, and the load.
static void test_open_camp_geometry(PlayerWorld& world, const OpenCampSolid& solid, const std::vector<OpenCampPoint>& points) {
    std::printf("what stands over the props' feet and the standing points: the real area_geom.bin\n");
    const world::ActorRegistry& registry = world.registry();
    struct Prop {
        const world::WorldActor* actor = nullptr;
        const OpenCampPoint*     point = nullptr;
        double                   land = 0;   // the landscape of the file under the place
    };
    std::vector<Prop> props;
    for (const uint64_t id : world.open_camp_props().actors) {
        const world::WorldActor* a = registry.find(id);
        const OpenCampPoint* point = nullptr;
        for (const OpenCampPoint& p : points) {
            if (a && std::fabs(a->x - p.x) <= 0.1 && std::fabs(a->y - p.y) <= 0.1 && a->npc.archetype == p.asset->asset_ref) point = &p;
        }
        if (a && point) props.push_back({a, point, 0.0});
    }
    CHECK(props.size() == open_camp_total_standing(), "every prop that stands is paired with its point of the data");
    size_t no_land = 0, under = 0;
    for (Prop& p : props) {
        double z = 0;
        if (!solid.terrain(p.actor->x, p.actor->y, &z)) {
            ++no_land;
            continue;
        }
        p.land = z;
        under += p.actor->z < z - 0.5 ? 1 : 0;
    }
    CHECK(no_land == 0 && under == 0, "the landscape of area_geom.bin is under every prop, and no prop's ground lies under it (more than 0.5 cm) at its own place");

    // the vertical line through every prop's place, and through every standing point
    std::vector<OpenCampSolid::Query> queries;
    for (const Prop& p : props) queries.push_back({p.actor->x, p.actor->y, p.actor->z - 400.0, p.actor->z + 3000.0});
    for (size_t c = 0; c < kOpenCampCount; ++c) queries.push_back({kOpenCamps[c].stand_x, kOpenCamps[c].stand_y, kOpenCamps[c].stand_z - 100.0, kOpenCamps[c].stand_z + 4000.0});
    const auto t0 = std::chrono::steady_clock::now();
    const std::vector<std::vector<OpenCampSolid::Hit>> hits = solid.scan(queries);
    std::printf("    %zu vertical lines through the placed meshes in %s\n", queries.size(), ms_since(t0).c_str());

    // The solid things over a prop's ground.  Between 20 cm and 2 m over it: only the ones the game's own placement puts there (named below).  Between its ground and 20 cm: no top that faces up.
    struct Named {
        const char* camp;
        const char* asset;
        double      x, y;
    };
    static const Named kNamed[] = {
        {"RVR_Killing_Fields_Goblin_Destructible_Props", "Destructible_Sotari_Tent02", -817872.5, 572160.8},
        {"RVR_Aelan_Ruins_Upper_Goblin_Destructibles", "Destructible_Sotari_Prop_Banner", -785498.7, 603692.5},
        {"RVR_Aelan_Ruins_Upper_Goblin_Destructibles", "Destructible_Sotari_Prop_Banner", -785486.5, 602338.3},
        {"RVR_Aelan_Ruins_Upper_Goblin_Destructibles", "Destructible_Sotari_Tent01", -788937.5, 586690.1},
        {"RVR_Daragal_Goblin_Props", "Destructible_Goblin_Totem", -1071989.8, 657515.2},
        {"RVR_Hall_of_Judication_Destructibles", "Destructible_Goblin_Totem", -975765.0, 544887.7},
    };
    size_t in_band = 0, named_found = 0, up_low = 0, over_2m_first13 = 0, over_2m_all = 0;
    bool killing_named = false;
    std::vector<std::string> over_lines;
    for (size_t i = 0; i < props.size(); ++i) {
        const Prop& p = props[i];
        const double ground = p.actor->z;
        bool band = false;
        double lowest_over = 1e30;
        for (const OpenCampSolid::Hit& h : hits[i]) {
            const double d = h.z - ground;
            if (d > 20.0 && d <= 200.0) band = true;
            if (d > 200.0) lowest_over = std::min(lowest_over, d);
            if (h.up && d > 0.5 && d <= 20.0) {
                ++up_low;
                std::printf("    an up-facing top %.1f cm over the ground of the %s at (%.1f, %.1f) of %s: %s\n", d, p.point->asset->name.c_str(), p.actor->x, p.actor->y, kOpenCamps[p.point->camp].set,
                            h.mesh.c_str());
            }
        }
        if (lowest_over < 1e29) {
            ++over_2m_all;
            over_2m_first13 += p.point->camp < 13 ? 1 : 0;
            char line[300];
            std::snprintf(line, sizeof(line), "the %s at (%.1f, %.1f) of %s has a solid %.1f cm over its ground", p.point->asset->name.c_str(), p.actor->x, p.actor->y, kOpenCamps[p.point->camp].set, lowest_over);
            over_lines.push_back(line);
        }
        if (!band) continue;
        ++in_band;
        bool is_named = false;
        for (const Named& n : kNamed) {
            const bool here = std::fabs(p.actor->x - n.x) <= 0.1 && std::fabs(p.actor->y - n.y) <= 0.1 && p.point->asset->name == n.asset && std::string(kOpenCamps[p.point->camp].set) == n.camp;
            is_named = is_named || here;
            if (here) ++named_found;
        }
        std::printf("    solid between 20 cm and 2 m over the ground of the %s at (%.1f, %.1f) of %s%s:\n", p.point->asset->name.c_str(), p.actor->x, p.actor->y, kOpenCamps[p.point->camp].set, is_named ? "" : " (NOT NAMED)");
        bool boulder = false, log_bottom = false, log_top = false;
        for (const OpenCampSolid::Hit& h : hits[i]) {
            const double d = h.z - ground;
            if (d < -20.0 || d > 300.0) continue;
            std::printf("        %+8.1f cm %-4s %s\n", d, h.up ? "up" : "down", h.mesh.c_str());
            boulder = boulder || (h.up && std::fabs(d - 43.6) <= 1.0 && h.mesh.find("S_Riverlands_RockFormation_3") != std::string::npos);
            log_bottom = log_bottom || (!h.up && std::fabs(d - 115.7) <= 1.0 && h.mesh.find("Palisadelog_6") != std::string::npos);
            log_top = log_top || (h.up && std::fabs(d - 216.0) <= 1.0 && h.mesh.find("Palisadelog_6") != std::string::npos);
        }
        if (std::string(kOpenCamps[p.point->camp].set) == "RVR_Killing_Fields_Goblin_Destructible_Props") killing_named = boulder && log_bottom && log_top;
    }
    for (const std::string& l : over_lines) std::printf("    over 2 m: %s\n", l.c_str());
    CHECK(in_band == sizeof(kNamed) / sizeof(kNamed[0]) && named_found == in_band,
          "nothing solid is between 20 cm and 2 m over the ground of any prop but six, which the game's own placement puts there: the Killing Fields Tent02 (a boulder and a palisade log), two Aelan banners in planters, an Aelan tent under an oak, a Daragal totem in a hay pile and the Hall of Judication totem in the rubble");
    CHECK(killing_named, "the Killing Fields tent at (-817872.5, 572160.8) has the boulder S_Riverlands_RockFormation_3 (its top 43.6 cm over its ground) and the log Palisadelog_6 (115.7 to 216.0 cm) through it");
    CHECK(up_low == 0, "no top that faces up lies between a prop's ground and 20 cm over it (the ground is the highest surface there)");
    CHECK(over_2m_first13 == 6, "in the 13 camps that are not on ruins six props have a solid over them above 2 m: the Killing Fields tent's palisade log, four Lake Bountiful tents under a cliff and an Oakenbane Outer lean-to under a rock");
    std::printf("    %zu props in all have a solid over them above 2 m\n", over_2m_all);

    // the standing points: the ground there, 10 m from every prop, the props within 45 m, nothing solid within 10 m above
    std::printf("    %-52s %10s %10s %9s %9s %8s %7s %s\n", "standing point of", "x", "y", "ground z", "landscape", "nearest", "<= 45 m", "lowest solid over the ground");
    for (size_t c = 0; c < kOpenCampCount; ++c) {
        const OpenCamp& w = kOpenCamps[c];
        double land = 0;
        solid.terrain(w.stand_x, w.stand_y, &land);
        double nearest = 1e30;
        size_t near45 = 0;
        for (const Prop& p : props) {
            const double d = std::hypot(p.actor->x - w.stand_x, p.actor->y - w.stand_y);
            nearest = std::min(nearest, d);
            near45 += d <= 4500.0 ? 1 : 0;
        }
        double lowest = 1e30;
        bool surface = false;
        size_t up_over = 0;
        for (const OpenCampSolid::Hit& h : hits[props.size() + c]) {
            const double d = h.z - w.stand_z;
            if (h.up && std::fabs(d) <= 1.0) surface = true;
            if (d > 20.0) lowest = std::min(lowest, d);
            up_over += h.up && d > 1.0 && d <= 20.0 ? 1 : 0;
        }
        const bool ground_ok = w.floor ? (surface && up_over == 0) : (std::fabs(land - w.stand_z) <= 1.0 && up_over == 0);
        std::printf("    %-52s %10.0f %10.0f %9.1f %9.1f %7.1fm %7zu %s\n", w.set, w.stand_x, w.stand_y, w.stand_z, land, nearest / 100.0, near45, lowest < 1e29 ? (std::to_string(lowest) + " cm").c_str() : "none within 40 m");
        char msg[400];
        std::snprintf(msg, sizeof(msg), "%s: the standing point is on %s at %.1f, at least 10 m from every prop, with %zu props within 45 m and nothing solid within 10 m above it", w.set,
                      w.floor ? "the floor" : "the landscape", w.stand_z, w.near_45);
        CHECK(ground_ok && nearest >= 1000.0 && near45 == w.near_45 && lowest > 1000.0, msg);
    }

    // the load: the most props within 150 m and within 350 m of any one place
    size_t best150 = 0, best350 = 0;
    const OpenCampPoint* at150 = nullptr;
    const OpenCampPoint* at350 = nullptr;
    for (const Prop& p : props) {
        size_t n150 = 0, n350 = 0;
        for (const Prop& q : props) {
            const double d = std::hypot(p.actor->x - q.actor->x, p.actor->y - q.actor->y);
            n150 += d <= 15000.0 ? 1 : 0;
            n350 += d <= 35000.0 ? 1 : 0;
        }
        if (n150 > best150) {
            best150 = n150;
            at150 = p.point;
        }
        if (n350 > best350) {
            best350 = n350;
            at350 = p.point;
        }
    }
    std::printf("    the most props within 150 m of one place: %zu (%s); within 350 m: %zu (%s)\n", best150, at150 ? kOpenCamps[at150->camp].set : "-", best350, at350 ? kOpenCamps[at350->camp].set : "-");
    CHECK(best150 == 38 && best350 == 58, "the most props within 150 m of any one place is 38 (Hall of Judication) and within 350 m 58 (Aelan Ruins Upper)");
}

/// A connection at the 2nd Sword's camp.
static void test_open_camp_view(PlayerWorld& world) {
    namespace conn = aoc::protocol::conn;
    std::printf("a player at the camp: the 25 opens, once each; away and back\n");
    OpenCampLog log;
    std::vector<uint64_t> props;   // (the 2nd Sword's own 25: the other camps are more than 500 m away)
    for (const uint64_t id : world.open_camp_props().actors) {
        const world::WorldActor* a = world.registry().find(id);
        for (const OpenCampProp& want : kSecondSwordProps) {
            if (a && std::fabs(a->x - want.x) <= 0.1 && std::fabs(a->y - want.y) <= 0.1) props.push_back(id);
        }
    }
    const conn::OuterHeader outer{0x500c7696u, 0, 5};
    const conn::CustomField cf{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d};
    const Clock::time_point t0{std::chrono::seconds(5000)};
    Connection server{ConnectionConfig{outer, cf, 14265, 15870}, t0};
    fake::Client client{outer, cf, 14265, 15870};
    ActorView::Config config;
    config.player_id = 7;
    config.player_name = "Tester";
    ActorView view(world.registry(), config, [](uint32_t i) { return i >= 3 && i <= 6; });
    Clock::time_point t = t0;
    double px = kSecondSwordStandX, py = kSecondSwordStandY;
    const auto pass = [&] {
        t += std::chrono::milliseconds(60);
        view.tick(server, px, py, t);
        for (const auto& pkt : server.flush(t)) (void)client.receive(pkt);
        for (const auto& pkt : client.packets({})) server.receive(pkt, t);
        for (const AckEvent& e : server.take_ack_events()) view.on_ack(e);
    };
    const auto awake = [&] {
        size_t n = 0;
        for (const uint64_t id : props) n += view.state_of(id) == world::ClientState::Awake ? 1 : 0;
        return n;
    };
    const auto open_channels = [&] {
        size_t n = 0;
        for (const uint64_t id : props) n += view.channel_of(id) != 0 ? 1 : 0;
        return n;
    };
    for (int i = 0; i < 800 && awake() < props.size(); ++i) pass();
    for (int i = 0; i < 40; ++i) pass();   // (the open's parts arrive over a few passes)
    CHECK(props.size() == kSecondSwordCount && awake() == props.size() && open_channels() == props.size(), "a connection at the standing point (10.6 m from the nearest prop) has all 25 props awake, each on a channel of its own");
    std::map<uint64_t, size_t> opens = open_camp_opens_in(log.str());
    size_t once = 0;
    for (const uint64_t id : props) once += opens[id] == 1 ? 1 : 0;
    CHECK(once == props.size() && opens.size() == props.size(), "...it was sent 25 camp prop opens, each prop once, and no other prop's");
    // a minute of the world's time and a respawn pass leave them alone
    std::map<uint64_t, std::array<double, 4>> before;
    std::map<uint64_t, uint32_t> versions;
    for (const uint64_t id : props) {
        const world::WorldActor* a = world.registry().find(id);
        before[id] = {a->x, a->y, a->z, a->yaw_degrees};
        versions[id] = a->version;
    }
    world.tick_world(1.0);
    world.tick_world(61.0);
    CHECK(world.respawn_npc(0, 61.0) == 0 && world.respawn_npc(static_cast<uint32_t>(world.area_report()->recipes.size() + 1), 61.0) == 0, "a respawn pass for the reference a prop has (none) and for one past the recipes makes nothing");
    size_t still = 0;
    for (const uint64_t id : props) {
        const world::WorldActor* a = world.registry().find(id);
        still += a && before[id] == std::array<double, 4>{a->x, a->y, a->z, a->yaw_degrees} && a->version == versions[id] ? 1 : 0;
    }
    for (int i = 0; i < 40; ++i) pass();
    opens = open_camp_opens_in(log.str());
    once = 0;
    for (const uint64_t id : props) once += opens[id] == 1 ? 1 : 0;
    CHECK(world.registry().count(world::ActorKind::MeshProp) == open_camp_total_standing() && still == props.size() && once == props.size() && awake() == props.size(),
          "after a minute of world time and a respawn pass the 25 stand where they stood, untouched (same version), and none was opened again while the player stood");
    // 400 m away: every one closes
    const size_t closes_before = view.stats().closes_relevancy + view.stats().closes_dormancy;
    px += 40000.0;
    for (int i = 0; i < 800 && open_channels() > 0; ++i) pass();
    for (int i = 0; i < 20; ++i) pass();
    std::printf("    walking 400 m away closed %zu channels in all (relevancy and dormancy closes)\n", view.stats().closes_relevancy + view.stats().closes_dormancy - closes_before);
    CHECK(open_channels() == 0 && awake() == 0, "400 m away all 25 are closed: no channel, none awake");
    opens = open_camp_opens_in(log.str());
    once = 0;
    for (const uint64_t id : props) once += opens[id] == 1 ? 1 : 0;
    CHECK(once == props.size(), "...and the walk away sent no open of a prop");
    // and back: each opens again, once
    px = kSecondSwordStandX;
    for (int i = 0; i < 800 && awake() < props.size(); ++i) pass();
    for (int i = 0; i < 40; ++i) pass();
    opens = open_camp_opens_in(log.str());
    size_t twice = 0;
    for (const uint64_t id : props) twice += opens[id] == 2 ? 1 : 0;
    CHECK(awake() == props.size() && open_channels() == props.size() && twice == props.size() && world.registry().count(world::ActorKind::MeshProp) == open_camp_total_standing(),
          "back at the camp all 25 open again, once more each (two opens in all), and the registry still holds the same props");
}

/// The open world's camps on the real Riverlands and the real ground, with the camps off and with them on, side by side.
static void test_open_camp_props(const content::ContentDb& db, const spawns::CapturedData& captured) {
    std::printf("the open world's camps: 315 props in 19 camps on the real Riverlands and the real ground (%s)\n", open_camp_file("area_nav.bin").c_str());
    {
        std::ifstream nav(open_camp_file("area_nav.bin"), std::ios::binary);
        CHECK(nav.good(), "the real ground (area_nav.bin) is there: these checks never skip");
        if (!nav.good()) return;
    }
    // ---- the world with the camps off (--no-camp-props): the world as it was
    std::vector<OpenCampRow> off_area_rows, off_ground_rows;
    OpenCampFacts off_area_facts, off_ground_facts;
    std::string off_area_ms;   // how long the area took to load with the camps off
    size_t off_folder_prop = 0, off_folder_no_pawn = 0;
    {
        OpenCampWorld off;
        const auto t0 = std::chrono::steady_clock::now();
        const bool loaded = load_open_camp_world(off, db, false);
        off_area_ms = ms_since(t0);
        CHECK(loaded, "the Riverlands load with the camps off");
        if (!loaded) {
            std::printf("    %s\n", off.error.c_str());
            return;
        }
        std::printf("    loaded in %s: %s\n", ms_since(t0).c_str(), off.world->area_report()->describe().c_str());
        off_area_rows = open_camp_rows(off.world->registry());
        off_area_facts = open_camp_facts(*off.world);
        open_camp_folder_losses(*off.world->area_report()->data, off_area_facts.pop, &off_folder_prop, &off_folder_no_pawn);
        const bool grounded = load_open_camp_ground(off);
        CHECK(grounded, "the real ground loads (camps off)");
        if (!grounded) {
            std::printf("    %s\n", off.error.c_str());
            return;
        }
        OpenCampLog log;
        const size_t made = off.world->start_open_camp_props();
        CHECK(made == 0 && off.world->open_camp_props().actors.empty() && off.world->registry().count(world::ActorKind::MeshProp) == 0 && off.world->area_report()->camp_props.empty() &&
                  off_area_facts.pop.camp_props == 0 && open_camp_lines_with(log.str(), "open-world camp prop") == 0,
              "with the camps off the area keeps no prop point, the step makes none and says nothing, and the registry holds no MeshProp: 0 props");
        off_ground_rows = open_camp_rows(off.world->registry());
        off_ground_facts = open_camp_facts(*off.world);
    }
    // anchors from the research: with the camps off 199 mesh points are dropped as a prop and 120 find no pawn (the live server's start log says the same)
    std::printf("    with the camps off: %zu mesh points dropped as a prop, %zu with no pawn\n", off_folder_prop, off_folder_no_pawn);
    CHECK(off_folder_prop == 199 && off_folder_no_pawn == 120, "with the camps off the selection drops 199 mesh points as a prop and 120 as no pawn, as the live start log does");

    // ---- the camps on, with no ground file: the data's height stays, and the start says so once
    std::vector<OpenCampDelta> deltas;
    {
        OpenCampWorld bare;
        const bool loaded = load_open_camp_world(bare, db, true);
        CHECK(loaded, "the Riverlands load with the camps on");
        if (!loaded) {
            std::printf("    %s\n", bare.error.c_str());
            return;
        }
        PlayerWorld& world = *bare.world;
        const std::vector<OpenCampRow> rows = open_camp_rows(world.registry());
        std::string first;
        const size_t diff = open_camp_row_diff(off_area_rows, rows, &first);
        std::printf("    the area as loaded: %zu actors with the camps off, %zu with them on, %zu of them differ%s%s\n", off_area_rows.size(), rows.size(), diff, first.empty() ? "" : "; the first: ", first.c_str());
        CHECK(diff == 0 && rows.size() == off_area_rows.size(), "nothing else moves: after the area loads, every actor (id, kind, place, heading, name, Blueprint, level, references) is the same with the camps on and off");
        const OpenCampFacts facts = open_camp_facts(world);
        CHECK(facts.registry == off_area_facts.registry && facts.mesh_props == 0 && facts.camp_points == open_camp_total_props() && facts.data_npcs == off_area_facts.data_npcs &&
                  facts.captured_npcs == off_area_facts.captured_npcs && facts.gatherables == off_area_facts.gatherables && facts.gm_vendors == off_area_facts.gm_vendors &&
                  facts.shrines_made == off_area_facts.shrines_made && facts.recipes == off_area_facts.recipes && facts.quest_objects == off_area_facts.quest_objects &&
                  facts.refused == off_area_facts.refused && facts.duplicates == off_area_facts.duplicates && facts.by_archetype == off_area_facts.by_archetype,
              "...and the report's totals are the same: NPCs from the data, captured NPCs, resource nodes, GM vendors, Embersprings, recipes, quest objects, duplicates and the NPCs by type");
        {
            std::string creatures;
            for (const auto& [name, e] : facts.camp_creatures) creatures += (creatures.empty() ? "" : ", ") + name + " " + std::to_string(e.first);
            std::printf("    what the camps' own sets make besides props (the same with the camps off): %s\n", creatures.c_str());
            CHECK(facts.camp_creatures == off_area_facts.camp_creatures && !facts.camp_creatures.empty(),
                  "creatures of the mixed camps: the minotaur, cyclops, goblin and wolf points of the 19 camps' own sets are the same number, at the same places, with the same Blueprints and levels as with the camps off");
        }
        std::vector<std::string> bare_problems;
        const std::vector<OpenCampPoint> bare_points = open_camp_points(*world.area_report()->data, &bare_problems);
        size_t tagged = 0, untagged = 0;   // the points whose asset the filter dropped as a prop, and the ones that found no pawn
        for (const OpenCampPoint& p : bare_points) {
            const bool prop = std::find(p.asset->tags.begin(), p.asset->tags.end(), "npc.type.prop") != p.asset->tags.end();
            ++(prop ? tagged : untagged);
        }
        std::printf("    of the %zu mesh points, %zu were dropped as a prop and %zu as no pawn\n", bare_points.size(), tagged, untagged);
        deltas = open_camp_pop_deltas(off_area_facts.pop, facts.pop);
        for (const OpenCampDelta& d : deltas) std::printf("    the selection's %s%s%s: %lld -> %lld\n", d.field.c_str(), d.key.empty() ? "" : " / ", d.key.c_str(), d.off, d.on);
        size_t keys = 0;
        const std::string prop_why = spawns::why_name(spawns::Why::Prop), not_pawn = spawns::verdict_name(spawns::Verdict::NotPawn);
        std::set<std::string> fields;
        for (const OpenCampDelta& d : deltas) fields.insert(d.field);
        CHECK(fields == std::set<std::string>({"camp_props", "filtered", "filtered_by_blueprint", "lost_by_verdict", "lost_props", "missing", "no_template"}),
              "the selection's counters that change are these seven and no other (by_archetype, spawned, the zones, the generic NPCs and every other total are the same)");
        const long long t = static_cast<long long>(tagged), u = static_cast<long long>(untagged);
        char totals[400];
        std::snprintf(totals, sizeof(totals), "the filter's totals change by exactly %lld (dropped as a prop) and %lld (no pawn) and nothing else, and the %zu are counted as camp props", t, u, open_camp_total_props());
        CHECK(bare_problems.empty() && tagged + untagged == open_camp_total_props() && tagged > 0 && untagged > 0 && open_camp_total(deltas, "camp_props") == static_cast<long long>(open_camp_total_props()) &&
                  open_camp_total(deltas, "filtered", &keys) == -t && keys == 1 && open_camp_total(deltas, "filtered_by_blueprint") == -t && open_camp_total(deltas, "no_template") == -u &&
                  open_camp_total(deltas, "lost_by_verdict", &keys) == -u && keys == 1 && open_camp_total(deltas, "lost_props") == -u && open_camp_total(deltas, "missing") == -u,
              totals);
        bool only_prop = true;
        for (const OpenCampDelta& d : deltas) {
            if (d.field == "filtered") only_prop = only_prop && d.key == prop_why;
            if (d.field == "lost_by_verdict") only_prop = only_prop && d.key == not_pawn;
            if (d.field == "filtered_by_blueprint") only_prop = only_prop && d.key.rfind(prop_why + "/", 0) == 0 && d.on < d.off;
        }
        CHECK(only_prop, "...the first number comes off the 'a prop' reason and the second off 'a Blueprint that is no pawn', and no Blueprint's count goes up");
        size_t on_prop = 0, on_no_pawn = 0;
        open_camp_folder_losses(*world.area_report()->data, facts.pop, &on_prop, &on_no_pawn);
        CHECK(on_prop == 199 - tagged && on_no_pawn == 120 - untagged && tagged == 199 && untagged == 120,
              "with the camps on no mesh point is dropped as a prop (199 less the camps' 199) or for want of a pawn (120 less the camps' 120): all of them are the 19 camps' (Oakenbane Front and Back are held by the node level)");
        // the camps on and no ground: the step makes the props at the data's height and says so once
        OpenCampLog log;
        const size_t made = world.start_open_camp_props();
        const std::string text = log.str();
        size_t rows_shown = 0, rows_hidden = 0;
        for (const spawns::CampPropHeight& r : spawns::kCampPropHeights) (r.shown ? rows_shown : rows_hidden) += 1;
        const size_t standing = open_camp_total_standing();
        CHECK(made == standing && world.open_camp_props().on_ground == 0 && world.open_camp_props().on_surface == rows_shown && world.open_camp_props().at_data_height == standing - rows_shown &&
                  world.open_camp_props().left_out == rows_hidden && world.registry().count(world::ActorKind::MeshProp) == standing,
              "with no ground the 315 are made all the same: the 77 that stand on a ruin or a rock at the table's height, the other 238 at the data's height, and 4 are left out");
        size_t at_expected = 0;
        for (const uint64_t id : world.open_camp_props().actors) {
            const world::WorldActor* a = world.registry().find(id);
            for (const OpenCampPoint& p : bare_points) {
                if (!a || std::fabs(a->x - p.x) > 0.1 || std::fabs(a->y - p.y) > 0.1) continue;
                const spawns::CampPropHeight* row = spawns::camp_prop_height(p.placement, p.set, p.key);
                if (std::fabs(a->z - (row ? row->z : p.z)) <= 0.1) ++at_expected;
                break;
            }
        }
        CHECK(at_expected == standing, "...each at its data's own height (to the data's tenth of a centimetre), or at its row's");
        char no_ground[200];
        std::snprintf(no_ground, sizeof(no_ground), "no ground at %zu of the %zu open-world camp props: they keep the height the data gives them", standing - rows_shown, standing);
        CHECK(open_camp_lines_with(text, no_ground) == 1 && open_camp_lines_with(text, "315 open-world camp props stand in 19 camps") == 1,
              "the start log says once that the camp props without a row keep the data's height, and once that 315 stand in 19 camps");
        CHECK(world.start_open_camp_props() == 0 && world.registry().count(world::ActorKind::MeshProp) == standing, "the step runs once: a second call makes nothing");
    }

    // ---- the camps on, the real ground
    OpenCampWorld on;
    const auto t_on = std::chrono::steady_clock::now();
    const bool on_area = load_open_camp_world(on, db, true);
    const std::string on_area_ms = ms_since(t_on);
    const bool on_ground = on_area && load_open_camp_ground(on);
    std::printf("    with the camps on the area loaded in %s (with the camps off: %s), and the ground after it in %s\n", on_area_ms.c_str(), off_area_ms.c_str(), ms_since(t_on).c_str());
    CHECK(on_area && on_ground, "the Riverlands and the real ground load with the camps on, in worldd's order (the area first, the ground after)");
    if (!on.world || !on.world->nav()) {
        std::printf("    %s\n", on.error.c_str());
        return;
    }
    PlayerWorld& world = *on.world;
    CHECK(world.area_report() && world.area_report()->data, "the population data is there");
    if (!world.area_report() || !world.area_report()->data) return;
    const content::PopulationData& data = *world.area_report()->data;
    std::vector<std::string> problems;
    const std::vector<OpenCampPoint> points = open_camp_points(data, &problems);
    CHECK(world.registry().count(world::ActorKind::MeshProp) == 0 && world.area_report()->camp_props.size() == open_camp_total_props(),
          "after the ground is loaded the registry still has no prop: the 319 points wait for the step that stands them on the ground (the start order puts the ground after the area)");
    // the real area_geom.bin: the landscape and the placed meshes, the ground each prop has by the rule, and the table the server reads against it
    OpenCampSolid solid;
    {
        std::string geom_error;
        const bool geom_ok = solid.load(open_camp_file("area_geom.bin"), &geom_error);
        CHECK(geom_ok, "area_geom.bin reads (it is there and whole: this never skips)");
        if (!geom_ok) {
            std::printf("    %s\n", geom_error.c_str());
            return;
        }
        std::printf("    area_geom.bin: %zu terrain grids, %zu meshes, %zu placements, read and indexed in %.0f ms\n", solid.geom.terrain.size(), solid.geom.meshes.size(), solid.geom.placements.size(), solid.read_ms);
    }
    const auto t_rule = std::chrono::steady_clock::now();
    const std::vector<OpenCampGround> grounds = open_camp_grounds(solid, points);
    std::printf("    the rule's ground for the %zu points (%zu vertical lines) in %s\n", points.size(), points.size() * 5, ms_since(t_rule).c_str());
    test_open_camp_table(points, grounds);
    {
        OpenCampLog log;
        const auto t_step = std::chrono::steady_clock::now();
        const size_t made = world.start_open_camp_props();
        std::printf("    the step took %s\n", ms_since(t_step).c_str());
        const std::string text = log.str();
        CHECK(made == open_camp_total_standing(), "the step makes the 315 props");
        std::map<int64_t, std::pair<std::string, size_t>> by_guid;
        size_t on_rows = 0, hidden = 0;
        for (const OpenCampPoint& p : points) {
            const spawns::CampPropHeight* row = spawns::camp_prop_height(p.placement, p.set, p.key);
            if (row && !row->shown) {
                ++hidden;
                continue;
            }
            on_rows += row ? 1 : 0;
            by_guid[p.set].first = kOpenCamps[p.camp].set;
            ++by_guid[p.set].second;
        }
        std::string names;
        for (const auto& [guid, e] : by_guid) names += (names.empty() ? "" : ", ") + e.first + " " + std::to_string(e.second);
        const std::string line = "[people] 315 open-world camp props stand in 19 camps (" + names + "): " + std::to_string(open_camp_total_standing() - on_rows) + " on the ground under their place, " +
                                 std::to_string(on_rows) + " on a ruin or a rock, 0 at the data's height; " + std::to_string(hidden) + " left out (no surface to stand on)";
        CHECK(open_camp_lines_with(text, line) == 1 && open_camp_lines_with(text, "no ground at") == 0 && open_camp_lines_with(text, "open-world camp prop") == 1 && on_rows == 77 && hidden == 4,
              "the start log says once: 315 open-world camp props stand in 19 camps, each camp with its number, 238 on the ground, 77 on a ruin or a rock, 4 left out");
        const size_t at = text.find("[people] 315 open-world");
        std::printf("    the start log line: %s\n", at == std::string::npos ? "(none)" : text.substr(at, text.find('\n', at) - at).c_str());
        CHECK(world.start_open_camp_props() == 0 && world.registry().count(world::ActorKind::MeshProp) == open_camp_total_standing(), "a second call makes nothing");
    }
    const std::vector<OpenCampRow> rows = open_camp_rows(world.registry());
    std::string first;
    const size_t diff = open_camp_row_diff(off_ground_rows, rows, &first);
    std::printf("    the world on the ground: %zu actors with the camps off, %zu with them on (the 315 props are %zu more), %zu non-prop actors differ%s%s\n", off_ground_facts.registry,
                world.registry().size(), world.registry().size() - rows.size(), diff, first.empty() ? "" : "; the first: ", first.c_str());
    CHECK(diff == 0 && rows.size() == off_ground_rows.size() && world.registry().size() == off_ground_facts.registry + open_camp_total_standing(),
          "nothing else moves: on the ground, every actor but the 315 props (id, kind, place, heading, name, Blueprint, level, references) is the same with the camps on and off");
    CHECK(open_camp_facts(world).camp_creatures == off_ground_facts.camp_creatures, "the creatures of the camps' own sets are the same with the ground too (number, places, Blueprints, levels)");
    test_open_camp_names(points, problems);
    test_open_camp_props_stand(world);
    test_open_camp_props_all(world, solid, points, grounds);
    test_open_camp_geometry(world, solid, points);
    test_open_camp_filter(data);
    test_open_camp_selection(data, captured, world);
    // the camps that are not listed: no prop at Oakenbane Front and Back (the game's own data shows them at a higher node level)
    {
        struct Unlisted {
            const char* set;
            size_t      points;
        };
        static const Unlisted unlisted[] = {{"RVR_Oakenbane_Goblin_Destructibles_Front", 42}, {"RVR_Oakenbane_Goblin_Destructibles_Back", 125}};
        const auto points_of = [&](const char* set_name) {
            std::vector<spawns::Point> out;
            for (const auto& [guid, s] : data.sets) {
                if (s.name != set_name) continue;
                for (const content::NpcPlacement& p : data.placements) {
                    if (p.set != guid) continue;
                    for (const spawns::Point& pt : spawns::placement_points(p, s)) {
                        const auto inst = data.instances.find(pt.instance);
                        if (inst == data.instances.end()) continue;
                        bool mesh = false;
                        for (const int64_t set_guid : inst->second.asset_sets) {
                            const auto as = data.asset_sets.find(set_guid);
                            if (as == data.asset_sets.end()) continue;
                            for (const auto& [asset_guid, weight] : as->second) {
                                const auto a = data.assets.find(asset_guid);
                                mesh = mesh || (a != data.assets.end() && spawns::is_camp_prop_asset(a->second));
                            }
                        }
                        if (mesh) out.push_back(pt);
                    }
                }
            }
            return out;
        };
        size_t counts_ok = 0, near_prop = 0, total_points = 0;
        for (const Unlisted& u : unlisted) {
            const std::vector<spawns::Point> camp = points_of(u.set);
            counts_ok += camp.size() == u.points ? 1 : 0;
            total_points += camp.size();
            for (const spawns::Point& pt : camp) {
                std::vector<uint64_t> ids;
                world.registry().query(pt.x, pt.y, 100.0, ids);
                for (const uint64_t id : ids) near_prop += world.registry().find(id)->kind == world::ActorKind::MeshProp ? 1 : 0;
            }
        }
        std::printf("    Oakenbane Front and Back have %zu mesh points in all\n", total_points);
        CHECK(counts_ok == sizeof(unlisted) / sizeof(unlisted[0]) && near_prop == 0,
              "no prop of Oakenbane Front or Back is made: none within a metre of Front's 42 mesh points or Back's 125 (held by the node level)");
    }
    test_open_camp_view(world);
}

int main() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : AREA_CONTENT_DB_PATH;
    std::string error;
    auto db = content::ContentDb::open(path, error);
    if (!db) {
        std::printf("  [FAIL] content.db %s does not open: %s\n", path.c_str(), error.c_str());
        return 2;
    }
    std::printf("content.db %s (contentc version %s)\n", path.c_str(), db->meta().contentc_version.c_str());
    const auto t0 = std::chrono::steady_clock::now();
    auto captured = spawns::CapturedData::load(error);
    if (!captured) {
        std::printf("  [FAIL] the captured spawns do not load: %s\n", error.c_str());
        return 2;
    }
    std::printf("the captured spawns parsed in %s\n", ms_since(t0).c_str());
    test_captured(*captured);
    test_instances(*captured);
    test_names_and_references(*captured);
    test_population(*db, *captured);
    test_mailbox_spawns(*db, *captured);
    test_mailbox_fallback(*db, *captured);
    test_mailbox_without_object_data(*db, *captured);
    test_mailbox_open_properties(*db, *captured);
    test_mailbox_allowlist(*db, *captured);
    test_quest_props_unchanged(*db, *captured);
    test_quest_object_classes(*db, *captured);
    test_quest_objects_at_briarmoor(*db);
    test_load_area(*db, *captured);
    test_interaction_state(*db, *captured);
    test_station_interaction_states(*db, *captured);
    test_gm_vendors(*db);
    test_mount_donors(*db);
    test_player_world(*db);
    test_ground(*db);
    test_open_camp_props(*db, *captured);
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
