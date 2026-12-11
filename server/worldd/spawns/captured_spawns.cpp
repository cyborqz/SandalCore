// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/captured_spawns.cpp
//
//  See captured_spawns.h.
// ============================================================================
#include "spawns/captured_spawns.h"

#include "bootstrap/constants.h"
#include "content/content_db.h"
#include "crafting/station.h"
#include "protocol/repl/block_reader.h"
#include "protocol/schema/generated/index.h"
#include "spawns/area_spawns.h"
#include "spawns/board_donors.h"
#include "spawns/extra_schemas.h"
#include "spawns/fish_donors.h"
#include "spawns/mount_donors.h"
#include "spawns/spawn_util.h"
#include "world/interaction_state.h"

#include <array>
#include <cmath>
#include <iterator>

namespace aoc::worldd::spawns {

namespace gen = ::aoc::protocol::schema::gen;
using protocol::emit::FIntrepidNetworkGUID;
using util::angle16;
using util::angle8;
using util::erase_prefix;
using util::int_of;
using util::set_path;
using util::splitmix;

int OpenTemplate::find(const std::string& cls) const {
    for (size_t i = 1; i < blocks.size(); ++i) {
        if (blocks[i].cls == cls) return static_cast<int>(i);
    }
    return -1;
}

namespace {

/// The four words of a quest object's FGuid: handles 19 to 22 of a state-machine actor (a commission board's BoardGuid).
constexpr const char* kPropGuidWords[4] = {"InteractableBaseGuid.A", "InteractableBaseGuid.B", "InteractableBaseGuid.C", "InteractableBaseGuid.D"};

template <class Link, class Chain>
repl::ExportChain chain_of(const Link* links, const Chain& c) {
    repl::ExportChain out;
    for (uint32_t i = 0; i < c.count; ++i) {
        const Link& l = links[c.first + i];
        repl::ExportLink link;
        link.guid.ObjectId = l.id;
        link.guid.ServerId = l.server_id;
        link.guid.Randomizer = l.randomizer;
        link.name = l.name;
        link.no_load = (l.flags & 2) != 0;
        link.has_checksum = (l.flags & 4) != 0;
        link.checksum = l.checksum;
        out.push_back(std::move(link));
    }
    return out;
}

template <class Vec>
repl::QuantVec quant_of(const Vec& v) {
    repl::QuantVec q;
    switch (v.mode) {
        case 0: q.mode = repl::QuantVec::Mode::Scaled; break;
        case 1: q.mode = repl::QuantVec::Mode::Unscaled; break;
        case 2: q.mode = repl::QuantVec::Mode::RawFloat; break;
        default: q.mode = repl::QuantVec::Mode::RawDouble; break;
    }
    q.x = v.x;
    q.y = v.y;
    q.z = v.z;
    return q;
}
// == C | O | A | C:Y:B ==

/// The location of a SerializeNewActor vector in cm.
template <class Vec>
bool location_cm(const Vec& v, double& x, double& y, double& z) {
    if (!v.present) return false;
    switch (v.mode) {
        case 0: x = v.x / 10.0; y = v.y / 10.0; z = v.z / 10.0; return true;
        case 1: x = static_cast<double>(v.x); y = static_cast<double>(v.y); z = static_cast<double>(v.z); return true;
        case 2: {
            const auto f = [](int64_t bits) { return static_cast<double>(std::bit_cast<float>(static_cast<uint32_t>(bits))); };
            x = f(v.x); y = f(v.y); z = f(v.z);
            return true;
        }
        default: {
            const auto d = [](int64_t bits) { return std::bit_cast<double>(static_cast<uint64_t>(bits)); };
            x = d(v.x); y = d(v.y); z = d(v.z);
            return true;
        }
    }
}

/// Reads one open of a generated table (spawns/area_spawns.h's `captured` or spawns/mount_donors.h's: the two have the same layout) into a template.
/// False, with `error`, when a class has no schema or a payload does not read to its last bit.
template <class Open, class Block, class Payload, class Chain, class Link>
bool read_open(const Open& o, const Block* blocks, const Payload* payloads, const Chain* chains, const Link* links, OpenTemplate& t, std::string& error) {
    t.category = o.category;
    t.archetype_path = o.archetype;
    t.archetype = chain_of(links, chains[o.archetype_chain]);
    t.capture = o.capture;
    t.channel = o.channel;
    t.packet = o.packet;
    if (o.location.present) t.spawn.location = quant_of(o.location);
    if (o.rotation.present) t.spawn.rotation = repl::Rot{o.rotation.pitch, o.rotation.yaw, o.rotation.roll};
    if (o.scale.present) t.spawn.scale = quant_of(o.scale);
    location_cm(o.location, t.x, t.y, t.z);
    for (uint32_t b = 0; b < o.blocks; ++b) {
        const Block& blk = blocks[o.first_block + b];
        const Payload& payload = payloads[blk.payload];
        ParsedBlock pb;
        pb.kind = blk.kind;
        pb.cls = blk.cls;
        pb.schema = spawns::find_class_schema(blk.cls);
        if (!pb.schema) {
            error = std::string("the open of ") + o.archetype + " (capture " + std::to_string(o.capture) + ", packet " + std::to_string(o.packet) + ") needs the class " +
                    blk.cls + ", which has no schema";
            return false;
        }
        std::string why;
        auto state = repl::load_object_state_hex(*pb.schema, payload.hex, payload.bits, blk.rep, &why);
        if (!state) {
            error = std::string("the ") + blk.cls + " block of the open of " + o.archetype + " (capture " + std::to_string(o.capture) + ", packet " + std::to_string(o.packet) +
                    ") does not load: " + why;
            return false;
        }
        pb.state = std::move(*state);
        pb.name = blk.name;
        pb.checksum = blk.checksum;
        if (blk.kind == 2) pb.class_chain = chain_of(links, chains[blk.class_chain]);
        t.blocks.push_back(std::move(pb));
    }
    if (t.blocks.empty() || t.blocks.front().kind != 0) {
        error = std::string("the open of ") + o.archetype + " has no actor block first";
        return false;
    }
    return true;
}

}  // namespace

std::optional<CapturedData> CapturedData::load(std::string& error) {
    CapturedData out;
    out.opens_.reserve(std::size(captured::kOpens));
    for (size_t i = 0; i < std::size(captured::kOpens); ++i) {
        OpenTemplate t;
        if (!read_open(captured::kOpens[i], captured::kBlocks, captured::kPayloads, captured::kChains, captured::kLinks, t, error)) return std::nullopt;
        out.opens_.push_back(std::move(t));
    }
    for (const captured::Link& l : captured::kLinks) out.static_ids_.insert(l.id);
    for (const captured::Template& t : captured::kTemplates) out.by_path_[t.archetype] = t.open;
    for (const captured::Spawn& s : captured::kSpawns) {
        if (s.open >= out.opens_.size()) {
            error = "a captured spawn names an open that is none";
            return std::nullopt;
        }
        out.spawns_.push_back({&out.opens_[s.open], s.x, s.y, s.z});
    }
    return out;
}

const OpenTemplate* CapturedData::template_for(const std::string& archetype_path) const {
    const auto it = by_path_.find(archetype_path);
    return it == by_path_.end() ? nullptr : &opens_[it->second];
}

std::set<std::string> CapturedData::npc_leaves() const {
    std::set<std::string> out;
    for (const auto& [path, open] : by_path_) {
        if (opens_[open].category != "npc") continue;
        std::string leaf = path.substr(path.rfind('.') == std::string::npos ? 0 : path.rfind('.') + 1);
        if (leaf.rfind("Default__", 0) == 0) leaf = leaf.substr(9);
        if (leaf.size() > 2 && leaf.compare(leaf.size() - 2, 2, "_C") == 0) leaf.resize(leaf.size() - 2);
        out.insert(leaf);
    }
    return out;
}
// CoA.C:Y:B

std::optional<MountDonors> MountDonors::load(std::string& error) {
    MountDonors out;
    out.opens_.reserve(std::size(mount_donors::kOpens));
    for (const mount_donors::Open& o : mount_donors::kOpens) {
        OpenTemplate t;
        if (!read_open(o, mount_donors::kBlocks, mount_donors::kPayloads, mount_donors::kChains, mount_donors::kLinks, t, error)) return std::nullopt;
        out.opens_.push_back(std::move(t));
    }
    for (const mount_donors::Donor& d : mount_donors::kDonors) {
        if (d.open >= out.opens_.size()) {
            error = "a mount donor names an open that is none";
            return std::nullopt;
        }
        out.by_kind_[d.kind] = d.open;
    }
    for (const mount_donors::Link& l : mount_donors::kLinks) out.static_ids_.insert(l.id);
    return out;
}

const OpenTemplate* MountDonors::donor(const std::string& kind) const {
    const auto it = by_kind_.find(kind);
    return it == by_kind_.end() ? nullptr : &opens_[it->second];
}

std::optional<BoardDonors> BoardDonors::load(std::string& error) {
    BoardDonors out;
    out.opens_.reserve(std::size(board_donors::kOpens));
    for (const board_donors::Open& o : board_donors::kOpens) {
        OpenTemplate t;
        if (!read_open(o, board_donors::kBlocks, board_donors::kPayloads, board_donors::kChains, board_donors::kLinks, t, error)) return std::nullopt;
        t.board = true;
        out.opens_.push_back(std::move(t));
    }
    for (const board_donors::Donor& d : board_donors::kDonors) {
        if (d.open >= out.opens_.size()) {
            error = "a board donor names an open that is none";
            return std::nullopt;
        }
        out.by_blueprint_[d.blueprint] = d.open;
    }
    for (const board_donors::Link& l : board_donors::kLinks) out.static_ids_.insert(l.id);
    return out;
}

const OpenTemplate* BoardDonors::donor(const std::string& blueprint) const {
    const auto it = by_blueprint_.find(blueprint);
    return it == by_blueprint_.end() ? nullptr : &opens_[it->second];
}

std::optional<FishDonors> FishDonors::load(std::string& error) {
    FishDonors out;
    out.opens_.reserve(std::size(fish_donors::kOpens));
    for (const fish_donors::Open& o : fish_donors::kOpens) {
        OpenTemplate t;
        if (!read_open(o, fish_donors::kBlocks, fish_donors::kPayloads, fish_donors::kChains, fish_donors::kLinks, t, error)) return std::nullopt;
        out.opens_.push_back(std::move(t));
    }
    for (const fish_donors::Donor& d : fish_donors::kDonors) {
        if (d.open >= out.opens_.size()) {
            error = "a fish donor names an open that is none";
            return std::nullopt;
        }
        out.by_blueprint_[d.blueprint] = d.open;
    }
    for (const fish_donors::Link& l : fish_donors::kLinks) out.static_ids_.insert(l.id);
    return out;
}

const OpenTemplate* FishDonors::donor(const std::string& blueprint) const {
    const auto it = by_blueprint_.find(blueprint);
    return it == by_blueprint_.end() ? nullptr : &opens_[it->second];
}

double CapturedData::area_center_x() const { return captured::kAreaCenterX; }
double CapturedData::area_center_y() const { return captured::kAreaCenterY; }
double CapturedData::area_radius_cm() const { return captured::kAreaRadiusCm; }

std::optional<repl::GuidValue> prop_guid_of(const repl::Actor& actor) {
    if (!actor.obj.schema) return std::nullopt;
    uint32_t words[4] = {0, 0, 0, 0};
    for (size_t i = 0; i < 4; ++i) {
        const repl::Value* v = actor.obj.state.get(*actor.obj.schema, kPropGuidWords[i]);
        const auto* n = v ? v->get_if<int64_t>() : nullptr;
        if (!n) return std::nullopt;
        words[i] = static_cast<uint32_t>(*n);   // the int32's own 32 bits (the open writes the low 32 bits of the value)
    }
    return repl::GuidValue{words[0], words[1], words[2], words[3]};
}

// ---- instantiate ------------------------------------------------------------------------------------------------

std::optional<world::WorldActor> instantiate(const OpenTemplate& open, const Minter& mint, const InstanceParams& p, std::string& error) {
    world::WorldActor w;
    const bool npc = open.category == "npc";
    const bool station = open.category == "station";
    const bool shrine = open.category == "shrine";
    const bool prop = open.category == "prop";
    w.kind = npc ? world::ActorKind::Npc : (station ? world::ActorKind::Station : (shrine ? world::ActorKind::Shrine : (prop ? world::ActorKind::Prop : world::ActorKind::Gatherable)));
    repl::Actor& a = w.actor;
    a.guid = mint();
    // a station has no controller and no collision cylinder: its components follow the actor at +2, +4, +6 (retail's pattern for a station)
    const FIntrepidNetworkGUID controller = (station || shrine || prop) ? FIntrepidNetworkGUID{} : mint();   // the AI controller object (+2): Owner and Controller name it, it has no channel
    // +4: the CollisionCylinder, retail's slot (the AlignmentComponent's GUID - 2 in 211 of 211 captured cylinder exports, +4 of the actor in 511 of
    // 634): the hit confirmations and the ability items name it and export it as the actor's "CollisionCylinder" (E1 stage 3 fix 3: the draft named
    // the actor's + 24, outside the block, which is the next-minted object's GUID: a NetGuidMismatch on the client, the user's disconnect)
    const FIntrepidNetworkGUID cylinder = (station || shrine || prop) ? FIntrepidNetworkGUID{} : mint();
    a.obj = open.actor_block().state;
    a.open.archetype = open.archetype;
    a.open.level = bootstrap::persistent_level_export();
    a.open.spawn = open.spawn;
    w.id = a.guid.ObjectId;
    w.npc.archetype = open.archetype_path;
    w.npc.controller = npc ? controller.ObjectId : 0;
    w.npc.collision_cylinder = (station || shrine || prop) ? 0 : cylinder.ObjectId;

    std::string e;
    repl::ObjectState& actor = a.obj;
    // the class default, as the player's own four actors and 49 of the 51 retail NPC templates have it (the other two belong to a neighbouring server)
    if (!set_path(actor, "AuthServerIDReplicated", repl::Value::u64(bootstrap::kAuthServerIdReplicated), e)) { error = e; return std::nullopt; }
    for (const char* prefix : {"AttachmentReplication.", "ReplicatedBasedMovement.", "RepRootMotion."}) erase_prefix(actor, prefix);

    // the subobjects
    for (size_t i = 1; i < open.blocks.size(); ++i) {
        const ParsedBlock& b = open.blocks[i];
        repl::Subobject s;
        s.guid = mint();
        s.obj = b.state;
        if (b.kind == 1) {
            s.name = b.name;
            s.checksum = b.checksum;
        } else {
            s.dynamic_class = b.class_chain;
        }
        if (b.cls == "UInteractableComponent" && prop && s.obj.schema && p.component_def != 0) {
            // a quest object: the component's own definition and the player interaction of its first input (the template's are the recorded object's)
            const repl::Value* data = s.obj.state.get(*s.obj.schema, "InteractionInputData");
            const auto* arr = data ? data->get_if<repl::ArrayValue>() : nullptr;
            if (!s.obj.state.set(*s.obj.schema, "ComponentDefId.Guid", repl::Value::i64(p.component_def)) || !arr || arr->elements.empty()) {
                error = "the interactable component of the template does not hold a definition and an input";
                return std::nullopt;
            }
            repl::ArrayValue copy = *arr;
            copy.elements[0].values[6] = repl::Value::i64(p.interact_def);   // InteractionInputData.PlayerInteractDefinition.Guid
            if (!s.obj.state.set(*s.obj.schema, "InteractionInputData", repl::Value(std::move(copy)))) {
                error = "the interactable component of the template refuses its input";
                return std::nullopt;
            }
        }
        if (b.cls == "UInteractableComponent") {
            w.npc.interact_component = s.guid.ObjectId;
            // Gathering stage 3, "Hunting": the PlayerInteractionDef of the component's first input (a huntable creature's Hunting_<kind>: its corpse is hunted by it)
            if (b.schema && b.schema->command("InteractionInputData")) {
                const repl::Value* data = b.state.state.get(*b.schema, "InteractionInputData");
                const auto* arr = data ? data->get_if<repl::ArrayValue>() : nullptr;
                if (arr && !arr->elements.empty()) {
                    const auto g = arr->elements[0].values.find(6);   // InteractionInputData.PlayerInteractDefinition.Guid
                    if (g != arr->elements[0].values.end()) {
                        if (const int64_t* i = g->second.get_if<int64_t>()) w.npc.interact_def = *i;
                    }
                }
            }
        }
        a.subobjects.push_back(std::move(s));
    }
    const auto sub = [&](const char* cls) -> repl::Subobject* {
        for (repl::Subobject& s : a.subobjects) {
            if (s.obj.schema && std::string(s.obj.schema->name) == cls) return &s;
        }
        return nullptr;
    };

    if (npc) {
        // where it stands
        if (!p.keep_captured_position) {
            repl::RepMovement m;
            if (const repl::Value* v = actor.state.get(7)) {
                if (const auto* old = v->get_if<repl::RepMovement>()) m = *old;
            }
            m.simulated_physic_sleep = false;
            m.rep_physics = false;
            m.location = repl::quantize_location(actor.opts, p.x, p.y, p.z);
            m.linear_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
            m.angular_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
            m.acceleration.reset();
            m.rotation = repl::Rot{0, actor.opts.rep_movement_short_rotation ? angle16(p.yaw_degrees) : angle8(p.yaw_degrees), 0};
            if (!set_path(actor, "ReplicatedMovement", repl::Value(m), e)) { error = e; return std::nullopt; }
            a.open.spawn.location = repl::quantize_vector(10, p.x, p.y, p.z);
            a.open.spawn.rotation = repl::Rot{0, angle16(p.yaw_degrees), 0};
            a.open.spawn.velocity.reset();
            w.x = p.x;
            w.y = p.y;
            w.z = p.z;
            w.yaw_degrees = p.yaw_degrees;
        } else {
            // the capture's own place; a creature caught walking stands still (velocity and direction cleared, here and in SerializeNewActor)
            w.x = open.x;
            w.y = open.y;
            w.z = open.z;
            w.yaw_degrees = open.spawn.rotation ? open.spawn.rotation->yaw * 360.0 / 65536.0 : 0;
            if (const repl::Value* v = actor.state.get(7)) {
                if (const auto* old = v->get_if<repl::RepMovement>()) {
                    repl::RepMovement m = *old;
                    m.linear_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
                    m.angular_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
                    m.acceleration.reset();
                    if (!set_path(actor, "ReplicatedMovement", repl::Value(m), e)) { error = e; return std::nullopt; }
                }
            }
            a.open.spawn.velocity.reset();
        }
        if (!set_path(actor, "Owner", repl::Value(controller), e) || !set_path(actor, "Controller", repl::Value(controller), e) ||
            !set_path(actor, "ReplicatedServerLastTransformUpdateTimeStamp", repl::Value::f32(static_cast<float>(p.world_time)), e)) {
            error = e;
            return std::nullopt;
        }
        if (const schema::RepCommand* c = actor.schema->command("Instigator")) actor.state.erase(c->handle);
        if (actor.state.get(*actor.schema, "CurrentMovementInput") && !set_path(actor, "CurrentMovementInput", repl::Value(repl::PlayerMovementInput{0}), e)) {
            error = e;
            return std::nullopt;
        }
// [C_Y_B :: CoA]

        // who it is
        uint32_t old_guid[4] = {0, 0, 0, 0}, fresh[4];
        uint64_t seed = p.seed ? p.seed : w.id;
        for (uint32_t& f : fresh) f = static_cast<uint32_t>(splitmix(seed) >> 16);
        if (repl::Subobject* info = sub("UNPCInfo")) {
            const char* words[4] = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D"};
            for (int i = 0; i < 4; ++i) {
                old_guid[i] = static_cast<uint32_t>(int_of(info->obj.state.get(*info->obj.schema, words[i])));
                if (!set_path(info->obj, words[i], repl::Value::i64(static_cast<int32_t>(fresh[i])), e)) { error = e; return std::nullopt; }
            }
            if (p.level > 0 && !set_path(info->obj, "Level", repl::Value::i64(p.level), e)) { error = e; return std::nullopt; }
            // the nameplate's name is CharacterName (every retail NPC open has it: 'Siege Vendor', 'Smithy Foreman', 'Guard Soldier'); CreatureOwnerName is the
            // owner of a pet or mount and stays empty
            if (!p.name.empty() && !set_path(info->obj, "CharacterName", repl::Value::str(p.name), e)) { error = e; return std::nullopt; }
            if (info->obj.state.get(*info->obj.schema, "ServerId") && !set_path(info->obj, "ServerId", repl::Value::i64(static_cast<int32_t>(p.server_id)), e)) { error = e; return std::nullopt; }
            if (const repl::Value* n = info->obj.state.get(*info->obj.schema, "CharacterName")) {
                if (const auto* str = n->get_if<std::string>()) w.npc.name = *str;
            }
            w.npc.level = static_cast<int>(int_of(info->obj.state.get(*info->obj.schema, "Level")));
        }
        if (repl::Subobject* al = sub("UAlignmentComponent")) {
            for (const char* path : {"Alignments", "InheritedAlignments"}) {
                const repl::Value* v = al->obj.state.get(*al->obj.schema, path);
                const auto* c = v ? v->get_if<repl::AlignmentContainer>() : nullptr;
                if (!c) continue;
                repl::AlignmentContainer fixed = *c;
                for (auto& inst : fixed.instances) {
                    for (repl::GuidValue& g : inst.guids) {
                        if (g.a == old_guid[0] && g.b == old_guid[1] && g.c == old_guid[2] && g.d == old_guid[3] && (old_guid[0] | old_guid[1] | old_guid[2] | old_guid[3])) {
                            g.a = fresh[0]; g.b = fresh[1]; g.c = fresh[2]; g.d = fresh[3];
                        }
                    }
                }
                if (!set_path(al->obj, path, repl::Value(std::move(fixed)), e)) { error = e; return std::nullopt; }
            }
        }
        if (repl::Subobject* second = sub("UNPCSecondaryInfo")) {
            // AppearanceComponent names the NPC's own NPCAppearanceComponent: the capture's value is the retail server's NetGUID, which means nothing
            // here (the client would hold a pointer to no object), so it points at the component this instance minted
            if (const repl::Subobject* look = sub("UNPCAppearanceComponent")) {
                if (second->obj.schema->command("AppearanceComponent") && !set_path(second->obj, "AppearanceComponent", repl::Value(look->guid), e)) { error = e; return std::nullopt; }
            }
            if (p.clear_population) {
                if (!set_path(second->obj, "PopInstanceId", repl::Value::i64(0), e) || !set_path(second->obj, "PopAssetId", repl::Value::i64(0), e)) { error = e; return std::nullopt; }
            }
            if (p.pop_instance && !set_path(second->obj, "PopInstanceId", repl::Value::i64(p.pop_instance), e)) { error = e; return std::nullopt; }
            if (p.pop_asset && !set_path(second->obj, "PopAssetId", repl::Value::i64(p.pop_asset), e)) { error = e; return std::nullopt; }
        }
        if (repl::Subobject* combat = sub("UNPCCombatInfo"); combat) {
            if (!set_path(combat->obj, "bIsDead", repl::Value::boolean(false), e)) { error = e; return std::nullopt; }
            if (combat->obj.state.get(*combat->obj.schema, "bInCombat") && !set_path(combat->obj, "bInCombat", repl::Value::boolean(false), e)) { error = e; return std::nullopt; }
        }
        if (repl::Subobject* stats = sub("UAoCStatsComponent"); stats && p.full_health) {
            if (repl::FastArrayState* arr = stats->obj.arrays.get(*stats->obj.schema, "StatRepInt32EveryoneProxy")) {
                const auto stat_of = [](const repl::FastArrayItem& it) -> const repl::StatInt32Inst* {
                    const auto f = it.values.values.find(1);
                    return f == it.values.values.end() ? nullptr : f->second.get_if<repl::StatInt32Inst>();
                };
                uint32_t max_bits = 0;
                bool have_max = false;
                for (const repl::FastArrayItem& it : arr->items()) {
                    if (const repl::StatInt32Inst* t = stat_of(it); t && t->record == content::kGuidMaxHealth) {
                        max_bits = t->value;
                        have_max = true;
                    }
                }
                if (have_max) {
                    std::vector<std::pair<int32_t, repl::ElementState>> changes;
                    for (const repl::FastArrayItem& it : arr->items()) {
                        const repl::StatInt32Inst* t = stat_of(it);
                        if (!t || t->record != content::kGuidHealth || t->value == max_bits) continue;
                        repl::StatInt32Inst full = *t;
                        full.value = max_bits;
                        repl::ElementState values = it.values;
                        values.values[1] = repl::Value(full);
                        changes.emplace_back(it.id, std::move(values));
                    }
                    for (auto& [id, values] : changes) {
                        if (!arr->change(id, std::move(values))) { error = "Health cannot be set to its maximum"; return std::nullopt; }
                    }
                }
            }
        }
    } else if (shrine) {
        // an Emberspring is a plain actor like a station: where it stands (the same writes), its own SpawnerGuid (made from the point's seed) and the place it stands for (AttuneRecordId)
        repl::RepMovement m;
        if (const repl::Value* v = actor.state.get(7)) {
            if (const auto* old = v->get_if<repl::RepMovement>()) m = *old;
        }
        m.simulated_physic_sleep = false;
        m.rep_physics = false;
        m.location = repl::quantize_location(actor.opts, p.x, p.y, p.z);
        m.linear_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
        m.angular_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
        m.acceleration.reset();
        m.rotation = repl::Rot{0, actor.opts.rep_movement_short_rotation ? angle16(p.yaw_degrees) : angle8(p.yaw_degrees), 0};
        if (!set_path(actor, "ReplicatedMovement", repl::Value(m), e)) { error = e; return std::nullopt; }
        a.open.spawn.location = repl::quantize_vector(10, p.x, p.y, p.z);
        a.open.spawn.rotation = repl::Rot{0, angle16(p.yaw_degrees), 0};
        a.open.spawn.velocity.reset();
        w.x = p.x;
        w.y = p.y;
        w.z = p.z;
        w.yaw_degrees = p.yaw_degrees;
        uint64_t seed = p.seed ? p.seed : w.id;
        const char* const word_paths[4] = {"SpawnerGuid.A", "SpawnerGuid.B", "SpawnerGuid.C", "SpawnerGuid.D"};
        for (const char* path : word_paths) {
            if (!set_path(actor, path, repl::Value::i64(static_cast<int32_t>(splitmix(seed) >> 16)), e)) { error = e; return std::nullopt; }
        }
        if (p.attune_record != 0 && !set_path(actor, "AttuneRecordId.Guid", repl::Value::i64(p.attune_record), e)) { error = e; return std::nullopt; }
        w.shrine.place = p.attune_record;
        w.shrine.seed = p.seed;
        w.npc.name = "Emberspring";
        w.npc.source = world::Source::Data;
    } else if (prop) {
        // a quest object is a plain actor like a station: where it stands (the same writes), its own InteractableBaseGuid (made from the point's seed) and the actor definition that says
        // whether it leaves after its use
        repl::RepMovement m;
        if (const repl::Value* v = actor.state.get(7)) {
            if (const auto* old = v->get_if<repl::RepMovement>()) m = *old;
        }
        m.simulated_physic_sleep = false;
        m.rep_physics = false;
        m.location = repl::quantize_location(actor.opts, p.x, p.y, p.z);
        m.linear_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
        m.angular_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
        m.acceleration.reset();
        m.rotation = repl::Rot{0, actor.opts.rep_movement_short_rotation ? angle16(p.yaw_degrees) : angle8(p.yaw_degrees), 0};
        if (!set_path(actor, "ReplicatedMovement", repl::Value(m), e)) { error = e; return std::nullopt; }
        a.open.spawn.location = repl::quantize_vector(10, p.x, p.y, p.z);
        a.open.spawn.rotation = repl::Rot{0, angle16(p.yaw_degrees), 0};
        a.open.spawn.velocity.reset();
        w.x = p.x;
        w.y = p.y;
        w.z = p.z;
        w.yaw_degrees = p.yaw_degrees;
        uint64_t seed = p.seed ? p.seed : w.id;
        // A quest object of a plain actor's class (the template's actor block is the actor's own, see GenericNpcs::prop_template) has the actor's 18 properties and nothing else: no guid words, no
        // actor definition, no interactable component to allow an input on.  It only stands where it is put.
        const bool plain_actor = actor.schema && actor.schema->command(kPropGuidWords[0]) == nullptr;
        if (!plain_actor) {
            for (const char* path : kPropGuidWords) {
                if (!set_path(actor, path, repl::Value::i64(static_cast<int32_t>(splitmix(seed) >> 16)), e)) { error = e; return std::nullopt; }
            }
            // A commission board's class has neither of these (see OpenTemplate::board).  Its handle 23 is CommissionBoardId, not an actor definition: the open keeps the retail open's value (none where the Blueprint's
            // default is the board's own record, the record itself on the Artisan Blueprint), and its handle 26 does not exist (the client closed the connection at it: "Invalid property terminator handle - Handle=26")
            if (!open.board) {
                if (!set_path(actor, "InteractableActorDefId.Guid", repl::Value::i64(p.actor_def), e)) { error = e; return std::nullopt; }
                // the actor names its own interactable component (the recorded one's reference means nothing here) and none of the components the template does not carry
                if (repl::Subobject* ic = sub("UInteractableComponent")) {
                    if (!set_path(actor, "InteractableComponent", repl::Value(ic->guid), e)) { error = e; return std::nullopt; }
                }
                for (const char* field : {"SynchronizedMontageComponent", "StatsComponent", "Instigators"}) {
                    if (const schema::RepCommand* c = actor.schema->command(field)) actor.state.erase(c->handle);
                }
            }
            // the client offers the interaction only for an input the server allows (CanInputActivate), as for a vendor's or an Emberspring's
            if (!world::allow_inputs(a)) {
                error = "the quest object has no interactable component to allow its input on";
                return std::nullopt;
            }
        }
        w.prop.component_def = p.component_def;
        w.prop.interact_def = p.interact_def;
        w.prop.actor_def = p.actor_def;
        w.prop.instance = p.pop_instance;
        w.npc.name = "quest object";
        w.npc.source = world::Source::Data;
    } else if (station) {
        // where it stands: the same writes as an NPC's, without an owner, a controller or a timestamp (the station is a plain actor)
        repl::RepMovement m;
        if (const repl::Value* v = actor.state.get(7)) {
            if (const auto* old = v->get_if<repl::RepMovement>()) m = *old;
        }
        m.simulated_physic_sleep = false;
        m.rep_physics = false;
        m.location = repl::quantize_location(actor.opts, p.x, p.y, p.z);
        m.linear_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
        m.angular_velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, 0, 0, 0};
        m.acceleration.reset();
        m.rotation = repl::Rot{0, actor.opts.rep_movement_short_rotation ? angle16(p.yaw_degrees) : angle8(p.yaw_degrees), 0};
        if (!set_path(actor, "ReplicatedMovement", repl::Value(m), e)) { error = e; return std::nullopt; }
        a.open.spawn.location = repl::quantize_vector(10, p.x, p.y, p.z);
        a.open.spawn.rotation = repl::Rot{0, angle16(p.yaw_degrees), 0};
        a.open.spawn.velocity.reset();
        w.x = p.x;
        w.y = p.y;
        w.z = p.z;
        w.yaw_degrees = p.yaw_degrees;
        // who it is: its own StationGuid, not the recorded station's.  The words come from the point's seed (the data's, the same on every start: the key its jobs are saved under); a point with
        // no seed falls back to the actor's id, which changes from start to start, and its station has no key (w.station.seed stays 0)
        w.station.seed = p.seed;
        const std::array<int32_t, 4> words = crafting::station_guid_words(p.seed ? p.seed : w.id);
        const char* const word_paths[4] = {"StationGuid.A", "StationGuid.B", "StationGuid.C", "StationGuid.D"};
        for (size_t i = 0; i < 4; ++i) {
            if (!set_path(actor, word_paths[i], repl::Value::i64(words[i]), e)) { error = e; return std::nullopt; }
        }
        const size_t dot = open.archetype_path.rfind('.');
        std::string leaf = open.archetype_path.substr(dot == std::string::npos ? 0 : dot + 1);
        if (leaf.rfind("Default__", 0) == 0) leaf = leaf.substr(9);
        if (leaf.size() > 2 && leaf.compare(leaf.size() - 2, 2, "_C") == 0) leaf.resize(leaf.size() - 2);
        w.station.name = leaf;
        w.station.processing = leaf.rfind("ProcessingStation_", 0) == 0;
        w.npc.name = leaf;
        w.npc.source = world::Source::Captured;
    } else {
        w.x = open.x;
        w.y = open.y;
        w.z = open.z;
        uint64_t seed = p.seed ? p.seed : w.id;
        const char* words[4] = {"GatherableGuid.A", "GatherableGuid.B", "GatherableGuid.C", "GatherableGuid.D"};
        for (const char* path : words) {
            if (!set_path(actor, path, repl::Value::i64(static_cast<int32_t>(splitmix(seed) >> 16)), e)) { error = e; return std::nullopt; }
        }
        w.npc.source = world::Source::Captured;
    }
    return w;
}

}  // namespace aoc::worldd::spawns
