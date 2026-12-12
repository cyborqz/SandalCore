// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_summon_open_tests.inc
//
//  Registered tests of test_worldd_combat: the open of a Spider_MiniFrost, the creature the Frost Spider brings.  No recording shows one: a wrong open is a disconnect for every player near, so the open is
//  proven here against the two opens the client is known to take: the plain Spider's (what the world opens for every spider today) and the Summoner's pet's (the one creature the world makes at run time with
//  no population row, whose path the minion follows).  One Spider_MiniFrost is made by the world's own maker (spawns/minion_spawn.h) beside a Frost Spider, its open is written block by block as a client
//  is sent it and each block is read back, and the open is compared with the other two component by component: the components and their names and checksums, the properties each one sets, what is
//  the creature's own and what is the owner relation.  The GUIDs of every object of the actors are one set: none is held by two actors (a reused collision cylinder is what the client answers with a
//  NetGuidMismatch).  (included by test_worldd_combat's clocks unit after the summon tests; every test registers itself, see tests/README.md)
// ============================================================================

namespace summon_open {

namespace repl = aoc::protocol::repl;

/// One block of an open as a client is sent it, and what it reads back as.
struct Block {
    std::string  cls, name;               // the object's class ("UAoCStatsComponent") and its stable name ("StatsComponent"); the actor's block is class "A..."
    uint32_t     checksum = 0;
    bool         dynamic = false;
    uint64_t     object = 0;              // its ObjectId
    size_t       bits = 0;
    bool         round_trip = false;      // the bits read back to the values the server holds
    std::map<uint16_t, repl::Value> values;   // what the bits say
    std::map<std::string, uint16_t> names;    // the property names of those handles
};

struct Open {
    std::string        who;
    bool               opened = false;
    std::string        archetype;           // the Blueprint's export path
    uint64_t           archetype_id = 0;
    std::vector<Block> blocks;              // [0] the actor's
    std::set<uint64_t> objects;             // every ObjectId the open names for an object of the actor's own (the actor, its controller and cylinder, its components)
    bool               unique = true;       // none was named twice within the actor
};

inline std::string name_of(const aoc::protocol::schema::ClassSchema& schema, uint16_t handle) {
    const aoc::protocol::schema::RepCommand* c = schema.command(static_cast<uint32_t>(handle));
    return c && c->path ? std::string(c->path) : std::string();
}

/// Writes the actor's open and reads each block back.
inline Open read_open(world::WorldActor& a, const std::string& who) {
    Open o;
    o.who = who;
    repl::ActorShadow shadow;
    repl::ExportAcks acks;
    bool failed = false;
    const auto emission = repl::open_actor(a.actor, shadow, acks, &failed);
    o.opened = emission.has_value() && !failed;
    o.archetype = a.npc.archetype;
    if (!a.actor.open.archetype.empty()) o.archetype_id = a.actor.open.archetype.front().guid.ObjectId;
    repl::ActorShadow blocks_shadow;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_open_blocks(a.actor, blocks_shadow, blocks)) {
        o.opened = false;
        return o;
    }
    const auto name_object = [&](uint64_t id) { o.unique = o.unique && id != 0 && o.objects.insert(id).second; };
    name_object(a.actor.guid.ObjectId);
    name_object(a.npc.controller);
    name_object(a.npc.collision_cylinder);
    for (const repl::ContentBlock& b : blocks) {
        const repl::ObjectState& original = b.sub ? b.sub->obj : a.actor.obj;
        Block out;
        out.cls = original.schema ? original.schema->name : "";
        out.bits = b.payload.bit_pos();
        if (b.sub) {
            out.name = b.sub->name;
            out.checksum = b.sub->checksum;
            out.dynamic = b.sub->dynamic_class.has_value();
            out.object = b.sub->guid.ObjectId;
            name_object(out.object);
        } else {
            out.object = a.actor.guid.ObjectId;
        }
        if (original.schema && b.has_rep_layout) {
            const auto read = repl::load_object_state(*original.schema, b.payload.data(), b.payload.bit_pos(), true);
            if (read) {
                out.values = read->state.values();
                out.round_trip = read->state.values() == original.state.values();
                for (const auto& [handle, value] : out.values) out.names[name_of(*original.schema, handle)] = handle;
            }
        } else {
            out.round_trip = original.state.empty();   // (a block with no layout carries nothing the server set)
        }
        o.blocks.push_back(std::move(out));
    }
    return o;
}

inline const Block* block_of(const Open& o, const std::string& cls) {
    for (const Block& b : o.blocks) {
        if (b.cls == cls) return &b;
    }
    return nullptr;
}

/// The names of the properties whose values differ between two blocks (a property one has and the other has not counts), by name.
inline std::set<std::string> differing(const Block& a, const Block& b) {
    std::set<std::string> out;
    for (const auto& [name, handle] : a.names) {
        const auto other = b.names.find(name);
        if (other == b.names.end() || !(a.values.at(handle) == b.values.at(other->second))) out.insert(name);
    }
    for (const auto& [name, handle] : b.names) {
        if (a.names.find(name) == a.names.end()) out.insert(name);
    }
    return out;
}

/// The alignments an actor's AlignmentComponent holds.
inline repl::AlignmentContainer alignments_of(const world::WorldActor& a) {
    for (const repl::Subobject& sub : a.actor.subobjects) {
        if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UAlignmentComponent") continue;
        if (const repl::Value* v = sub.obj.state.get(*sub.obj.schema, "Alignments")) {
            if (const auto* c = v->get_if<repl::AlignmentContainer>()) return *c;
        }
    }
    return {};
}

inline std::string joined(const std::set<std::string>& names) {
    std::string out;
    for (const std::string& n : names) out += (out.empty() ? "" : ", ") + n;
    return out.empty() ? "-" : out;
}

}  // namespace summon_open

// O1: the open.  One Spider_MiniFrost, made the world's way beside a Frost Spider, opened and read back, and compared with the plain Spider's and the pet's.
void test_the_spiderlings_open_is_the_pets_and_the_plain_spiders_with_the_owner_relation_and_nothing_new(Fixture& f) {
    std::printf("the Spider_MiniFrost's open: written block by block and read back, compared with the plain Spider's and the Summoner's pet's, component by component\n");
    namespace so = summon_open;
    frost_summons::Arena arena(f);
    CHECK(arena.start(), "the Frost Spider's world is made");
    if (!arena.caster) return;
    // the creature as the world makes it, with nothing of the AI done to it yet
    world::WorldActor* spider = arena.field.w.registry.find(arena.caster);
    CHECK(spider != nullptr, "the Frost Spider is in the registry");
    if (!spider) return;
    combat::MinionRequest req;
    req.creator = arena.caster;
    req.archetype = frost_summons::mini_path();
    req.x = spider->x - 100;
    req.y = spider->y + 50;
    req.z = spider->z - 96;
    req.yaw_degrees = 180;
    req.level = spider->npc.level;
    req.name = "Weaverling";
    req.owner_name = "Frost Spider";
    std::string error;
    const uint64_t first = spawns::make_minion(arena.host, req, error);
    SUMMON_CHECKF(first != 0, "the world's maker makes a Spider_MiniFrost (%s)", error.c_str());
    req.y = spider->y - 50;
    req.yaw_degrees = 0;
    const uint64_t second = spawns::make_minion(arena.host, req, error);
    SUMMON_CHECKF(second != 0, "and a second (%s)", error.c_str());
    if (!first || !second) return;
    world::WorldActor* mini = arena.field.w.registry.find(first);
    world::WorldActor* mini2 = arena.field.w.registry.find(second);
    CHECK(mini && mini2, "both are in the registry (it refuses an actor whose cylinder or component another holds)");
    if (!mini || !mini2) return;

    // the plain Spider as the world opens it, and the pet as the session opens it (the code of session/player_pets.cpp, mirrored)
    content::NpcAssetRow asset;
    asset.archetype_path = std::string(frost_summons::kGiantDir) + "Spider.Default__Spider_C";
    const spawns::OpenTemplate* plain_open = arena.field.made.generic->template_for(asset);
    CHECK(plain_open != nullptr, "the world has the plain Spider's template");
    const pets::Definition& def = pets::kDefinitions[0];
    content::NpcAssetRow pet_asset;
    pet_asset.archetype_path = def.archetype;
    const spawns::OpenTemplate* pet_open = arena.field.made.generic->template_for(pet_asset);
    CHECK(pet_open != nullptr, "the world has the pet's template");
    if (!plain_open || !pet_open) return;
    spawns::InstanceParams p;
    p.x = spider->x + 400;
    p.y = spider->y;
    p.z = spider->z;
    p.level = spider->npc.level;
    p.server_id = 60;
    p.clear_population = true;
    auto plain = spawns::instantiate(*plain_open, arena.host.mint, p, error);
    CHECKF(plain.has_value(), "the plain Spider is instantiated (%s)", error.c_str());
    p.name = def.name;
    auto pet = spawns::instantiate(*pet_open, arena.host.mint, p, error);
    CHECKF(pet.has_value(), "the pet is instantiated (%s)", error.c_str());
    if (!plain || !pet) return;
    {   // the pet's owner relation as the session writes it (here its owner is the Frost Spider: its guid words and its name)
        std::array<uint32_t, 4> words = {0, 0, 0, 0};
        {
            const so::Open caster_for_words = so::read_open(*spider, "Frost Spider");
            const so::Block* ci = so::block_of(caster_for_words, "UNPCInfo");
            const char* gn[4] = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D"};
            for (size_t i = 0; ci && i < 4; ++i) {
                const auto it = ci->names.find(gn[i]);
                const int64_t* n = it == ci->names.end() ? nullptr : ci->values.at(it->second).get_if<int64_t>();
                words[i] = n ? static_cast<uint32_t>(static_cast<int32_t>(*n)) : 0u;
            }
        }
        for (auto& s : pet->actor.subobjects) {
            if (!s.obj.schema) continue;
            auto set = [&](const char* path, repl::Value value) { return s.obj.state.set(*s.obj.schema, path, std::move(value)); };
            const std::string cls = s.obj.schema->name;
            if (cls == "UNPCInfo") set("CreatureOwnerName", repl::Value::str("Owner"));
            if (cls == "UAlignmentComponent") {   // as session/player_pets.cpp writes it: what its owner is, and its own character alignment names its owner
                set("InheritedAlignments", repl::Value(so::alignments_of(*spider)));
                const repl::Value* held = s.obj.state.get(*s.obj.schema, "Alignments");
                repl::AlignmentContainer alignments = held && held->get_if<repl::AlignmentContainer>() ? *held->get_if<repl::AlignmentContainer>() : repl::AlignmentContainer{};
                const repl::GuidValue owner{words[0], words[1], words[2], words[3]};
                bool named = false;
                for (auto& inst : alignments.instances) {
                    if (inst.key != bootstrap::kAlignmentKeyCharacter) continue;
                    inst.guids.push_back(owner);
                    named = true;
                }
                if (!named) alignments.instances.push_back({bootstrap::kAlignmentKeyCharacter, {owner}});
                set("Alignments", repl::Value(std::move(alignments)));
            }
            if (cls == "UNPCSecondaryInfo") {
                const char* paths[] = {"CreatureOwnerGuid.A", "CreatureOwnerGuid.B", "CreatureOwnerGuid.C", "CreatureOwnerGuid.D"};
                for (size_t i = 0; i < 4; ++i) set(paths[i], repl::Value::i64(static_cast<int32_t>(words[i])));
                set("PetSpawnerEffectId", repl::Value::i64(def.effect));
            }
        }
        pet->actor.obj.state.set(*pet->actor.obj.schema, "Instigator", repl::Value(spider->actor.guid));
    }
    const so::Open m = so::read_open(*mini, "Spider_MiniFrost");
    const so::Open s = so::read_open(*plain, "plain Spider");
    const so::Open t = so::read_open(*pet, "pet");
    SUMMON_CHECK(m.opened && s.opened && t.opened, "the three opens assemble (the replicator writes each as a client is sent it)");
    SUMMON_CHECKF(m.blocks.size() == s.blocks.size() && m.blocks.size() == t.blocks.size(), "the same number of blocks: the actor and its subobjects (%zu, %zu, %zu)", m.blocks.size(), s.blocks.size(), t.blocks.size());
    for (const so::Open* o : {&m, &s, &t}) {
        bool all = true;
        for (const so::Block& b : o->blocks) all = all && b.round_trip;
        SUMMON_CHECKF(all && o->unique, "%s: every block reads back to the values the server holds, and no object is named twice (%zu blocks)", o->who.c_str(), o->blocks.size());
    }
    // the table: component by component.  The minion, the plain Spider and the pet are made by the same code (instantiate) from the world's templates; what the minion may add to the pet's open is nothing, and what
    // its values may differ in is its own (the instance's values), its owner relation and its abilities.
    std::string table_text;   // the table as text, for a failure message to carry it
    const auto row_text = [&](const char* a, const char* b, const char* c, size_t d, size_t e, size_t g, const std::string& h) {
        char line[1600];
        std::snprintf(line, sizeof line, "  %-22s %-26s %-10s %6zu %6zu %6zu  %s\n", a, b, c, d, e, g, h.c_str());
        table_text += line;
        std::printf("%s", line);
    };
    std::printf("  %-22s %-26s %-10s %6s %6s %6s  %s\n", "component", "stable name", "checksum", "mini", "spider", "pet", "properties that differ from the plain Spider's beside the instance's own (m s p: set in the minion, the spider, the pet)");
    const std::set<std::string> own = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D", "ReplicatedMovement", "ReplicatedServerLastTransformUpdateTimeStamp", "Owner", "Controller", "Level", "CharacterName", "ServerId", "CurrentMovementInput"};   // (the last is written by the NPC world to a creature it moves: the plain Spider and the pet here were never put in it)
    const std::set<std::string> relation = {"CreatureOwnerName", "CreatureOwnerGuid.A", "CreatureOwnerGuid.B", "CreatureOwnerGuid.C", "CreatureOwnerGuid.D", "Alignments", "InheritedAlignments", "Instigator", "ReplicatedRecordsToLoad"};
    const size_t blocks = std::min({m.blocks.size(), s.blocks.size(), t.blocks.size()});
    std::set<std::string> new_over_both, missing_vs_plain, unexpected;
    for (size_t i = 0; i < blocks; ++i) {
        const so::Block &bm = m.blocks[i], &bs = s.blocks[i], &bt = t.blocks[i];
        SUMMON_CHECKF(bm.cls == bs.cls && bm.cls == bt.cls && bm.name == bs.name && bm.name == bt.name && bm.checksum == bs.checksum && bm.checksum == bt.checksum && bm.dynamic == bs.dynamic && bm.dynamic == bt.dynamic,
                      "block %zu is the same component in all three: %s '%s' (checksums %u, %u, %u)", i, bm.cls.c_str(), bm.name.c_str(), bm.checksum, bs.checksum, bt.checksum);
        std::set<std::string> diff = so::differing(bm, bs);   // against the plain Spider: the open the world makes for every spider
        for (const std::string& n : own) diff.erase(n);
        std::string shown;
        for (const std::string& n : diff) {
            const bool in_m = bm.names.count(n) != 0, in_s = bs.names.count(n) != 0, in_t = bt.names.count(n) != 0;
            shown += (shown.empty() ? "" : ", ") + n + " (" + (in_m ? "m" : "-") + (in_s ? "s" : "-") + (in_t ? "p" : "-") + ")";
            if (relation.count(n) == 0) unexpected.insert(bm.cls + "." + shown.substr(shown.rfind(n)));
        }
        row_text(bm.cls.c_str(), bm.name.c_str(), std::to_string(bm.checksum).c_str(), bm.names.size(), bs.names.size(), bt.names.size(), shown.empty() ? std::string("-") : shown);
        for (const auto& [n, h] : bm.names) {   // what the minion sets that neither the plain Spider's open nor the pet's does: nothing new
            if (bs.names.find(n) == bs.names.end() && bt.names.find(n) == bt.names.end() && own.count(n) == 0 && relation.count(n) == 0) new_over_both.insert(bm.cls + "." + n);
        }
        for (const auto& [n, h] : bs.names) {   // what the plain Spider sets that the minion does not
            if (bm.names.find(n) == bm.names.end()) missing_vs_plain.insert(bm.cls + "." + n);
        }
    }
    SUMMON_CHECKF(new_over_both.empty(), "the minion sets no property that neither the plain Spider's open nor the pet's sets (new: %s)", so::joined(new_over_both).c_str());
    SUMMON_CHECKF(missing_vs_plain.empty(), "the minion sets every property the plain Spider's open sets (missing: %s)", so::joined(missing_vs_plain).c_str());
    SUMMON_CHECKF(unexpected.empty(), "its values differ from the plain Spider's only in the instance's own, the owner relation and the abilities (unexpected: %s)", so::joined(unexpected).c_str());
    std::printf("  (template of the plain Spider: %s)\n", plain_open->capture != 0 ? "a recorded open" : "the world's generic one");
    // the Blueprint: the Spider_MiniFrost's own export, not the plain Spider's nor the pet's; the archetype is a path the client loads, its checksum 0
    SUMMON_CHECK(mini->actor.open.archetype.size() >= 2 && mini->actor.open.archetype.front().name == "Default__Spider_MiniFrost_C", "the open names the Spider_MiniFrost's class default object");
    SUMMON_CHECK(mini->actor.open.archetype.front().checksum == 0 && m.archetype_id != s.archetype_id && m.archetype_id != t.archetype_id, "with its own NetGUID and checksum 0 (the client takes a zero checksum), not the plain Spider's or the pet's");
    SUMMON_CHECK(mini->actor.open.archetype.front().guid.ObjectId == mini2->actor.open.archetype.front().guid.ObjectId, "the two spiderlings share the one export of their Blueprint");
    // no object is held by two actors: a reused cylinder is the shape of a NetGuidMismatch
    std::set<uint64_t> seen;
    bool distinct = true;
    for (const so::Open* o : {&m, &s, &t}) {
        for (const uint64_t id : o->objects) distinct = distinct && seen.insert(id).second;
    }
    const so::Open m2 = so::read_open(*mini2, "second Spider_MiniFrost");
    for (const uint64_t id : m2.objects) distinct = distinct && seen.insert(id).second;
    SUMMON_CHECKF(distinct && m2.unique, "no ObjectId (actor, controller, collision cylinder, components) is held by two of the four actors (%zu objects)", seen.size());
    SUMMON_CHECK(arena.field.w.registry.find_by_component(mini->npc.collision_cylinder) == mini && arena.field.w.registry.find_by_component(mini2->npc.collision_cylinder) == mini2 && mini->npc.collision_cylinder != mini2->npc.collision_cylinder,
                 "each cylinder names its own spiderling");
    // the values: its own name and level, the Blueprint's alignments, the owner relation of its caster, its one attack
    const so::Block* info = so::block_of(m, "UNPCInfo");
    const so::Block* second_info = so::block_of(m, "UNPCSecondaryInfo");
    const so::Block* align = so::block_of(m, "UAlignmentComponent");
    const so::Block* ability = so::block_of(m, "UAoCAbilityComponent");
    SUMMON_CHECK(info && second_info && align && ability, "the open has the info, secondary info, alignment and ability components");
    if (!info || !second_info || !align || !ability) return;
    const auto text_of = [](const so::Block& b, const char* name) -> std::string {
        const auto it = b.names.find(name);
        const repl::Value* v = it == b.names.end() ? nullptr : &b.values.at(it->second);
        const std::string* s = v ? v->get_if<std::string>() : nullptr;
        return s ? *s : std::string("(not set)");
    };
    const auto int_of_block = [](const so::Block& b, const char* name) -> int64_t {
        const auto it = b.names.find(name);
        const repl::Value* v = it == b.names.end() ? nullptr : &b.values.at(it->second);
        const int64_t* n = v ? v->get_if<int64_t>() : nullptr;
        return n ? *n : INT64_MIN;
    };
    SUMMON_CHECKF(text_of(*info, "CharacterName") == "Weaverling" && int_of_block(*info, "Level") == spider->npc.level, "it is called Weaverling and has the spider's level (%s, %lld)", text_of(*info, "CharacterName").c_str(), static_cast<long long>(int_of_block(*info, "Level")));
    SUMMON_CHECKF(text_of(*info, "CreatureOwnerName") == "Frost Spider", "its owner's name is the spider's (%s)", text_of(*info, "CreatureOwnerName").c_str());
    const so::Open caster_open = so::read_open(*spider, "Frost Spider");
    const so::Block* caster_info = so::block_of(caster_open, "UNPCInfo");
    std::array<uint32_t, 4> words = {0, 0, 0, 0};
    const char* guid_names[4] = {"CharacterGuid.A", "CharacterGuid.B", "CharacterGuid.C", "CharacterGuid.D"};
    if (caster_info) {
        for (size_t i = 0; i < 4; ++i) words[i] = static_cast<uint32_t>(static_cast<int32_t>(int_of_block(*caster_info, guid_names[i])));
    }
    bool owner_guid = caster_info != nullptr;
    const char* owner_names[4] = {"CreatureOwnerGuid.A", "CreatureOwnerGuid.B", "CreatureOwnerGuid.C", "CreatureOwnerGuid.D"};
    for (int i = 0; owner_guid && i < 4; ++i) owner_guid = int_of_block(*second_info, owner_names[i]) == int_of_block(*caster_info, guid_names[i]) && int_of_block(*caster_info, guid_names[i]) != INT64_MIN;
    SUMMON_CHECK(owner_guid, "its CreatureOwnerGuid is the spider's CharacterGuid, word for word");
    const auto bp = f.motion.find(frost_summons::mini_path());
    const auto alignment_ids = [](const repl::Value* v) {
        std::set<std::string> out;
        const auto* c = v ? v->get_if<repl::AlignmentContainer>() : nullptr;
        if (c) {
            for (const auto& inst : c->instances) {
                out.insert(std::to_string(inst.key) + ":" + std::to_string(inst.guids.size()));
            }
        }
        return out;
    };
    const auto held = align->names.find("Alignments");
    const auto inherited = align->names.find("InheritedAlignments");
    const auto caster_held = so::block_of(caster_open, "UAlignmentComponent");
    SUMMON_CHECK(held != align->names.end() && inherited != align->names.end() && caster_held && caster_held->names.count("Alignments") == 1, "it has its own alignments and inherits its owner's");
    if (held != align->names.end() && inherited != align->names.end() && caster_held && caster_held->names.count("Alignments") == 1) {
        SUMMON_CHECK(align->values.at(inherited->second) == caster_held->values.at(caster_held->names.at("Alignments")), "InheritedAlignments is what the Frost Spider's AlignmentComponent holds, as the pet inherits its owner's");
        const repl::Value own = align->values.at(held->second);
        const auto* c = own.get_if<repl::AlignmentContainer>();
        bool names_owner = false;
        if (c) {
            for (const auto& inst : c->instances) {
                if (inst.key != bootstrap::kAlignmentKeyCharacter) continue;
                for (const repl::GuidValue& g : inst.guids) names_owner = names_owner || (g.a == words[0] && g.b == words[1] && g.c == words[2] && g.d == words[3]);
            }
        }
        SUMMON_CHECKF(c && names_owner, "its own character alignment names its owner (%s)", c ? "listed" : "no container");
        (void)alignment_ids;
    }
    SUMMON_CHECK(bp.has_value() && bp->half_height == 96 && bp->radius == 20, "the Blueprint's capsule is 20 cm by 96 cm (the plain Spider's is 34 by 96, the pet's 45 by 100)");
    const auto list = ability->names.find("ReplicatedRecordsToLoad");
    const repl::ArrayValue* records = list == ability->names.end() ? nullptr : ability->values.at(list->second).get_if<repl::ArrayValue>();
    SUMMON_CHECKF(records && records->elements.size() == 1 && records->elements[0].values.count(1) != 0 && records->elements[0].values.at(1) == repl::Value::i64(frost_summons::kMiniBite),
                  "its ability list is Bite alone, the one attack its tree has (%zu records)", records ? records->elements.size() : size_t(0));
    // the capsule and the creature's size are the Blueprint's, from the table the world reads: they are what the pet and the plain Spider are made from too
    const auto spider_bp = f.motion.find(std::string(frost_summons::kGiantDir) + "Spider.Default__Spider_C");
    const auto pet_bp = f.motion.find(def.archetype);
    if (bp && spider_bp && pet_bp) {
        std::printf("  Blueprint rows: radius %.0f / half-height %.0f / scale %.2f (Spider_MiniFrost); %.0f / %.0f / %.2f (plain Spider); %.0f / %.0f / %.2f (pet)\n", bp->radius, bp->half_height, bp->default_scale, spider_bp->radius,
                    spider_bp->half_height, spider_bp->default_scale, pet_bp->radius, pet_bp->half_height, pet_bp->default_scale);
    }
}

AOC_REGISTER_TEST(test_the_spiderlings_open_is_the_pets_and_the_plain_spiders_with_the_owner_relation_and_nothing_new);
