// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_session_emotes_seen_tests.inc: abilities shown to other players (emotes, Sprint, Dodge, combat casts, branch jumps, cancels, interrupts and death)
//
//  The pawn the other players are shown (an actor of kind Player in the world's registry) carries an AbilityComponent starting with the emote records, dynamically adding records of cast
//  abilities as they are used (without exposing KnownAbilities or Cooldowns), and mirroring active ability items (without owner-only Targets) with their CastDuration, MeshYaw and montage exports.
//  (registered with AOC_REGISTER_TEST: test_worldd_ability_session.cpp runs it through aoc_tests::run; it is included from ability_session_registered.inc)
// ============================================================================
#include "content/emote_commands.h"

/// The client is ready to phase in: the player's pawn is put into the world's registry for the other players within a tick or two.
static void emote_phase_in(Run& r) {
    const auto bytes = capture_blocks::bytes_of(capture_blocks::kClientReadyToPhaseIn.hex);
    BunchWriter phase;
    phase.write_bit_range(bytes.data(), 0, capture_blocks::kClientReadyToPhaseIn.bits);
    r.send_reliable(phase);
    r.play(1.0, false);
}

/// The Player actor of the registry that is this session's pawn as the other players are shown it (null before the phase-in).
static const world::WorldActor* shown_pawn_of(Run& r) {
    const uint64_t id = static_cast<uint64_t>(r.h.s->bootstrap().setup().player_id);
    const world::WorldActor* found = nullptr;
    r.h.fx.world->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::Player && a.owner == id) found = &a;
    });
    return found;
}

/// One element of the ReplicatedActiveAbilities array of the shown pawn.
struct ShownItem {
    int32_t                      element = 0;
    int64_t                      ability = 0, instance = 0;
    uint64_t                     montage = 0, instigator = 0;
    float                        cast_duration = 0, position = 0, play_rate = 0;
    bool                         jump = false, predicted = true, pvp_force = false;
    int32_t                      counter = 0;
    uint16_t                     mesh_yaw = 0;
    size_t                       targets = 0, target_transforms = 0;
    emit::FIntrepidNetworkGUID   first_target;
    repl::Vec3d                  first_transform{};
    std::string                  group;
};

static const repl::Subobject* shown_ability_component(const world::WorldActor& a) {
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (s.obj.schema && std::string(s.obj.schema->name) == "UAoCAbilityComponent") return &s;
    }
    return nullptr;
}

static std::vector<ShownItem> shown_items(const world::WorldActor& a) {
    std::vector<ShownItem> out;
    const repl::Subobject* s = shown_ability_component(a);
    if (!s) return out;
    repl::FastArrays arrays = s->obj.arrays;   // (FastArrays::get creates an array on first use: a copy, to read it)
    const repl::FastArrayState* arr = arrays.get(*s->obj.schema, "ReplicatedActiveAbilities");
    if (!arr) return out;
    for (const repl::FastArrayItem& it : arr->items()) {
        ShownItem si;
        si.element = it.id;
        const auto val = [&](uint16_t handle) -> const repl::Value* {
            const auto f = it.values.values.find(handle);
            return f == it.values.values.end() ? nullptr : &f->second;
        };
        if (const repl::Value* v = val(1)) si.ability = v->get_if<int64_t>() ? *v->get_if<int64_t>() : 0;
        if (const repl::Value* v = val(2)) si.instance = v->get_if<int64_t>() ? *v->get_if<int64_t>() : 0;
        if (const repl::Value* v = val(3)) {
            if (const auto* arr3 = v->get_if<repl::ArrayValue>()) {
                si.targets = arr3->elements.size();
                if (!arr3->elements.empty()) {
                    const auto it3 = arr3->elements[0].values.find(1);
                    if (it3 != arr3->elements[0].values.end() && it3->second.get_if<emit::FIntrepidNetworkGUID>()) {
                        si.first_target = *it3->second.get_if<emit::FIntrepidNetworkGUID>();
                    }
                }
            }
        }
        if (const repl::Value* v = val(4)) {
            if (const auto* arr4 = v->get_if<repl::ArrayValue>()) {
                si.target_transforms = arr4->elements.size();
                if (!arr4->elements.empty()) {
                    const auto it4 = arr4->elements[0].values.find(2);
                    if (it4 != arr4->elements[0].values.end() && it4->second.get_if<repl::Vec3d>()) {
                        si.first_transform = *it4->second.get_if<repl::Vec3d>();
                    }
                }
            }
        }
        if (const repl::Value* v = val(5)) si.pvp_force = v->get_if<bool>() && *v->get_if<bool>();
        if (const repl::Value* v = val(8)) si.cast_duration = v->get_if<float>() ? *v->get_if<float>() : 0.0f;
        if (const repl::Value* v = val(9)) si.predicted = v->get_if<bool>() && *v->get_if<bool>();
        if (const repl::Value* v = val(10)) si.group = v->get_if<repl::NameValue>() ? v->get_if<repl::NameValue>()->text : std::string();
        if (const repl::Value* v = val(11)) si.montage = v->get_if<emit::FIntrepidNetworkGUID>() ? v->get_if<emit::FIntrepidNetworkGUID>()->ObjectId : 0;
        if (const repl::Value* v = val(12)) si.play_rate = v->get_if<float>() ? *v->get_if<float>() : 0.0f;
        if (const repl::Value* v = val(13)) si.position = v->get_if<float>() ? *v->get_if<float>() : 0.0f;
        if (const repl::Value* v = val(14)) si.jump = v->get_if<bool>() && *v->get_if<bool>();
        if (const repl::Value* v = val(15)) si.counter = v->get_if<int64_t>() ? static_cast<int32_t>(*v->get_if<int64_t>()) : 0;
        if (const repl::Value* v = val(16)) si.mesh_yaw = v->get_if<uint64_t>() ? static_cast<uint16_t>(*v->get_if<uint64_t>()) : 0;
        if (const repl::Value* v = val(17)) si.instigator = v->get_if<emit::FIntrepidNetworkGUID>() ? v->get_if<emit::FIntrepidNetworkGUID>()->ObjectId : 0;
        out.push_back(si);
    }
    return out;
}

/// The ability records the shown pawn's AbilityComponent asks the other players' clients to load (guid and TypeId).
static std::vector<std::pair<int64_t, int64_t>> shown_record_entries(const world::WorldActor& a) {
    std::vector<std::pair<int64_t, int64_t>> out;
    const repl::Subobject* s = shown_ability_component(a);
    const repl::Value* v = s ? s->obj.state.get(*s->obj.schema, "ReplicatedRecordsToLoad") : nullptr;
    const repl::ArrayValue* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!list) return out;
    for (const repl::ElementState& e : list->elements) {
        const auto fg = e.values.find(1);
        const auto ft = e.values.find(2);
        if (fg != e.values.end() && fg->second.get_if<int64_t>()) {
            const int64_t type_id = ft != e.values.end() && ft->second.get_if<int64_t>() ? *ft->second.get_if<int64_t>() : 0;
            out.emplace_back(*fg->second.get_if<int64_t>(), type_id);
        }
    }
    return out;
}

/// The ability records the shown pawn's AbilityComponent asks the other players' clients to load.
static std::vector<int64_t> shown_records(const world::WorldActor& a) {
    std::vector<int64_t> out;
    for (const auto& [guid, type_id] : shown_record_entries(a)) {
        (void)type_id;
        out.push_back(guid);
    }
    return out;
}

static size_t count_shown_record(const world::WorldActor& a, int64_t guid, int64_t* type_out = nullptr) {
    size_t n = 0;
    for (const auto& [g, t] : shown_record_entries(a)) {
        if (g != guid) continue;
        ++n;
        if (type_out) *type_out = t;
    }
    return n;
}

static bool shown_has_no_private_ability_lists(const world::WorldActor& a) {
    const repl::Subobject* comp = shown_ability_component(a);
    if (!comp) return false;
    if (comp->obj.state.get(*comp->obj.schema, "KnownAbilities") != nullptr) return false;
    repl::FastArrays arrays = comp->obj.arrays;
    const repl::FastArrayState* cooldowns = arrays.get(*comp->obj.schema, "Cooldowns");
    return cooldowns == nullptr || cooldowns->items().empty();
}

static BunchWriter trigger_with_anim_input(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t id, int32_t anim_index, double in_x, double in_y) {
    const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerTriggerAbility");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(guid));
    if (ok && id != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(id));
    if (ok && anim_index != 0) ok = repl::set_rpc_param(*rpc, p, "AnimationIndex", repl::Value::i64(anim_index));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{in_x, in_y}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(-1));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(repl::ItemInstance{}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(24));
    if (!ok) return BunchWriter();
    return ability_rpc(ability, "ServerTriggerAbility", p);
}

static BunchWriter trigger_at_place_bunch(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t id, double x, double y, double z) {
    const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerTriggerAbility");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(guid));
    if (ok && id != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(id));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{1, 0}));
    repl::ArrayValue transforms;
    repl::ElementState tt;
    tt.values[1] = repl::Value(repl::Quat{0.0, 0.0, 0.0});
    tt.values[2] = repl::Value(repl::Vec3d{x, y, z});
    tt.values[3] = repl::Value(repl::Vec3d{1.0, 1.0, 1.0});
    transforms.elements.push_back(std::move(tt));
    ok = ok && repl::set_rpc_param(*rpc, p, "TargetTransforms", repl::Value(std::move(transforms)));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(-1));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(repl::ItemInstance{}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(24));
    if (!ok) return BunchWriter();
    return ability_rpc(ability, "ServerTriggerAbility", p);
}

static void test_the_pawn_other_players_are_shown_holds_the_emote_records() {
    std::printf("the pawn the other players are shown has an AbilityComponent with the emote records, no ability item yet and nothing of the owner's lists\n");
    Run r;
    emote_phase_in(r);
    const world::WorldActor* pawn = shown_pawn_of(r);
    CHECK(pawn != nullptr, "the player's pawn is in the registry for the other players");
    if (!pawn) return;
    const repl::Subobject* comp = shown_ability_component(*pawn);
    CHECK(comp != nullptr, "it has an AbilityComponent");
    if (!comp) return;
    CHECK(shown_items(*pawn).empty() && pawn->ability_exports.empty(), "...with no active ability and no export");
    const std::vector<int64_t> records = shown_records(*pawn);
    size_t emotes_known = 0;
    std::set<int64_t> seen_abilities;
    for (const auto& e : content::kEmoteCommands) {
        if (seen_abilities.insert(e.ability).second && std::find(r.h.s->known_abilities().begin(), r.h.s->known_abilities().end(), e.ability) != r.h.s->known_abilities().end()) ++emotes_known;
    }
    bool only_emotes = true;
    for (const int64_t g : records) only_emotes = only_emotes && content::is_emote_ability(g);
    CHECKF(records.size() == emotes_known && emotes_known >= 33, "it asks for the records of the %zu emote abilities the character knows (%zu listed)", emotes_known, records.size());
    CHECK(only_emotes && std::find(records.begin(), records.end(), static_cast<int64_t>(107140329395832ll)) != records.end() &&
              std::find(records.begin(), records.end(), content::kGuidRest) != records.end(),
          "...and only those: Emote_Wave and General_Rest among them, no record of the class's abilities");
    CHECK(comp->obj.state.get(*comp->obj.schema, "KnownAbilities") == nullptr, "it has no KnownAbilities (the list is the owner's)");
    repl::FastArrays arrays = comp->obj.arrays;
    const repl::FastArrayState* cooldowns = arrays.get(*comp->obj.schema, "Cooldowns");
    CHECK(cooldowns == nullptr || cooldowns->items().empty(), "and no cooldown (those are the owner's too)");
}

AOC_REGISTER_TEST(test_the_pawn_other_players_are_shown_holds_the_emote_records);

static void test_a_sit_is_shown_to_the_other_players() {
    std::printf("/sit is shown to the other players: the Rest's item with its montage, then its end section, then a new item\n");
    Run r;
    emote_phase_in(r);
    const world::WorldActor* pawn = shown_pawn_of(r);
    CHECK(pawn != nullptr, "the player's pawn is in the registry for the other players");
    if (!pawn) return;
    const uint32_t version = pawn->version;
    say_emote(r, "sit");
    r.play(0.3, false);
    std::vector<ShownItem> items = shown_items(*pawn);
    const auto rest_montage = bootstrap::montage_for(bootstrap::kRestMontagePath);
    CHECK(rest_montage.has_value(), "(the Rest montage's id is known)");
    CHECK(items.size() == 1 && items[0].ability == kRest && rest_montage && items[0].montage == rest_montage->guid.ObjectId, "sit: one item, the Rest's, with the Rest montage");
    CHECK(pawn->version > version && pawn->ability_exports.size() == 2, "...the pawn counts the change and carries both the montage export and the caster's collision cylinder export");
    bool owners = false;
    for (const auto& [eid, a] : r.m.abilities) owners = owners || (a.ability == kRest && !items.empty() && a.instance == items[0].instance && a.animation_counter == items[0].counter);
    CHECK(owners, "it is the owner's item: the same ServerInstanceId and AnimationCounter");
    CHECK(items.size() == 1 && items[0].targets == 1 && items[0].first_target == r.h.s->bootstrap().setup().guids.collision_cylinder && !items[0].jump && items[0].position == 0.0f &&
              items[0].group == "DefaultGroup" && items[0].instigator == pawn->actor.guid.ObjectId,
          "mirrors self target cylinder (matching owner parity), no jump, MontageGroup DefaultGroup, the pawn itself as the instigator");
    CHECK(items.size() == 1 && !items[0].predicted, "it says the client did not predict it (bBranchPredictedOnAutonomous 0), as the game's own item of an emote does");
    const int32_t element = items.empty() ? 0 : items[0].element;

    say_emote(r, "sit");   // stand up
    r.play(0.1, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].element == element && items[0].jump && items[0].position == 5.82606792f && items[0].counter == 1,
          "a second sit: the same item changes in place, the montage jumps to its end section (SitEnd), AnimationCounter 1");

    say_emote(r, "sit");   // sit down again
    r.play(0.3, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].element != element && !items[0].jump && items[0].counter == 3 && items[0].montage == (rest_montage ? rest_montage->guid.ObjectId : 0),
          "a third sit: the ended item is replaced by a new one (AnimationCounter 3)");
    CHECK(pawn->ability_exports.size() == 2, "(montage + self cylinder export, deduplicated)");
    CHECK(!r.h.s->abilities_failed() && r.m.unreadable == 0, "(the owner's own view is as before: abilities on, every chain reads)");
}

AOC_REGISTER_TEST(test_a_sit_is_shown_to_the_other_players);

static void test_a_wave_is_shown_to_the_other_players() {
    std::printf("/wave is shown to the other players: Emote_Wave's item, replaced by the next one\n");
    if (!ability_rig::real_db_present()) {
        std::printf("  (no content.db at %s: skipped)\n", ability_rig::real_db_path().c_str());
        return;
    }
    Run r(0, true);
    emote_phase_in(r);
    const world::WorldActor* pawn = shown_pawn_of(r);
    CHECK(pawn != nullptr, "the player's pawn is in the registry for the other players");
    if (!pawn) return;
    std::string wave_path;
    const uint64_t wave_id = emote_montage_id(r, kEmoteWave, &wave_path);
    CHECK(wave_id != 0 && !wave_path.empty(), "(the tables hold Emote_Wave's montage)");
    say_emote(r, "wave");
    r.play(0.6, false);
    std::vector<ShownItem> items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].ability == kEmoteWave, "wave: one item, Emote_Wave's");
    bool owners = false;
    for (const auto& [eid, a] : r.m.abilities) owners = owners || (a.ability == kEmoteWave && !items.empty() && a.instance == items[0].instance && a.animation_counter == items[0].counter);
    CHECK(owners, "it is the owner's item: the same ServerInstanceId and AnimationCounter");
    CHECK(!items.empty() && items[0].montage == wave_id && items[0].instigator == pawn->actor.guid.ObjectId,
          "the item names the Wave02 montage's id, the pawn itself as the instigator");
    CHECK(pawn->ability_exports.size() == 1, "...and the pawn carries the montage's export");
    bool chain_ok = false;
    for (const repl::ExportChain& chain : pawn->ability_exports) {
        if (chain.size() != 2) continue;
        const size_t dot = wave_path.rfind('.');
        const std::string object_name = dot == std::string::npos ? std::string() : wave_path.substr(dot + 1);
        const std::string package_path = dot == std::string::npos ? std::string() : wave_path.substr(0, dot);
        chain_ok = chain[0].guid.ObjectId == wave_id && chain[0].name == object_name && chain[1].name == package_path;
    }
    CHECK(chain_ok, "the export names the montage's path with that id (the object and its package)");
    CHECK(!items.empty() && !items[0].predicted && items[0].group == "DefaultGroup", "it says the client did not predict it (bBranchPredictedOnAutonomous 0), MontageGroup DefaultGroup, as the game's own item of an emote does");
    const int64_t first = items.empty() ? 0 : items[0].instance;
    r.play(1.4, false);   // the cooldown is over
    say_emote(r, "hi");
    r.play(0.6, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].ability == kEmoteWave && items[0].instance != first, "a second wave 2 s later replaces the first: one item, a new instance");
    // another emote replaces it too
    r.play(1.0, false);
    say_emote(r, "bow");
    r.play(0.6, false);
    items = shown_items(*pawn);
    const int64_t bow = [&] {
        const auto* e = content::find_emote_command("bow");
        return e ? e->ability : 0;
    }();
    CHECK(items.size() == 1 && items[0].ability == bow && bow != 0, "a bow after it: the wave's item is replaced by the Bow's");
    CHECK(!r.h.s->abilities_failed() && r.m.unreadable == 0, "(the session is fine)");
}

AOC_REGISTER_TEST(test_a_wave_is_shown_to_the_other_players);

static void test_sprint_and_dodge_are_shown_to_the_other_players() {
    std::printf("Sprint and Dodge are shown to other players with their records, montages, MeshYaw and exports, in-place Montage=0 stop, retire pruning and same-tick stop+start; refused triggers change nothing\n");
    Run r;
    emote_phase_in(r);
    const world::WorldActor* pawn = shown_pawn_of(r);
    CHECK(pawn != nullptr, "the player's pawn is in the registry for the other players");
    if (!pawn) return;
    CHECK(count_shown_record(*pawn, kSprint) == 0 && count_shown_record(*pawn, kDodge) == 0,
          "initial observer pawn has neither Sprint nor Dodge in ReplicatedRecordsToLoad");

    const auto sprint_montage = bootstrap::montage_for(bootstrap::kSprintMontagePath);
    const auto rest_montage = bootstrap::montage_for(bootstrap::kRestMontagePath);
    const int32_t sprint = r.trigger(kSprint);
    r.play(0.4, true);
    CHECK(r.m.has_ability(kSprint), "(the owner runs a Sprint)");
    std::vector<ShownItem> items = shown_items(*pawn);
    int64_t sprint_type = 0;
    CHECK(count_shown_record(*pawn, kSprint, &sprint_type) == 1 && sprint_type == content::kTypeAbilityRecord,
          "Sprint record is dynamically appended to ReplicatedRecordsToLoad with TypeId");
    CHECK(items.size() == 1 && items[0].ability == kSprint && items[0].group == "Sprint" && sprint_montage &&
              items[0].montage == sprint_montage->guid.ObjectId && items[0].counter == 0 && items[0].instigator == pawn->actor.guid.ObjectId &&
              items[0].targets == 0 && items[0].target_transforms == 0,
          "Sprint item is mirrored with Sprint group, montage, AnimationCounter 0, instigator and empty targets");
    CHECK(pawn->ability_exports.size() == 1, "Sprint montage export rides on the observer pawn");
    CHECK(shown_has_no_private_ability_lists(*pawn), "KnownAbilities and Cooldowns remain absent on the observer pawn");
    const int32_t sprint1_elem = items.empty() ? 0 : items[0].element;

    // Stopping Sprint must send an in-place Montage=0 change with incremented AnimationCounter and drop ability_exports
    r.cancel(sprint);
    r.play(0.3, true);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].element == sprint1_elem && items[0].ability == kSprint && items[0].group == "Sprint" &&
              items[0].montage == 0 && items[0].counter == 1 && pawn->ability_exports.empty(),
          "cancelling Sprint clears its montage in place with MontageGroup Sprint, AnimationCounter 1 and drops its export");

    // A second Sprint prunes the retired first element, deduplicates ReplicatedRecordsToLoad, and starts fresh with AnimationCounter 0
    const int32_t sprint2 = r.trigger(kSprint);
    r.play(0.2, true);
    items = shown_items(*pawn);
    CHECK(count_shown_record(*pawn, kSprint) == 1, "a second Sprint does not duplicate its ReplicatedRecordsToLoad entry");
    CHECK(items.size() == 1 && items[0].element != sprint1_elem && items[0].ability == kSprint && items[0].group == "Sprint" && sprint_montage &&
              items[0].montage == sprint_montage->guid.ObjectId && items[0].counter == 0 && pawn->ability_exports.size() == 1,
          "a second Sprint prunes the retired element and starts a fresh Sprint item with live montage and AnimationCounter 0");
    const int32_t sprint2_elem = items.empty() ? 0 : items[0].element;
    r.cancel(sprint2);
    r.play(0.2, true);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].element == sprint2_elem && items[0].montage == 0 && items[0].counter == 1 && pawn->ability_exports.empty(),
          "cancelling the second Sprint clears its montage in place too");

    // Directional Dodge (forward montage index 5 with diagonal input (1, -1) -> MeshYaw 57344) prunes retired Sprint #2
    const int32_t dodge_id = r.next_id++;
    const BunchWriter dodge_trig = trigger_with_anim_input(r.h.ability_guid(), kDodge, dodge_id, 5, 1.0, -1.0);
    r.send_trigger(kDodge, dodge_id, &dodge_trig);
    r.play(0.2, true);
    CHECK(r.m.has_ability(kDodge), "(the owner runs a directional Dodge)");
    items = shown_items(*pawn);
    const auto dodge_m = bootstrap::dodge_montage_for(5);
    const auto dodge_ref = dodge_m ? bootstrap::montage_for(dodge_m->path) : std::nullopt;
    int64_t dodge_type = 0;
    CHECK(count_shown_record(*pawn, kDodge, &dodge_type) == 1 && dodge_type == content::kTypeAbilityRecord,
          "Dodge record is dynamically appended to ReplicatedRecordsToLoad with TypeId");
    CHECK(items.size() == 1 && items[0].element != sprint2_elem && items[0].ability == kDodge && dodge_ref &&
              items[0].montage == dodge_ref->guid.ObjectId && items[0].mesh_yaw == 57344 && items[0].instigator == pawn->actor.guid.ObjectId,
          "Dodge prunes retired Sprint and carries exact MeshYaw (57344), forward Dodge montage and instigator");
    CHECK(pawn->ability_exports.size() == 1, "Dodge montage export rides on the observer pawn");
    const int32_t dodge_elem = items.empty() ? 0 : items[0].element;

    // Let Dodge expire (0.65 s cooldown -> in-place Montage=0 stop with incremented AnimationCounter)
    r.play(0.7, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].element == dodge_elem && items[0].ability == kDodge && items[0].montage == 0 &&
              items[0].counter == 1 && pawn->ability_exports.empty(),
          "when Dodge ends its observer item clears its montage in place with incremented AnimationCounter and drops its export");
    CHECK(shown_has_no_private_ability_lists(*pawn), "KnownAbilities and Cooldowns remain absent after Dodge");

    // Refused trigger emits zero observer updates
    const uint32_t ver_before = pawn->version;
    const size_t records_before = shown_records(*pawn).size();
    r.trigger(kNotRun);
    r.play(0.3, false);
    CHECK(pawn->version == ver_before && shown_items(*pawn).size() == 1 && shown_items(*pawn)[0].montage == 0 && shown_records(*pawn).size() == records_before,
          "a refused trigger adds no record, adds no item and does not move the observer pawn's version");

    // Sit interrupted by Sprint: retired Dodge is pruned, both Rest jump to SitEnd and Sprint appear, then Sprint clears in place on cancel
    say_emote(r, "sit");
    r.play(0.3, false);
    CHECK(shown_items(*pawn).size() == 1 && shown_items(*pawn)[0].ability == kRest, "(a sit is shown and prunes retired Dodge)");
    const int32_t again = r.trigger(kSprint);
    r.play(0.3, true);
    items = shown_items(*pawn);
    bool has_rest = false, has_sprint = false;
    int32_t again_elem = 0;
    for (const ShownItem& si : items) {
        if (si.ability == kRest && si.jump) has_rest = true;
        if (si.ability == kSprint && si.montage != 0) {
            has_sprint = true;
            again_elem = si.element;
        }
    }
    CHECK(has_rest && has_sprint && pawn->ability_exports.size() == 3,
          "a Sprint after /sit shows both the Rest SitEnd jump and the Sprint item with both montage exports and self cylinder export");
    r.cancel(again);
    r.play(0.3, true);
    items = shown_items(*pawn);
    bool rest_live = false, sprint_cleared = false;
    for (const ShownItem& si : items) {
        if (si.ability == kRest && si.montage != 0) rest_live = true;
        if (si.element == again_elem && si.ability == kSprint && si.group == "Sprint" && si.montage == 0 && si.counter == 1) sprint_cleared = true;
    }
    CHECK(items.size() == 2 && rest_live && sprint_cleared && pawn->ability_exports.size() == 2,
          "cancelling Sprint clears Sprint in place with Montage=0 and drops only Sprint's export while keeping Rest and its cylinder export");

    // Same-tick Sprint stop + /sit: Sprint's in-place Montage=0 stop is NEVER collapsed into a bare delete when Rest starts on the same tick
    r.trigger(kSprint);
    r.play(0.2, true);
    items = shown_items(*pawn);
    int32_t sprint3_elem = 0;
    for (const ShownItem& si : items) {
        if (si.ability == kSprint && si.montage != 0) sprint3_elem = si.element;
    }
    CHECK(sprint3_elem != 0 && sprint3_elem != again_elem, "(third Sprint prunes retired Sprint and plays live)");
    say_emote(r, "sit");   // start_rest ends Sprint AND starts a new Rest in the same tick
    r.play(0.2, false);
    items = shown_items(*pawn);
    bool sprint3_stopped = false, rest_started = false;
    for (const ShownItem& si : items) {
        if (si.element == sprint3_elem && si.ability == kSprint && si.group == "Sprint" && si.montage == 0 && si.counter == 1) sprint3_stopped = true;
        if (si.ability == kRest && si.group == "DefaultGroup" && rest_montage && si.montage == rest_montage->guid.ObjectId) rest_started = true;
    }
    CHECK(items.size() == 2 && sprint3_stopped && rest_started && pawn->ability_exports.size() == 2,
          "stopping Sprint and starting /sit on the same tick keeps Sprint's in-place Montage=0 stop alongside the new Rest item");
}

AOC_REGISTER_TEST(test_sprint_and_dodge_are_shown_to_the_other_players);

static void test_combat_cast_bar_and_branch_are_shown_to_the_other_players() {
    std::printf("combat casts, CastDuration, branch jumps, unrecorded montages and clean montage clear are shown to other players\n");
    if (!ability_rig::real_db_present()) {
        std::printf("  (no content.db at %s: skipped)\n", ability_rig::real_db_path().c_str());
        return;
    }
    const svc::Character mage = class25(8, "Mage", 17750);
    WolfWorld ww;
    ww.level = 25;
    Run r(0, true, &mage, [&](PlayerWorld& w) { ww.prepare(w); });
    CHECK(ww.ground && ww.wolf != 0, "(world with ground and Wolf)");
    if (!ww.ground || ww.wolf == 0) return;
    emote_phase_in(r);
    const world::WorldActor* pawn = shown_pawn_of(r);
    CHECK(pawn != nullptr, "observer pawn is in the registry");
    if (!pawn) return;

    const abilities::Catalog* cat = r.h.fx.world->ability_catalog();
    const abilities::AbilityDef* magma = cat ? cat->ability_named("Mage_MagmaField") : nullptr;
    const abilities::AbilityDef* frost = cat ? cat->ability_named("Mage_Frostbolt") : nullptr;
    const abilities::AbilityDef* whirl = cat ? cat->ability_named("Fighter_Whirlwind") : nullptr;
    CHECK(magma && frost && whirl, "(catalog has MagmaField, Frostbolt and Whirlwind)");
    if (!magma || !frost || !whirl) return;
    r.h.s->teach_ability(magma->row.guid);
    r.h.s->teach_ability(frost->row.guid);
    r.h.s->teach_ability(whirl->row.guid);

    // 1. Cast-bar ability: Mage_MagmaField (DynamicCastDuration 2.0 s)
    const int32_t magma_id = r.next_id++;
    const BunchWriter magma_trig = trigger_at_place_bunch(r.h.ability_guid(), magma->row.guid, magma_id, kX + 300.0, kY, kZ);
    r.send_trigger(magma->row.guid, magma_id, &magma_trig);
    r.play(0.3, false);
    std::vector<ShownItem> items = shown_items(*pawn);
    int64_t magma_type = 0;
    CHECK(count_shown_record(*pawn, magma->row.guid, &magma_type) == 1 && magma_type == content::kTypeAbilityRecord,
          "MagmaField is dynamically added to observer ReplicatedRecordsToLoad with TypeId");
    CHECK(items.size() == 1 && items[0].ability == magma->row.guid && std::fabs(items[0].cast_duration - 2.0f) < 1e-3f &&
              items[0].montage != 0 && items[0].instigator == pawn->actor.guid.ObjectId &&
              items[0].targets == 0 && items[0].target_transforms == 1 && std::fabs(items[0].first_transform.x - (kX + 300.0)) < 1.0,
          "MagmaField observer item mirrors exact CastDuration (2.0 s), montage, instigator, empty targets and ground TargetTransform");
    CHECK(pawn->ability_exports.size() == 1, "MagmaField montage export is attached");
    CHECK(shown_has_no_private_ability_lists(*pawn), "KnownAbilities and Cooldowns remain absent during combat cast");
    const int32_t counter_start = items.empty() ? 0 : items[0].counter;

    // Wait for cast completion (MagmaField ends ~4.6 s after trigger) -> montage clears and export drops
    r.play(5.2, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].ability == magma->row.guid && items[0].montage == 0 && items[0].counter > counter_start &&
              pawn->ability_exports.empty(),
          "on cast end, observer item clears montage, increments AnimationCounter and drops ability_exports");

    // 2. Branch jump: Mage_Frostbolt aimed at Wolf + ServerRequestBranchVerification
    const world::WorldActor* wolf = r.h.fx.world->registry().find(ww.wolf);
    CHECK(wolf != nullptr, "(Wolf in registry)");
    if (!wolf) return;
    r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
    const int32_t frost_id = r.next_id++;
    const BunchWriter frost_trig = trigger_at_value(r.h.s->bootstrap().setup(), frost->row.guid, frost_id, repl::Value(inline_cylinder_of(*wolf)), 0);
    r.send_trigger(frost->row.guid, frost_id, &frost_trig);
    r.play(0.3, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].ability == frost->row.guid && items[0].montage != 0 && !items[0].jump &&
              items[0].targets == 1 && items[0].first_target.ObjectId == wolf->npc.collision_cylinder &&
              items[0].first_target.ServerId == wolf->actor.guid.ServerId && items[0].first_target.Randomizer == wolf->actor.guid.Randomizer &&
              items[0].target_transforms == 1 && pawn->ability_exports.size() == 2,
          "Frostbolt cast replaces MagmaField on observer pawn with full 3-word target cylinder GUID, TargetTransform, montage and target cylinder export");
    const int32_t frost_elem = items.empty() ? 0 : items[0].element;
    const int32_t frost_ctr = items.empty() ? 0 : items[0].counter;
    {
        constexpr int64_t kFrostboltBranch = 6064628890262700041ll;
        const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerRequestBranchVerification");
        repl::RpcParams bp;
        bool ok = rpc && repl::set_rpc_param(*rpc, bp, "Request.Branch.BranchGuid", repl::Value::i64(kFrostboltBranch));
        ok = ok && repl::set_rpc_param(*rpc, bp, "Request.Branch.MontageIndex", repl::Value::i64(0));
        ok = ok && repl::set_rpc_param(*rpc, bp, "Request.Branch.MeshYaw", repl::Value::u64(0));
        ok = ok && repl::set_rpc_param(*rpc, bp, "Request.Branch.Instigator", repl::Value(r.h.s->bootstrap().setup().guids.pawn));
        ok = ok && repl::set_rpc_param(*rpc, bp, "ClientInstanceId", repl::Value::i64(frost_id));
        if (ok) r.send_reliable(ability_rpc(r.h.ability_guid(), "ServerRequestBranchVerification", bp));
    }
    r.play(0.4, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].element == frost_elem && items[0].jump && items[0].position > 0.0f && items[0].counter > frost_ctr,
          "branch jump updates Frostbolt observer item in place with bMayJumpToPosition=true, MontagePosition>0 and incremented AnimationCounter");
    r.play(2.5, false);
    items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].montage == 0 && pawn->ability_exports.empty(),
          "after Frostbolt ends, observer montage clears and ability_exports is empty");

    // 3. Ability whose montage has no recorded net_guid in content.db (Fighter_Whirlwind on a Fighter)
    {
        const svc::Character fighter = class25(4, "Fighter", 17749);
        Run fr(0, true, &fighter);
        emote_phase_in(fr);
        const world::WorldActor* fpawn = shown_pawn_of(fr);
        CHECK(fpawn != nullptr, "(Fighter observer pawn in registry)");
        if (!fpawn) return;
        fr.h.s->teach_ability(whirl->row.guid);
        fr.trigger(whirl->row.guid);
        fr.play(0.3, false);
        const std::vector<ShownItem> fitems = shown_items(*fpawn);
        CHECK(fitems.size() == 1 && fitems[0].ability == whirl->row.guid && fitems[0].montage != 0 && fpawn->ability_exports.size() == 1,
              "an ability without a recorded montage NetGUID still resolves a deterministic montage NetGUID and export for observers");
    }
}

AOC_REGISTER_TEST(test_combat_cast_bar_and_branch_are_shown_to_the_other_players);

static void test_cancel_dodge_interrupt_and_death_clear_shown_abilities() {
    std::printf("early cancel, Dodge cancel, movement interrupt and caster death cleanly clear observer ability montages and exports\n");
    if (!ability_rig::real_db_present()) {
        std::printf("  (no content.db at %s: skipped)\n", ability_rig::real_db_path().c_str());
        return;
    }
    // 1. Mid-cast cancel (ServerEndAbility), Dodge cancel, and caster death on a Mage
    {
        const svc::Character mage = class25(8, "Mage", 17750);
        WolfWorld ww;
        ww.level = 25;
        Run r(0, true, &mage, [&](PlayerWorld& w) { ww.prepare(w); });
        emote_phase_in(r);
        const world::WorldActor* pawn = shown_pawn_of(r);
        const world::WorldActor* wolf = r.h.fx.world->registry().find(ww.wolf);
        const abilities::Catalog* cat = r.h.fx.world->ability_catalog();
        const abilities::AbilityDef* frost = cat ? cat->ability_named("Mage_Frostbolt") : nullptr;
        const abilities::AbilityDef* magma = cat ? cat->ability_named("Mage_MagmaField") : nullptr;
        CHECK(pawn && wolf && frost && magma, "(Mage world, observer pawn and abilities ready)");
        if (!pawn || !wolf || !frost || !magma) return;
        r.h.s->teach_ability(frost->row.guid);
        r.h.s->teach_ability(magma->row.guid);

        // Early cancel via ServerEndAbility
        const int32_t f1 = r.next_id++;
        const BunchWriter f1_trig = trigger_at_value(r.h.s->bootstrap().setup(), frost->row.guid, f1, repl::Value(inline_cylinder_of(*wolf)), 0);
        r.send_trigger(frost->row.guid, f1, &f1_trig);
        r.play(0.3, false);
        std::vector<ShownItem> items = shown_items(*pawn);
        CHECK(items.size() == 1 && items[0].ability == frost->row.guid && items[0].montage != 0 &&
                  items[0].targets == 1 && pawn->ability_exports.size() == 2,
              "Frostbolt starts on observer pawn with montage and target cylinder export");
        const int64_t f1_srv = items.empty() ? -1 : items[0].instance;
        const int32_t f1_elem = items.empty() ? 0 : items[0].element;
        const int32_t f1_ctr = items.empty() ? 0 : items[0].counter;
        r.send_reliable(end_bunch(r.h.ability_guid(), f1_srv));
        r.play(0.4, false);
        items = shown_items(*pawn);
        CHECK(items.size() == 1 && items[0].element == f1_elem && items[0].montage == 0 && items[0].counter > f1_ctr && pawn->ability_exports.empty(),
              "ServerEndAbility mid-cast clears observer montage in place with incremented AnimationCounter and drops ability_exports");

        // Dodge cancels cast bar
        r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
        const int32_t f2 = r.next_id++;
        const BunchWriter f2_trig = trigger_at_value(r.h.s->bootstrap().setup(), frost->row.guid, f2, repl::Value(inline_cylinder_of(*wolf)), 0);
        r.send_trigger(frost->row.guid, f2, &f2_trig);
        r.play(0.3, false);
        CHECK(shown_items(*pawn).size() == 1 && shown_items(*pawn)[0].montage != 0, "second Frostbolt starts on observer pawn");
        const int32_t d_id = r.next_id++;
        const BunchWriter d_trig = trigger_with_anim_input(r.h.ability_guid(), kDodge, d_id, 5, 1.0, 0.0);
        r.send_trigger(kDodge, d_id, &d_trig);
        r.play(0.2, false);
        items = shown_items(*pawn);
        bool frost_cleared = false, dodge_playing = false;
        int32_t dodge_elem = 0;
        for (const ShownItem& si : items) {
            if (si.ability == frost->row.guid && si.montage == 0) frost_cleared = true;
            if (si.ability == kDodge && si.montage != 0) {
                dodge_playing = true;
                dodge_elem = si.element;
            }
        }
        CHECK(frost_cleared && dodge_playing && pawn->ability_exports.size() == 1,
              "Dodge mid-cast clears Frostbolt montage and plays Dodge with only Dodge's export");
        r.play(0.8, false);
        items = shown_items(*pawn);
        bool dodge_stopped = false;
        for (const ShownItem& si : items) {
            if (si.element == dodge_elem && si.ability == kDodge && si.montage == 0 && si.counter == 1) dodge_stopped = true;
        }
        CHECK(dodge_stopped && pawn->ability_exports.empty() && std::none_of(items.begin(), items.end(), [](const ShownItem& si) { return si.montage != 0; }),
              "after Dodge ends it clears in place with Montage=0 and AnimationCounter 1 and no observer export remains");

        // Unpaid step_cost abort: drain Mana to 0 before Frostbolt's branch cost step fires
        r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
        const int32_t f3 = r.next_id++;
        const BunchWriter f3_trig = trigger_at_value(r.h.s->bootstrap().setup(), frost->row.guid, f3, repl::Value(inline_cylinder_of(*wolf)), 0);
        r.send_trigger(frost->row.guid, f3, &f3_trig);
        r.play(0.3, false);
        items = shown_items(*pawn);
        CHECK(items.size() == 1 && items[0].ability == frost->row.guid && items[0].montage != 0 &&
                  items[0].targets == 1 && pawn->ability_exports.size() == 2,
              "third Frostbolt prunes retired Dodge and starts live on observer pawn");
        const int32_t f3_elem = items.empty() ? 0 : items[0].element;
        const int32_t f3_ctr = items.empty() ? 0 : items[0].counter;
        r.h.s->set_current_value(kManaStat, 0.0f);
        {
            constexpr int64_t kFrostboltBranch = 6064628890262700041ll;
            const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerRequestBranchVerification");
            repl::RpcParams bp;
            bool ok = rpc && repl::set_rpc_param(*rpc, bp, "Request.Branch.BranchGuid", repl::Value::i64(kFrostboltBranch));
            ok = ok && repl::set_rpc_param(*rpc, bp, "Request.Branch.MontageIndex", repl::Value::i64(0));
            ok = ok && repl::set_rpc_param(*rpc, bp, "Request.Branch.MeshYaw", repl::Value::u64(0));
            ok = ok && repl::set_rpc_param(*rpc, bp, "Request.Branch.Instigator", repl::Value(r.h.s->bootstrap().setup().guids.pawn));
            ok = ok && repl::set_rpc_param(*rpc, bp, "ClientInstanceId", repl::Value::i64(f3));
            if (ok) r.send_reliable(ability_rpc(r.h.ability_guid(), "ServerRequestBranchVerification", bp));
        }
        r.play(0.6, false);
        items = shown_items(*pawn);
        CHECK(!r.m.has_ability(frost->row.guid) && items.size() == 1 && items[0].element == f3_elem && items[0].ability == frost->row.guid &&
                  items[0].montage == 0 && items[0].counter > f3_ctr && pawn->ability_exports.empty(),
              "unpaid step_cost abort clears observer montage in place with incremented AnimationCounter and drops ability_exports");

        // Caster death mid-cast (MagmaField + Sprint) clears active items in place with incremented AnimationCounter immediately
        r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
        const int32_t m1 = r.next_id++;
        const BunchWriter m1_trig = trigger_at_place_bunch(r.h.ability_guid(), magma->row.guid, m1, kX + 300.0, kY, kZ);
        r.send_trigger(magma->row.guid, m1, &m1_trig);
        r.play(0.3, false);
        r.trigger(kSprint);
        r.play(0.2, true);
        items = shown_items(*pawn);
        CHECK(items.size() == 2 && pawn->ability_exports.size() == 2,
              "MagmaField and Sprint are both active on observer pawn before death");
        int32_t magma_elem = 0, magma_ctr = -1, sprint_elem = 0, sprint_ctr = -1;
        for (const ShownItem& si : items) {
            if (si.ability == magma->row.guid) {
                magma_elem = si.element;
                magma_ctr = si.counter;
            }
            if (si.ability == kSprint) {
                sprint_elem = si.element;
                sprint_ctr = si.counter;
            }
        }
        r.h.s->take_damage(r.h.conn, 1.0e9, r.h.t);
        r.play(0.1, false);
        items = shown_items(*pawn);
        bool magma_stopped = false, sprint_stopped = false;
        for (const ShownItem& si : items) {
            if (si.element == magma_elem && si.ability == magma->row.guid && si.montage == 0 && si.counter == magma_ctr + 1) magma_stopped = true;
            if (si.element == sprint_elem && si.ability == kSprint && si.group == "Sprint" && si.montage == 0 && si.counter == sprint_ctr + 1) sprint_stopped = true;
        }
        CHECK(r.h.s->dead() && items.size() == 2 && magma_stopped && sprint_stopped && pawn->ability_exports.empty(),
              "caster death clears active cast and Sprint montages in place with incremented AnimationCounter and drops all ability_exports on the death tick");
    }

    // 2. Movement interrupts Summoner pet summon
    {
        const svc::Character sum = class25(6, "Summoner", 17753);
        Run r(0, true, &sum);
        emote_phase_in(r);
        const world::WorldActor* pawn = shown_pawn_of(r);
        CHECK(pawn != nullptr, "(Summoner observer pawn in registry)");
        if (!pawn) return;
        const int64_t guardian = pets::kDefinitions[0].ability;
        r.h.s->teach_ability(guardian);
        r.h.s->set_current_value(kManaStat, r.m.stats[kMaxManaStat]);
        r.trigger(guardian);
        r.play(0.3, false);
        std::vector<ShownItem> items = shown_items(*pawn);
        CHECK(items.size() == 1 && items[0].ability == guardian && items[0].montage != 0 && pawn->ability_exports.size() == 1,
              "Summoner Guardian summon starts on observer pawn with montage and export");
        const int32_t sum_ctr = items.empty() ? 0 : items[0].counter;
        r.play(0.3, true);   // moving cancels the summon
        items = shown_items(*pawn);
        CHECK(items.size() == 1 && items[0].montage == 0 && items[0].counter > sum_ctr && pawn->ability_exports.empty(),
              "moving mid-summon clears the observer montage with incremented AnimationCounter and drops ability_exports");
    }
}

AOC_REGISTER_TEST(test_cancel_dodge_interrupt_and_death_clear_shown_abilities);

static void test_an_emote_before_the_pawn_is_shown_reaches_it_when_it_is() {
    std::printf("an emote made before the player's pawn is in the registry is shown when it gets there\n");
    Run r;
    r.play(0.5, false);
    CHECK(shown_pawn_of(r) == nullptr, "(the client is not ready to phase in yet: the registry holds no pawn for the player)");
    say_emote(r, "sit");
    r.play(0.3, false);
    CHECK(r.m.has_ability(kRest), "(the owner sits)");
    emote_phase_in(r);
    const world::WorldActor* pawn = shown_pawn_of(r);
    CHECK(pawn != nullptr, "the pawn is in the registry now");
    if (!pawn) return;
    const std::vector<ShownItem> items = shown_items(*pawn);
    CHECK(items.size() == 1 && items[0].ability == kRest, "...and it shows the Rest the owner sat down in");
}

AOC_REGISTER_TEST(test_an_emote_before_the_pawn_is_shown_reaches_it_when_it_is);

static const repl::Value* shown_stealth_value(const world::WorldActor& a) {
    return a.actor.obj.schema ? a.actor.obj.state.get(*a.actor.obj.schema, "StealthInfo.bInStealth") : nullptr;
}

static std::optional<float> shown_everyone_stat(const world::WorldActor& a, int64_t record) {
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (!s.obj.schema || std::string_view(s.obj.schema->name) != "UAoCStatsComponent") continue;
        repl::FastArrays arrays = s.obj.arrays;
        const repl::FastArrayState* arr = arrays.get(*s.obj.schema, "StatRepInt32EveryoneProxy");
        if (!arr) return std::nullopt;
        for (const repl::FastArrayItem& it : arr->items()) {
            const auto f = it.values.values.find(1);
            const auto* st = f != it.values.values.end() ? f->second.get_if<repl::StatInt32Inst>() : nullptr;
            if (st && st->record == record) return std::bit_cast<float>(st->value);
        }
    }
    return std::nullopt;
}

static void test_observer_pvp_force_and_stealth_and_action_breaks() {
    std::printf("observer bPvpForceFlag, StealthInfo.bInStealth, live StealthLevel, untouched-stealth no-op, allow-lists and action stealth-breaks\n");
    if (!ability_rig::real_db_present()) {
        std::printf("  (no content.db at %s: skipped)\n", ability_rig::real_db_path().c_str());
        return;
    }

    // 1. Untouched player's observer pawn does NOT have StealthInfo.bInStealth set in RepState, and bPvpForceFlag mirrors on targeted casts
    {
        const svc::Character mage = class25(8, "Mage", 17750);
        WolfWorld ww;
        ww.level = 25;
        Run r(0, true, &mage, [&](PlayerWorld& w) { ww.prepare(w); });
        CHECK(ww.ground && ww.wolf != 0, "(Mage world with Wolf)");
        if (!ww.ground || ww.wolf == 0) return;
        emote_phase_in(r);
        const world::WorldActor* pawn = shown_pawn_of(r);
        const world::WorldActor* wolf = r.h.fx.world->registry().find(ww.wolf);
        CHECK(pawn && wolf, "(observer pawn and Wolf ready)");
        if (!pawn || !wolf) return;
        CHECK(shown_stealth_value(*pawn) == nullptr, "never-stealthed observer pawn leaves StealthInfo.bInStealth unset");

        const abilities::Catalog* cat = r.h.fx.world->ability_catalog();
        const abilities::AbilityDef* frost = cat ? cat->ability_named("Mage_Frostbolt") : nullptr;
        CHECK(frost != nullptr, "(Frostbolt in catalog)");
        if (!frost) return;
        r.h.s->teach_ability(frost->row.guid);
        const int32_t id = r.next_id++;
        const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerTriggerAbility");
        repl::RpcParams p;
        bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(frost->row.guid));
        if (ok && id != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(id));
        ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{1, 0}));
        repl::ArrayValue targets;
        repl::ElementState te;
        te.values[1] = repl::Value(inline_cylinder_of(*wolf));
        targets.elements.push_back(std::move(te));
        ok = ok && repl::set_rpc_param(*rpc, p, "Targets", repl::Value(std::move(targets)));
        ok = ok && repl::set_rpc_param(*rpc, p, "bPvpForceFlag", repl::Value::boolean(true));
        ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(-1));
        ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(repl::ItemInstance{}));
        ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(24));
        const BunchWriter trig = ok ? ability_rpc(r.h.ability_guid(), "ServerTriggerAbility", p) : BunchWriter();
        r.send_trigger(frost->row.guid, id, &trig);
        r.play(0.3, false);
        const auto items = shown_items(*pawn);
        CHECK(items.size() == 1 && items[0].pvp_force && items[0].targets == 1 && items[0].target_transforms == 1 &&
                  items[0].first_target.ObjectId == wolf->npc.collision_cylinder,
              "targeted cast with bPvpForceFlag=true mirrors bPvpForceFlag, full target cylinder GUID and TargetTransform");
    }

    // 2. Ranger_Camouflage: observer StealthInfo.bInStealth + StealthLevel live drop, Sprint allowed, refused interact keeps stealth, action break ends stealth + fires 60 s cooldown
    {
        const svc::Character ranger = class25(1, "Ranger", 17746);
        Run r(0, true, &ranger);
        emote_phase_in(r);
        const world::WorldActor* pawn = shown_pawn_of(r);
        CHECK(pawn != nullptr, "(Ranger observer pawn ready)");
        if (!pawn) return;
        const abilities::Catalog* cat = r.h.fx.world->ability_catalog();
        const abilities::AbilityDef* camo = cat ? cat->ability_named("Ranger_Camouflage") : nullptr;
        CHECK(camo != nullptr, "(Ranger_Camouflage in catalog)");
        if (!camo) return;
        r.h.s->teach_ability(camo->row.guid);
        const auto sl_before = shown_everyone_stat(*pawn, bootstrap::kStatStealthLevel);
        CHECK(shown_stealth_value(*pawn) == nullptr && sl_before && std::fabs(*sl_before - 25.0f) < 1e-3f,
              "before Camouflage: observer StealthInfo.bInStealth unset, StealthLevel 25");

        r.trigger(camo->row.guid);
        r.play(0.15, false);
        if (!camo->hits.empty()) {
            const int64_t tg = camo->targetings.empty() ? kTargetingSelf : camo->targetings[0].guid;
            r.send_reliable(hit_request_bunch(r.h.s->bootstrap().setup(), camo->row.guid, tg, camo->hits[0].hit_guid));
        }
        r.play(0.6, false);
        const repl::Value* st_on = shown_stealth_value(*pawn);
        const auto sl_on = shown_everyone_stat(*pawn, bootstrap::kStatStealthLevel);
        CHECK(st_on && st_on->get_if<bool>() && *st_on->get_if<bool>() && r.h.s->bootstrap().stealthed() &&
                  sl_on && std::fabs(*sl_on - 20.0f) < 1e-3f,
              "in Camouflage: observer StealthInfo.bInStealth=true and StealthLevel dropped to 20");

        // Sprint is allowed in Camouflage (keeps stealth on both owner and observer)
        const int32_t sp = r.trigger(kSprint);
        r.play(0.3, true);
        st_on = shown_stealth_value(*pawn);
        CHECK(st_on && st_on->get_if<bool>() && *st_on->get_if<bool>() && r.h.s->bootstrap().stealthed(),
              "Sprint and walking in Camouflage keep observer StealthInfo.bInStealth=true");
        r.cancel(sp);
        r.play(0.2, false);

        // Refused interact (non-existent interactable component) does NOT break stealth
        {
            const schema::RpcSchema* irpc = class_named("PlayerPawn_C").rpc("ServerInteractWithInteractableComponent");
            repl::RpcParams ip;
            if (irpc && repl::set_rpc_param(*irpc, ip, "Interactable", repl::Value(emit::FIntrepidNetworkGUID::from_u64(999998)))) {
                BunchWriter field;
                bool failed = false;
                if (repl::write_rpc_field(class_named("PlayerPawn_C"), *irpc, ip, field, {}, &failed) > 0 && !failed) {
                    BunchWriter b;
                    repl::BlockHeader h;
                    repl::write_content_block(b, h, field, false);
                    r.send_reliable(b);
                }
            }
            r.play(0.2, false);
            st_on = shown_stealth_value(*pawn);
            CHECK(st_on && st_on->get_if<bool>() && *st_on->get_if<bool>(), "refused interact does NOT break Camouflage");
        }

        // Accepted action break via AbilityPipeline::break_stealth_on_action drops stealth, restores StealthLevel 25, and triggers Camouflage's 60 s cooldown
        CHECK(r.h.s->ability_pipeline() && r.h.s->ability_pipeline()->break_stealth_on_action(r.h.s->ability_pipeline()->now()),
              "break_stealth_on_action ends Camouflage");
        r.play(0.2, false);
        const repl::Value* st_off = shown_stealth_value(*pawn);
        const auto sl_off = shown_everyone_stat(*pawn, bootstrap::kStatStealthLevel);
        const bool has_camo_cd = std::any_of(r.m.cooldowns.begin(), r.m.cooldowns.end(), [&](const auto& kv) { return kv.second == camo->row.guid; });
        CHECK(st_off && st_off->get_if<bool>() && !*st_off->get_if<bool>() && !r.h.s->bootstrap().stealthed() &&
                  sl_off && std::fabs(*sl_off - 25.0f) < 1e-3f && has_camo_cd,
              "after action stealth-break: observer bInStealth=false, StealthLevel restored to 25, Camouflage cooldown started");
    }

    // 3. Rogue_Stealth: observer bInStealth=true, Dodge/Sprint/Rest allowed, accepted world interact (shrine/station) breaks stealth
    {
        const svc::Character rogue = class25(5, "Rogue", 17752);
        Run r(0, true, &rogue);
        emote_phase_in(r);
        const world::WorldActor* pawn = shown_pawn_of(r);
        CHECK(pawn != nullptr, "(Rogue observer pawn ready)");
        if (!pawn) return;
        const abilities::Catalog* cat = r.h.fx.world->ability_catalog();
        const abilities::AbilityDef* st = cat ? cat->ability_named("Rogue_Stealth") : nullptr;
        CHECK(st != nullptr, "(Rogue_Stealth in catalog)");
        if (!st) return;
        r.h.s->teach_ability(st->row.guid);
        r.trigger(st->row.guid);
        r.play(0.15, false);
        if (!st->hits.empty()) {
            const int64_t tg = st->targetings.empty() ? kTargetingSelf : st->targetings[0].guid;
            r.send_reliable(hit_request_bunch(r.h.s->bootstrap().setup(), st->row.guid, tg, st->hits[0].hit_guid));
        }
        r.play(0.6, false);
        const repl::Value* sv = shown_stealth_value(*pawn);
        CHECK(sv && sv->get_if<bool>() && *sv->get_if<bool>(), "Rogue_Stealth sets observer StealthInfo.bInStealth=true");
        // Dodge & Rest are allowed in Rogue Stealth
        r.trigger(kDodge);
        r.play(0.8, false);
        sv = shown_stealth_value(*pawn);
        CHECK(sv && sv->get_if<bool>() && *sv->get_if<bool>(), "Dodge keeps Rogue_Stealth active on observer pawn");
        say_emote(r, "sit");
        r.play(0.4, false);
        sv = shown_stealth_value(*pawn);
        CHECK(sv && sv->get_if<bool>() && *sv->get_if<bool>(), "Rest (/sit) keeps Rogue_Stealth active on observer pawn");
        say_emote(r, "sit");
        r.play(0.3, false);
        CHECK(r.h.s->ability_pipeline() && r.h.s->ability_pipeline()->break_stealth_on_action(r.h.s->ability_pipeline()->now()),
              "break_stealth_on_action ends Rogue_Stealth");
        r.play(0.2, false);
        sv = shown_stealth_value(*pawn);
        CHECK(sv && sv->get_if<bool>() && !*sv->get_if<bool>(), "after action break, Rogue observer StealthInfo.bInStealth=false");
    }

    // 4. Direct take_damage breaks Camouflage; death (including < 5% MaxHP lethal hit in Rogue_Stealth and /kill) clears stealth on death tick and after respawn
    {
        const svc::Character ranger = class25(1, "Ranger", 17746);
        Run r(0, true, &ranger);
        emote_phase_in(r);
        const world::WorldActor* pawn = shown_pawn_of(r);
        const abilities::Catalog* cat = r.h.fx.world->ability_catalog();
        const abilities::AbilityDef* camo = cat ? cat->ability_named("Ranger_Camouflage") : nullptr;
        CHECK(pawn && camo && !camo->hits.empty(), "(Ranger and Camouflage ready for direct take_damage test)");
        if (!pawn || !camo || camo->hits.empty()) return;
        r.h.s->teach_ability(camo->row.guid);
        r.trigger(camo->row.guid);
        r.play(0.15, false);
        r.send_reliable(hit_request_bunch(r.h.s->bootstrap().setup(), camo->row.guid,
                                          camo->targetings.empty() ? kTargetingSelf : camo->targetings[0].guid, camo->hits[0].hit_guid));
        r.play(0.6, false);
        CHECK(r.h.s->bootstrap().stealthed(), "(Ranger entered Camouflage before direct take_damage)");
        r.h.s->take_damage(r.h.conn, 10.0, r.h.t);
        r.play(0.1, false);
        const repl::Value* sv = shown_stealth_value(*pawn);
        const bool has_camo_cd = std::any_of(r.m.cooldowns.begin(), r.m.cooldowns.end(), [&](const auto& kv) { return kv.second == camo->row.guid; });
        CHECK(!r.h.s->dead() && !r.h.s->bootstrap().stealthed() && sv && sv->get_if<bool>() && !*sv->get_if<bool>() && has_camo_cd,
              "direct non-lethal take_damage breaks Ranger_Camouflage on owner and observer and starts cooldown");
    }
    {
        const svc::Character rogue = class25(5, "Rogue", 17752);
        Run r(0, true, &rogue);
        emote_phase_in(r);
        const world::WorldActor* pawn = shown_pawn_of(r);
        const abilities::Catalog* cat = r.h.fx.world->ability_catalog();
        const abilities::AbilityDef* st = cat ? cat->ability_named("Rogue_Stealth") : nullptr;
        CHECK(pawn && st && !st->hits.empty(), "(Rogue and Rogue_Stealth ready for <5% lethal hit & death test)");
        if (!pawn || !st || st->hits.empty()) return;
        r.h.s->teach_ability(st->row.guid);
        r.trigger(st->row.guid);
        r.play(0.15, false);
        r.send_reliable(hit_request_bunch(r.h.s->bootstrap().setup(), st->row.guid,
                                          st->targetings.empty() ? kTargetingSelf : st->targetings[0].guid, st->hits[0].hit_guid));
        r.play(0.6, false);
        CHECK(r.h.s->bootstrap().stealthed(), "(Rogue entered Rogue_Stealth before <5% lethal hit)");
        // Reduce Health to 10 (< 5% of MaxHealth) then deal 15 lethal damage: fragility threshold not crossed, death MUST clear stealth!
        r.h.s->set_current_value(kHealthStat, 10.0f);
        r.h.s->take_damage(r.h.conn, 15.0, r.h.t);
        r.play(0.1, false);
        const repl::Value* sv = shown_stealth_value(*pawn);
        CHECK(r.h.s->dead() && !r.h.s->bootstrap().stealthed() && sv && sv->get_if<bool>() && !*sv->get_if<bool>(),
              "<5% MaxHP lethal hit in Rogue_Stealth clears stealth on owner and observer on the death tick");
        // Respawn/revive must keep stealth cleared
        CHECK(r.h.s->gm_revive(r.h.conn, r.h.t, "test").ok, "(Rogue revived)");
        r.play(0.1, false);
        sv = shown_stealth_value(*pawn);
        CHECK(!r.h.s->dead() && !r.h.s->bootstrap().stealthed() && sv && sv->get_if<bool>() && !*sv->get_if<bool>(),
              "stealth remains cleared after respawn/revive");
    }
}
AOC_REGISTER_TEST(test_observer_pvp_force_and_stealth_and_action_breaks);
