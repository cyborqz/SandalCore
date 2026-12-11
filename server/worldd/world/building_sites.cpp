// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/building_sites.cpp (see building_sites.h)
// ============================================================================
#include "world/building_sites.h"

#include "bootstrap/constants.h"
#include "protocol/repl/codecs.h"
#include "protocol/repl/value.h"
#include "protocol/schema/generated/index.h"
#include "spawns/generic_npc.h"
#include "spawns/spawn_util.h"
#include "world/node_buildings.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <set>

namespace aoc::worldd::world {

namespace repl = ::aoc::protocol::repl;
namespace schema = ::aoc::protocol::schema;
namespace gen = ::aoc::protocol::schema::gen;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

constexpr double kPi = 3.14159265358979323846;
/// The network checksums of the component exports (the same for every actor of the class).
constexpr uint32_t kInteractableCompChecksum = 2170799233u;
constexpr uint32_t kNodePlotCompChecksum = 1444036328u;
constexpr uint8_t kInputPublic = 1;   // EInteractionPointPermissionStates::PublicInteraction
constexpr const char* kIconPackage = "/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_UseConstructionCrate";
constexpr const char* kIconAsset = "TUI_Icon_Interaction_UseConstructionCrate";
constexpr const char* kUseMontagePackage = "/Game/Characters/Animations/00_BASE/AMB/Work/CM_M_AMB_Work_Hammer_Male_C_Montage_Wood";
constexpr const char* kUseMontageAsset = "CM_M_AMB_Work_Hammer_Male_C_Montage_Wood";

double yaw_of_quat(double x, double y, double z, double w) { return std::atan2(2.0 * (w * z + x * y), 1.0 - 2.0 * (y * y + z * z)) * 180.0 / kPi; }

uint32_t word_of(uint64_t seed, int n) {
    uint64_t h = seed + 0x9E3779B97F4A7C15ull * static_cast<uint64_t>(n + 1);
    h = (h ^ (h >> 30)) * 0xBF58476D1CE4E5B9ull;
    h = (h ^ (h >> 27)) * 0x94D049BB133111EBull;
    return static_cast<uint32_t>((h ^ (h >> 31)) >> 16);
}

/// The archetype's export: the Blueprint's class default object and its package, the NetGUIDs worldd's own and the same for a path wherever it is made (a quest object of the same Blueprint
/// has the same ones).
repl::ExportChain archetype_of(const std::string& class_path) {
    // "/Game/.../X.X_C" -> the object "/Game/.../X.Default__X_C" in the package "/Game/.../X"
    const size_t dot = class_path.rfind('.');
    const std::string package = dot == std::string::npos ? class_path : class_path.substr(0, dot);
    const std::string cls = dot == std::string::npos ? class_path : class_path.substr(dot + 1);
    const std::string object = "Default__" + cls;
    const std::string path = package + "." + object;
    repl::ExportLink obj, pkg;
    obj.guid = FIntrepidNetworkGUID::from_u64(spawns::static_object_id(path, nullptr));
    obj.name = object;
    obj.has_checksum = true;
    obj.checksum = 0;
    pkg.guid = FIntrepidNetworkGUID::from_u64(spawns::static_object_id(package + "#package", nullptr));
    pkg.name = package;
    pkg.has_checksum = true;
    pkg.checksum = 0;
    repl::ExportChain chain;
    chain.push_back(std::move(obj));
    chain.push_back(std::move(pkg));
    return chain;
}

const char* level_name(int level) {
    switch (level) {
        case 0: return "a Wilderness";
        case 1: return "a Crossroads";
        case 2: return "an Encampment";
        case 3: return "a Village";
        case 4: return "a Town";
        default: return "a node";
    }
}

}  // namespace

std::optional<WorldActor> build_site_actor(BuildingSites::Site& site, const std::function<FIntrepidNetworkGUID()>& mint, std::string& error) {
    error.clear();
    if (!mint) {
        error = "no GUID minter for a building site";
        return std::nullopt;
    }
    if (!std::isfinite(site.x) || !std::isfinite(site.y) || !std::isfinite(site.z) || !std::isfinite(site.yaw)) {
        error = "a building site's place is not finite";
        return std::nullopt;
    }
    const schema::ClassSchema* actor_schema = gen::find_class_schema("AInteractableStateMachineBase");
    const schema::ClassSchema* inter_schema = gen::find_class_schema("UInteractableComponent");
    const schema::ClassSchema* plot_schema = gen::find_class_schema("UAoCNodePlotComponent");
    if (!actor_schema || !inter_schema || !plot_schema) {
        error = "missing generated schema for the building site's actor or one of its components";
        return std::nullopt;
    }
    const FIntrepidNetworkGUID actor_guid = mint();
    const FIntrepidNetworkGUID inter_guid = mint();
    const FIntrepidNetworkGUID plot_guid = mint();

    // the InteractableComponent: the definition (hold interact, 4.5 s), one input (the contribution) and its prompt, open to everyone
    repl::Subobject inter;
    inter.guid = inter_guid;
    inter.name = "InteractableComponent";
    inter.checksum = kInteractableCompChecksum;
    inter.obj.schema = inter_schema;
    {
        repl::ArrayValue can_activate;
        for (int i = 0; i < 4; ++i) {
            repl::ElementState e;
            e.values[1] = repl::Value::boolean(i == 0);
            can_activate.elements.push_back(std::move(e));
        }
        repl::ArrayValue input_data;
        input_data.elements.resize(4);
        {
            repl::ElementState& in0 = input_data.elements[0];
            in0.values[1] = repl::Value(repl::NameValue::plain(kIconPackage));
            in0.values[2] = repl::Value(repl::NameValue::plain(kIconAsset));
            in0.values[6] = repl::Value::i64(kPidCrateConstruction);
            in0.values[9] = repl::Value(repl::NameValue::plain(kUseMontagePackage));
            in0.values[10] = repl::Value(repl::NameValue::plain(kUseMontageAsset));
            repl::TextValue fail;
            fail.flags = 0;
            fail.history = 0xFF;
            fail.has_string = true;
            fail.source = kSiteNoCrateMessage;
            in0.values[25] = repl::Value(std::move(fail));
        }
        repl::ArrayValue states;
        for (int i = 0; i < 4; ++i) {   // each input's state, public, with the (empty) lists of the players it is for: as a recorded interactable sends them
            repl::ElementState e;
            e.values[1] = repl::Value::u64(kInputPublic);
            e.values[2] = repl::Value(repl::ArrayValue{});
            e.values[3] = repl::Value::u64(kInputPublic);
            e.values[4] = repl::Value(repl::ArrayValue{});
            states.elements.push_back(std::move(e));
        }
        const bool ok = inter.obj.state.set(*inter_schema, "ComponentDefId.Guid", repl::Value::i64(kIcdConstructionContribution)) &&
                        inter.obj.state.set(*inter_schema, "CanInputActivate", repl::Value(std::move(can_activate))) &&
                        inter.obj.state.set(*inter_schema, "InteractionInputData", repl::Value(std::move(input_data))) &&
                        inter.obj.state.set(*inter_schema, "CurrentInputStates", repl::Value(std::move(states)));
        if (!ok) {
            error = "UInteractableComponent refused a building site's state";
            return std::nullopt;
        }
    }
    // the node plot component: which node, plot and building the scaffold belongs to
    repl::Subobject plot;
    plot.guid = plot_guid;
    plot.name = "AoCNodePlot";
    plot.checksum = kNodePlotCompChecksum;
    plot.obj.schema = plot_schema;
    if (!plot.obj.state.set(*plot_schema, "NodeRecordGuid", repl::Value::i64(site.node)) || !plot.obj.state.set(*plot_schema, "PlotRecordGuid", repl::Value::i64(site.plot)) ||
        !plot.obj.state.set(*plot_schema, "BuildingRecordGuid", repl::Value::i64(site.building))) {
        error = "UAoCNodePlotComponent refused a building site's plot";
        return std::nullopt;
    }

    WorldActor w;
    w.id = actor_guid.ObjectId;
    w.kind = ActorKind::Site;
    w.x = site.x;
    w.y = site.y;
    w.z = site.z;
    w.yaw_degrees = site.yaw;
    w.label = "building site";
    w.npc.name = "construction site";
    w.npc.archetype = site.path;
    w.npc.source = Source::Data;
    w.npc.interact_component = inter_guid.ObjectId;
    w.npc.interact_def = kPidCrateConstruction;
    w.npc.interactable_def = kIcdConstructionContribution;
    repl::Actor& a = w.actor;
    a.guid = actor_guid;
    a.obj.schema = actor_schema;
    a.open.archetype = archetype_of(site.path);
    a.open.level = bootstrap::persistent_level_export();
    a.open.spawn.location = repl::quantize_vector(10, site.x, site.y, site.z);
    a.open.spawn.rotation = repl::Rot{0, spawns::util::angle16(site.yaw), 0};
    a.open.spawn.velocity.reset();
    if (site.sx != 1.0 || site.sy != 1.0 || site.sz != 1.0) {   // the data's scale of the scaffold (the small project's is 1.3 x 1.2 x 1)
        a.open.spawn.scale = repl::QuantVec{repl::QuantVec::Mode::RawDouble, static_cast<int64_t>(std::bit_cast<uint64_t>(site.sx)), static_cast<int64_t>(std::bit_cast<uint64_t>(site.sy)),
                                            static_cast<int64_t>(std::bit_cast<uint64_t>(site.sz))};
    }
    const uint64_t seed = static_cast<uint64_t>(site.plot) ^ (static_cast<uint64_t>(site.index + 1) * 0x9E3779B97F4A7C15ull);   // its own InteractableBaseGuid: the same on every start
    const bool ok = a.obj.state.set(*actor_schema, "AuthServerIDReplicated", repl::Value::u64(0)) && a.obj.state.set(*actor_schema, "RemoteRole", repl::Value::u64(1)) &&
                    a.obj.state.set(*actor_schema, "Role", repl::Value::u64(4)) &&
                    a.obj.state.set(*actor_schema, "InteractableBaseGuid.A", repl::Value::i64(static_cast<int32_t>(word_of(seed, 0)))) &&
                    a.obj.state.set(*actor_schema, "InteractableBaseGuid.B", repl::Value::i64(static_cast<int32_t>(word_of(seed, 1)))) &&
                    a.obj.state.set(*actor_schema, "InteractableBaseGuid.C", repl::Value::i64(static_cast<int32_t>(word_of(seed, 2)))) &&
                    a.obj.state.set(*actor_schema, "InteractableBaseGuid.D", repl::Value::i64(static_cast<int32_t>(word_of(seed, 3)))) &&
                    a.obj.state.set(*actor_schema, "InteractableComponent", repl::Value(inter_guid));
    if (!ok) {
        error = "a building site's actor refused one of its replicated properties";
        return std::nullopt;
    }
    a.subobjects.push_back(std::move(inter));
    a.subobjects.push_back(std::move(plot));
    site.component = inter_guid.ObjectId;
    site.actor = actor_guid.ObjectId;
    return w;
}

BuildingSites::BuildingSites(ActorRegistry& registry, const CityNodes& nodes, const NodeWire& wire, const NodeLayoutData& data, Minter mint, Config config)
    : registry_(registry), nodes_(nodes), wire_(wire), data_(data), mint_(std::move(mint)), config_(config) {}

const BuildingSites::Site* BuildingSites::find_by_actor(uint64_t actor) const {
    const auto it = by_actor_.find(actor);
    if (it == by_actor_.end()) return nullptr;
    const auto e = entries_.find(it->second.first);
    if (e == entries_.end()) return nullptr;
    const auto s = e->second.live.find(it->second.second);
    return s == e->second.live.end() ? nullptr : &s->second;
}

std::vector<const BuildingSites::Site*> BuildingSites::sites_of(int64_t node) const {
    std::vector<const Site*> out;
    const auto e = entries_.find(node);
    if (e == entries_.end()) return out;
    for (const auto& [key, s] : e->second.live) {
        if (s.actor != 0) out.push_back(&s);
    }
    return out;
}

std::vector<int64_t> BuildingSites::plots_of(int64_t node) const {
    std::vector<int64_t> out;
    const auto e = entries_.find(node);
    if (e == entries_.end()) return out;
    // in the layout's order
    for (const PlotRow& row : wire_.plot_rows_of(node, nodes_.level_of(node))) {
        for (const auto& [key, s] : e->second.live) {
            if (s.actor != 0 && key.first == row.plot) {
                out.push_back(row.plot);
                break;
            }
        }
    }
    return out;
}

std::vector<BuildingSites::Site> BuildingSites::select(const CityNodeInfo& info, int level) const {
    std::vector<Site> out;
    if (!wire_.is_real_node(info.guid) || wire_.layout_of(info.guid) == 0) return out;
    LayoutContext ctx;
    ctx.level = level;
    ctx.culture = config_.culture;
    ctx.node_type = info.type;
    ctx.season = config_.season;
    const CityZoneInfo* zone = info.zoi_guid != 0 ? nodes_.zone_by_guid(info.zoi_guid) : nullptr;
    ctx.biome = zone ? zone->biome : -1;
    const double nyaw = info.yaw * kPi / 180.0;
    const double nc = std::cos(nyaw), ns = std::sin(nyaw);
    for (const PlotRow& row : wire_.plot_rows_of(info.guid, level)) {
        if (row.state != kPlotUnderConstruction || row.building == 0) continue;
        const double pyaw = yaw_of_quat(row.qx, row.qy, row.qz, row.qw);
        const double pc = std::cos(pyaw * kPi / 180.0), ps = std::sin(pyaw * kPi / 180.0);
        int index = 0;
        for (const NodeLayoutData::SiteAsset& a : data_.site_assets(row, row.state, ctx)) {
            Site s;
            s.node = info.guid;
            s.plot = row.plot;
            s.building = row.building;
            s.index = index++;
            s.path = a.path;
            // the scaffold's place in the plot's frame, turned by the plot's heading, then the plot's place in the node's frame, which is the node record's place and yaw
            const double lx = row.tx + a.tx * pc - a.ty * ps, ly = row.ty + a.tx * ps + a.ty * pc;
            s.x = info.x + lx * nc - ly * ns;
            s.y = info.y + lx * ns + ly * nc;
            s.z = info.z + row.tz + a.tz;
            s.yaw = std::remainder(info.yaw + pyaw + a.yaw, 360.0);
            s.sx = row.sx * a.sx;
            s.sy = row.sy * a.sy;
            s.sz = row.sz * a.sz;
            out.push_back(std::move(s));
        }
    }
    return out;
}

bool BuildingSites::make(Site& s, const CityNodeInfo& info) {
    std::string error;
    std::optional<WorldActor> w = build_site_actor(s, mint_, error);
    if (!w) {
        spdlog::warn("[sites] {}: the scaffold of plot {} does not build: {}", info.display_name, s.plot, error);
        s.actor = 0;
        s.component = 0;
        return false;
    }
    const uint64_t id = w->id;
    if (!registry_.add(std::move(*w))) {
        spdlog::warn("[sites] {}: the registry refused the scaffold of plot {}", info.display_name, s.plot);
        s.actor = 0;
        s.component = 0;
        return false;
    }
    s.actor = id;
    by_actor_[id] = {s.node, {s.plot, s.index}};
    ++made_;
    return true;
}

void BuildingSites::remove(Site& s) {
    if (s.actor == 0) return;
    by_actor_.erase(s.actor);
    registry_.remove(s.actor);   // the clients that hold it close it
    ++removed_;
    s.actor = 0;
    s.component = 0;
}

size_t BuildingSites::apply(Entry& e, const CityNodeInfo& info, int level) {
    const std::vector<Site> want = select(info, level);
    size_t changed = 0;
    std::map<std::pair<int64_t, int>, Site> next;
    for (const Site& w : want) {
        const std::pair<int64_t, int> key{w.plot, w.index};
        const auto old = e.live.find(key);
        if (old != e.live.end() && old->second.actor != 0 && old->second == w) {   // it stands as it should: it stays
            next.emplace(key, std::move(old->second));
            e.live.erase(old);
            continue;
        }
        if (old != e.live.end()) {   // another building or another place: the old scaffold goes, the new comes
            remove(old->second);
            e.live.erase(old);
            ++changed;
        }
        Site s = w;
        if (make(s, info)) ++changed;
        next.emplace(key, std::move(s));
    }
    std::set<int64_t> gone;
    for (auto& [key, s] : e.live) {   // the plots that no longer have a site (built, or the node left the level that shows it)
        if (s.actor == 0) continue;
        gone.insert(s.plot);
        remove(s);
        ++changed;
    }
    e.live = std::move(next);
    e.level = level;
    std::set<int64_t> plots;
    for (const auto& [key, s] : e.live) plots.insert(s.plot);
    if (changed != 0) {
        spdlog::info("[nodes] {} is {}: {} construction site(s) stand at {} building plot(s){}", info.display_name, level_name(level), [&] {
                         size_t n = 0;
                         for (const auto& [key, s] : e.live) n += s.actor != 0 ? 1 : 0;
                         return n;
                     }(),
                     plots.size(), gone.empty() ? std::string() : "; the site of " + std::to_string(gone.size()) + " plot(s) is gone (built, or the node left the level)");
    }
    return changed;
}

size_t BuildingSites::start() {
    if (started_ || !config_.enabled) return 0;
    started_ = true;
    seen_version_ = nodes_.version();   // before the levels: a change after this is seen by the next tick
    size_t n = 0;
    for (const int rank : wire_.roster()) {
        const CityNodeInfo* info = nodes_.by_rank(rank);
        if (!info || !wire_.is_real_node(info->guid) || wire_.layout_of(info->guid) == 0) continue;
        Entry& e = entries_[info->guid];
        e.rank = rank;
        e.plots_revision = nodes_.plots_revision(info->guid);
        n += apply(e, *info, nodes_.level_of_rank(rank));
    }
    spdlog::info("[nodes] {} construction site(s) in {} node(s)", actors(), entries_.size());
    return n;
}

size_t BuildingSites::tick() {
    if (!started_) return 0;
    const uint64_t version = nodes_.version();
    if (version == seen_version_) return 0;
    seen_version_ = version;
    size_t n = 0;
    for (auto& [node, e] : entries_) {
        const int level = nodes_.level_of_rank(e.rank);
        const uint64_t plots = nodes_.plots_revision(node);
        if (level == e.level && plots == e.plots_revision) continue;
        e.plots_revision = plots;
        const CityNodeInfo* info = nodes_.by_rank(e.rank);
        if (info) n += apply(e, *info, level);
    }
    return n;
}

}  // namespace aoc::worldd::world
