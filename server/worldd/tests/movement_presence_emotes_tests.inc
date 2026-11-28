// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/movement_presence_emotes_tests.inc: players seeing each other's emotes (through the Endpoint, with the view passes on 0 and 3 threads)
//
//  Two players are in range of each other.  One of them types /sit: the other player's client is sent the Rest's ability item on the first player's pawn, with the export of the Rest
//  montage's path in the same chain, so that it can play the sit-down; a second /sit is sent as the same item with the montage jumped to its end section.  The player who sits is sent
//  nothing about its own pawn but what it has always been sent.
// ============================================================================
#include "movement_presence_rig.h"
#include "bootstrap/stealth_effects.h"
#include "content/content_db.h"
#include "protocol/repl/hit_rpc.h"

static constexpr int64_t kPresenceEmoteWave = 107140329395832ll;   // Emote_Wave: /wave and /hi
static constexpr int64_t kPresenceMagmaField = 6064629059969417216ll;
static constexpr int64_t kPresenceNotRun = 4242424242ll;

/// A client's ServerPlayEmote(EmoteName): a call of the PlayerController.
static BunchWriter presence_emote_bunch(const std::string& word) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerPlayEmote");
    repl::RpcParams params;
    BunchWriter out;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "EmoteName", repl::Value::str(word))) {
        std::printf("  [FAIL] the parameter of ServerPlayEmote does not fit\n");
        return out;
    }
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(pc_cls, *rpc, params, field, {}, &failed) == 0 || failed) {
        std::printf("  [FAIL] ServerPlayEmote does not write\n");
        return out;
    }
    repl::BlockHeader header;   // the actor's own: no RepLayout block
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

/// One ReplicatedActiveAbilities element a client was sent for another player's pawn.
struct PresenceSeenItem {
    int32_t                      element = 0;
    int64_t                      ability = 0;
    int64_t                      instance = 0;
    uint64_t                     montage = 0;
    uint64_t                     instigator = 0;
    float                        cast_duration = 0;
    float                        play_rate = 0;
    bool                         jump = false;
    bool                         pvp_force = false;
    float                        position = 0;
    int32_t                      counter = 0;
    uint16_t                     mesh_yaw = 0;
    size_t                       targets = 0;
    size_t                       target_transforms = 0;
    emit::FIntrepidNetworkGUID   first_target;
    repl::Vec3d                  first_transform{};
    std::string                  group;
    bool                         with_exports = false;   // the chain that carried it held an export
    bool                         with_record_update = false;   // the same content block carried a RepLayout update (ReplicatedRecordsToLoad)
};

/// The ability items `viewer` was sent on the pawns of other players (a channel past the viewer's own four), in the order they came; `ability_object` is the ObjectId of the AbilityComponent
/// of the player whose pawn it is.  `deleted` counts the items the updates removed.
static std::vector<PresenceSeenItem> presence_seen_items(const PresenceClient& viewer, uint64_t ability_object, size_t* deleted = nullptr) {
    std::vector<PresenceSeenItem> out;
    if (deleted) *deleted = 0;
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.channel <= 6 || d.open || d.close || d.content.bit_pos() <= 8) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& v : *views) {
            if (v.header.is_actor || v.header.object.ObjectId != ability_object) continue;
            size_t p = v.payload_pos;
            const size_t end = v.payload_pos + v.payload_bits;
            bool had_record_update = false;
            if (v.header.has_rep_layout) {
                const auto st = repl::read_rep_block(cls, d.content.data(), end, p);
                if (!st) continue;
                had_record_update = st->get(cls, "ReplicatedRecordsToLoad") != nullptr;
            }
            if (p >= end) continue;
            const auto fields = repl::read_fast_array_fields(cls, d.content.data(), end, p, repl::CodecOptions{});
            if (!fields) continue;
            for (const repl::FastArrayField& f : *fields) {
                if (std::string(cls.field(f.field)->name) != "ReplicatedActiveAbilities") continue;
                if (deleted) *deleted += f.delta.deleted.size();
                for (const auto& c : f.delta.changed) {
                    const auto val = [&](uint16_t handle) -> const repl::Value* {
                        const auto it = c.values.values.find(handle);
                        return it == c.values.values.end() ? nullptr : &it->second;
                    };
                    PresenceSeenItem s;
                    s.element = c.id;
                    if (const repl::Value* x = val(1)) s.ability = x->get_if<int64_t>() ? *x->get_if<int64_t>() : 0;
                    if (const repl::Value* x = val(2)) s.instance = x->get_if<int64_t>() ? *x->get_if<int64_t>() : 0;
                    if (const repl::Value* x = val(3)) {
                        if (const auto* arr3 = x->get_if<repl::ArrayValue>()) {
                            s.targets = arr3->elements.size();
                            if (!arr3->elements.empty()) {
                                const auto it3 = arr3->elements[0].values.find(1);
                                if (it3 != arr3->elements[0].values.end() && it3->second.get_if<emit::FIntrepidNetworkGUID>()) {
                                    s.first_target = *it3->second.get_if<emit::FIntrepidNetworkGUID>();
                                }
                            }
                        }
                    }
                    if (const repl::Value* x = val(4)) {
                        if (const auto* arr4 = x->get_if<repl::ArrayValue>()) {
                            s.target_transforms = arr4->elements.size();
                            if (!arr4->elements.empty()) {
                                const auto it4 = arr4->elements[0].values.find(2);
                                if (it4 != arr4->elements[0].values.end() && it4->second.get_if<repl::Vec3d>()) {
                                    s.first_transform = *it4->second.get_if<repl::Vec3d>();
                                }
                            }
                        }
                    }
                    if (const repl::Value* x = val(5)) s.pvp_force = x->get_if<bool>() && *x->get_if<bool>();
                    if (const repl::Value* x = val(8)) s.cast_duration = x->get_if<float>() ? *x->get_if<float>() : 0.0f;
                    if (const repl::Value* x = val(10)) s.group = x->get_if<repl::NameValue>() ? x->get_if<repl::NameValue>()->text : std::string();
                    if (const repl::Value* x = val(11)) s.montage = x->get_if<emit::FIntrepidNetworkGUID>() ? x->get_if<emit::FIntrepidNetworkGUID>()->ObjectId : 0;
                    if (const repl::Value* x = val(12)) s.play_rate = x->get_if<float>() ? *x->get_if<float>() : 0.0f;
                    if (const repl::Value* x = val(13)) s.position = x->get_if<float>() ? *x->get_if<float>() : 0.0f;
                    if (const repl::Value* x = val(14)) s.jump = x->get_if<bool>() && *x->get_if<bool>();
                    if (const repl::Value* x = val(15)) s.counter = x->get_if<int64_t>() ? static_cast<int32_t>(*x->get_if<int64_t>()) : 0;
                    if (const repl::Value* x = val(16)) s.mesh_yaw = x->get_if<uint64_t>() ? static_cast<uint16_t>(*x->get_if<uint64_t>()) : 0;
                    if (const repl::Value* x = val(17)) s.instigator = x->get_if<emit::FIntrepidNetworkGUID>() ? x->get_if<emit::FIntrepidNetworkGUID>()->ObjectId : 0;
                    s.with_exports = !d.exports.empty();
                    s.with_record_update = had_record_update;
                    out.push_back(s);
                }
            }
        }
    }
    return out;
}

/// Scans all non-open/non-close blocks on `ability_object` received by `viewer` and collects ReplicatedRecordsToLoad updates, any ClientEndAbility RPCs, and any leaked KnownAbilities/Cooldowns.
struct PresenceAbilityWireAudit {
    std::vector<std::pair<int64_t, int64_t>> records_added;
    size_t                                   end_ability_rpcs = 0;
    size_t                                   known_abilities_updates = 0;
    size_t                                   cooldown_updates = 0;
};

static PresenceAbilityWireAudit presence_audit_ability_wire(const PresenceClient& viewer, uint64_t ability_object) {
    PresenceAbilityWireAudit out;
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.channel <= 6 || d.open || d.close || d.content.bit_pos() <= 8) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& v : *views) {
            if (v.header.is_actor || v.header.object.ObjectId != ability_object) continue;
            size_t p = v.payload_pos;
            const size_t end = v.payload_pos + v.payload_bits;
            if (v.header.has_rep_layout) {
                const auto st = repl::read_rep_block(cls, d.content.data(), end, p);
                if (st) {
                    if (st->get(cls, "KnownAbilities") != nullptr) ++out.known_abilities_updates;
                    if (const repl::Value* rv = st->get(cls, "ReplicatedRecordsToLoad")) {
                        if (const auto* arr = rv->get_if<repl::ArrayValue>()) {
                            for (const repl::ElementState& e : arr->elements) {
                                const auto fg = e.values.find(1);
                                const auto ft = e.values.find(2);
                                if (fg != e.values.end() && fg->second.get_if<int64_t>()) {
                                    const int64_t tid = ft != e.values.end() && ft->second.get_if<int64_t>() ? *ft->second.get_if<int64_t>() : 0;
                                    out.records_added.emplace_back(*fg->second.get_if<int64_t>(), tid);
                                }
                            }
                        }
                    }
                }
            }
            if (p >= end) continue;
            size_t p_fast = p;
            if (const auto fields = repl::read_fast_array_fields(cls, d.content.data(), end, p_fast, repl::CodecOptions{})) {
                for (const repl::FastArrayField& f : *fields) {
                    if (std::string(cls.field(f.field)->name) == "Cooldowns") ++out.cooldown_updates;
                }
                continue;
            }
            size_t p_rpc = p;
            if (const auto calls = repl::read_rpc_fields(cls, d.content.data(), end, p_rpc)) {
                for (const repl::RpcCall& c : *calls) {
                    if (c.decoded && std::string(c.rpc->name) == "ClientEndAbility") ++out.end_ability_rpcs;
                }
            }
        }
    }
    return out;
}

static BunchWriter presence_ability_rpc_bunch(const emit::FIntrepidNetworkGUID& ability, const char* name, const repl::RpcParams& params) {
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    const schema::RpcSchema* rpc = cls.rpc(name);
    BunchWriter out;
    if (!rpc) return out;
    BunchWriter field;
    bool failed = false;
    repl::CodecOptions opts;
    opts.inline_objects = true;
    if (repl::write_rpc_field(cls, *rpc, params, field, opts, &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = ability;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

static BunchWriter presence_trigger_bunch(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t instance, int32_t anim_index = 0, double in_x = 1.0, double in_y = 0.0,
                                          std::optional<repl::Vec3d> place = std::nullopt,
                                          std::optional<emit::FIntrepidNetworkGUID> target = std::nullopt, bool pvp_force = false) {
    const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerTriggerAbility");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(guid));
    if (ok && instance != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(instance));
    if (ok && anim_index != 0) ok = repl::set_rpc_param(*rpc, p, "AnimationIndex", repl::Value::i64(anim_index));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{in_x, in_y}));
    if (ok && target) {
        repl::ArrayValue targets;
        repl::ElementState te;
        te.values[1] = repl::Value(*target);
        targets.elements.push_back(std::move(te));
        ok = repl::set_rpc_param(*rpc, p, "Targets", repl::Value(std::move(targets)));
    }
    if (ok && place) {
        repl::ArrayValue transforms;
        repl::ElementState tt;
        tt.values[1] = repl::Value(repl::Quat{0.0, 0.0, 0.0});
        tt.values[2] = repl::Value(*place);
        tt.values[3] = repl::Value(repl::Vec3d{1.0, 1.0, 1.0});
        transforms.elements.push_back(std::move(tt));
        ok = repl::set_rpc_param(*rpc, p, "TargetTransforms", repl::Value(std::move(transforms)));
    }
    if (ok && pvp_force) ok = repl::set_rpc_param(*rpc, p, "bPvpForceFlag", repl::Value::boolean(true));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(-1));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(repl::ItemInstance{}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(24));
    return ok ? presence_ability_rpc_bunch(ability, "ServerTriggerAbility", p) : BunchWriter();
}

static BunchWriter presence_cancel_bunch(const emit::FIntrepidNetworkGUID& ability, int32_t instance) {
    const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerNotifyHeldAbilityCancelled");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "CancelledTime", repl::Value::f32(0.25f));
    if (ok && instance != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(instance));
    ok = ok && repl::set_rpc_param(*rpc, p, "CancelSectionIndex", repl::Value::i64(-1));
    return ok ? presence_ability_rpc_bunch(ability, "ServerNotifyHeldAbilityCancelled", p) : BunchWriter();
}

static void test_presence_a_sit_is_seen_by_the_other_player() {
    std::printf("players seeing each other: a /sit and a /wave are sent to the other player's client with their items, montages and exports, with 0 and 3 view threads\n");
    const char* real = std::getenv("AOC_CONTENT_DB");
    const bool real_db = real != nullptr && *real != '\0';
    char text[420];
    for (const unsigned threads : {0u, 3u}) {
        g_counter = 1;
        PresenceEndpoints e(threads, real_db);
        Rig& rig = *e.rig;
        Clock::time_point now = t0;
        std::vector<PresenceClient*> all;
        PresenceClient a(50510, "cyb"), b(50511, "ayla");
        presence_join(rig, all, a, cyb_record(), now);
        presence_join(rig, all, b, presence_record(presence_id(2), "ayla", 4), now);
        presence_phase_in(rig, all, a, now);
        presence_phase_in(rig, all, b, now);
        presence_idle(rig, all, now, 25);
        const PlayerSession* sa = rig.ep.player_at(a.addr);
        CHECK(sa != nullptr, "(cyb's session is there)");
        if (!sa) return;
        const uint64_t ability_object = sa->bootstrap().setup().guids.ability.ObjectId;
        size_t before_deleted = 0;
        const size_t before = presence_seen_items(b, ability_object, &before_deleted).size();
        std::snprintf(text, sizeof(text), "%u view thread(s): before the sit ayla's client has been sent no ability item of cyb's pawn (%zu)", threads, before);
        CHECK(before == 0, text);

        a.out.push_back(a.j.client->actor(3, presence_emote_bunch("sit"), true));
        presence_idle(rig, all, now, 12);
        std::vector<PresenceSeenItem> seen = presence_seen_items(b, ability_object);
        const auto rest_montage = bootstrap::montage_for(bootstrap::kRestMontagePath);
        std::snprintf(text, sizeof(text), "%u view thread(s): cyb sits: ayla's client is sent cyb's Rest item (%zu items), with the Rest montage and the export of its path in the chain", threads, seen.size());
        CHECK(seen.size() == 1 && seen[0].ability == content::kGuidRest && rest_montage && seen[0].montage == rest_montage->guid.ObjectId && seen[0].with_exports && !seen[0].jump && seen[0].counter == 0, text);

        a.out.push_back(a.j.client->actor(3, presence_emote_bunch("SIT"), true));
        presence_idle(rig, all, now, 12);
        seen = presence_seen_items(b, ability_object);
        std::snprintf(text, sizeof(text), "%u view thread(s): cyb stands up: ayla's client is sent the same item with the montage jumped to its end section (%zu items)", threads, seen.size());
        CHECK(seen.size() == 2 && seen[1].ability == content::kGuidRest && seen[1].jump && seen[1].position == 5.82606792f && seen[1].counter == 1, text);
        CHECK(!rig.ep.player_at(a.addr)->abilities_failed(), "(cyb's abilities are on)");
        // a /wave (its ability is in the real content.db only): the item names the Wave02 montage and the chain that carries it exports the montage's path
        if (real_db) {
            a.out.push_back(a.j.client->actor(3, presence_emote_bunch("wave"), true));
            presence_idle(rig, all, now, 12);
            seen = presence_seen_items(b, ability_object);
            std::snprintf(text, sizeof(text), "%u view thread(s): cyb waves: ayla's client is sent cyb's Emote_Wave item with a montage and an export in the same chain (%zu items)", threads, seen.size());
            CHECK(seen.size() == 3 && seen[2].ability == kPresenceEmoteWave && seen[2].montage != 0 && seen[2].with_exports, text);
        }
        // cyb's own client is sent its own item as ever: one Rest item on its own pawn, and none of the other player's
        std::snprintf(text, sizeof(text), "%u view thread(s): ayla sat nothing: cyb's client has been sent no ability item of ayla's pawn", threads);
        const uint64_t ayla_ability = rig.ep.player_at(b.addr)->bootstrap().setup().guids.ability.ObjectId;
        CHECK(presence_seen_items(a, ayla_ability).empty(), text);
    }
}
AOC_REGISTER_TEST(test_presence_a_sit_is_seen_by_the_other_player);

static void test_presence_other_players_see_casts_dodge_sprint_and_death() {
    std::printf("players seeing each other: Sprint, directional Dodge, combat cast-bar and death cleanup replicate to observers on 0 and 3 view threads with zero ClientEndAbility/KnownAbilities/Cooldowns\n");
    const char* real = std::getenv("AOC_CONTENT_DB");
    const bool real_db = real != nullptr && *real != '\0';
    char text[420];
    for (const unsigned threads : {0u, 3u}) {
        g_counter = 1;
        PresenceEndpoints e(threads, real_db);
        Rig& rig = *e.rig;
        Clock::time_point now = t0;
        std::vector<PresenceClient*> all;
        PresenceClient a(50520, "mage"), b(50521, "ayla");
        svc::Character mage = cyb_record();
        if (real_db) {
            mage.class_id = 8;
            mage.class_name = "Mage";
            mage.archetype_id = 17750;
            mage.level = 25;
        }
        presence_join(rig, all, a, mage, now);
        presence_join(rig, all, b, presence_record(presence_id(2), "ayla", 4), now);
        presence_phase_in(rig, all, a, now);
        presence_phase_in(rig, all, b, now);
        presence_idle(rig, all, now, 25);
        PlayerSession* sa = const_cast<PlayerSession*>(rig.ep.player_at(a.addr));
        CHECK(sa != nullptr, "(caster's session is there)");
        if (!sa) return;
        const auto ability_guid = sa->bootstrap().setup().guids.ability;
        const uint64_t ability_object = ability_guid.ObjectId;
        const uint64_t pawn_object = sa->bootstrap().setup().guids.pawn.ObjectId;
        const uint32_t a_pawn_ch = sa->channel_of(bs::Role::Pawn);
        int32_t next_id = 0;

        // 1. Sprint #1 start -> cancel sends in-place Montage=0 stop (zero deletes)
        const int32_t sprint_id = next_id++;
        a.out.push_back(a.j.client->actor(a_pawn_ch, presence_trigger_bunch(ability_guid, content::kGuidSprint, sprint_id), true));
        presence_idle(rig, all, now, 10);
        size_t del = 0;
        std::vector<PresenceSeenItem> seen = presence_seen_items(b, ability_object, &del);
        const auto sprint_montage = bootstrap::montage_for(bootstrap::kSprintMontagePath);
        const auto rest_montage = bootstrap::montage_for(bootstrap::kRestMontagePath);
        std::snprintf(text, sizeof(text), "%u view thread(s): observer receives Sprint with record update, montage, export and instigator (%zu items)", threads, seen.size());
        CHECK(seen.size() == 1 && del == 0 && seen[0].ability == content::kGuidSprint && seen[0].group == "Sprint" && sprint_montage &&
                  seen[0].montage == sprint_montage->guid.ObjectId && seen[0].counter == 0 && seen[0].with_exports && seen[0].with_record_update &&
                  seen[0].instigator == pawn_object && seen[0].targets == 0 && seen[0].target_transforms == 0,
              text);
        const int32_t sprint1_elem = seen.empty() ? 0 : seen[0].element;
        a.out.push_back(a.j.client->actor(a_pawn_ch, presence_cancel_bunch(ability_guid, sprint_id), true));
        presence_idle(rig, all, now, 10);
        seen = presence_seen_items(b, ability_object, &del);
        std::snprintf(text, sizeof(text), "%u view thread(s): cancelling Sprint sends in-place Montage=0 with MontageGroup Sprint and AnimationCounter 1 (items=%zu, deleted=%zu)",
                      threads, seen.size(), del);
        CHECK(seen.size() == 2 && del == 0 && seen[1].element == sprint1_elem && seen[1].ability == content::kGuidSprint &&
                  seen[1].group == "Sprint" && seen[1].montage == 0 && seen[1].counter == 1 && !seen[1].with_exports,
              text);

        // 2. Sprint #2 prunes retired Sprint #1 (DEL=1) and starts fresh (AnimationCounter=0), then same-tick Sprint stop + /sit sends BOTH
        const int32_t sprint2_id = next_id++;
        a.out.push_back(a.j.client->actor(a_pawn_ch, presence_trigger_bunch(ability_guid, content::kGuidSprint, sprint2_id), true));
        presence_idle(rig, all, now, 10);
        seen = presence_seen_items(b, ability_object, &del);
        std::snprintf(text, sizeof(text), "%u view thread(s): second Sprint prunes retired element (del=%zu) and starts fresh with AnimationCounter 0 (%zu items)",
                      threads, del, seen.size());
        CHECK(seen.size() == 3 && del == 1 && seen[2].element != sprint1_elem && seen[2].ability == content::kGuidSprint &&
                  seen[2].group == "Sprint" && sprint_montage && seen[2].montage == sprint_montage->guid.ObjectId && seen[2].counter == 0 &&
                  !seen[2].with_record_update,
              text);
        const int32_t sprint2_elem = seen.size() >= 3 ? seen[2].element : 0;
        a.out.push_back(a.j.client->actor(3, presence_emote_bunch("sit"), true));   // ends Sprint #2 and starts Rest in the same tick
        presence_idle(rig, all, now, 10);
        seen = presence_seen_items(b, ability_object, &del);
        bool saw_sprint2_stop = false, saw_rest_add = false;
        for (size_t i = 3; i < seen.size(); ++i) {
            if (seen[i].element == sprint2_elem && seen[i].ability == content::kGuidSprint && seen[i].group == "Sprint" &&
                seen[i].montage == 0 && seen[i].counter == 1) {
                saw_sprint2_stop = true;
            }
            if (seen[i].ability == content::kGuidRest && seen[i].group == "DefaultGroup" && rest_montage &&
                seen[i].montage == rest_montage->guid.ObjectId && seen[i].with_exports) {
                saw_rest_add = true;
            }
        }
        std::snprintf(text, sizeof(text), "%u view thread(s): same-tick Sprint stop + /sit sends BOTH Sprint Montage=0 stop and Rest add without deleting Sprint (items=%zu, del=%zu)",
                      threads, seen.size(), del);
        CHECK(seen.size() == 5 && del == 1 && saw_sprint2_stop && saw_rest_add, text);

        // 3. Directional Dodge (forward index 5, diagonal (1, -1) -> MeshYaw 57344) prunes retired Sprint #2 (del=2), then expiry sends Montage=0
        const size_t seen_before_dodge = seen.size();
        const int32_t dodge_id = next_id++;
        a.out.push_back(a.j.client->actor(a_pawn_ch, presence_trigger_bunch(ability_guid, content::kGuidDodge, dodge_id, 5, 1.0, -1.0), true));
        presence_idle(rig, all, now, 8);
        seen = presence_seen_items(b, ability_object, &del);
        bool saw_dodge_add = false;
        int32_t dodge_elem = 0;
        for (size_t i = seen_before_dodge; i < seen.size(); ++i) {
            if (seen[i].ability == content::kGuidDodge && seen[i].mesh_yaw == 57344 && seen[i].montage != 0 &&
                seen[i].with_exports && seen[i].with_record_update) {
                saw_dodge_add = true;
                dodge_elem = seen[i].element;
            }
        }
        std::snprintf(text, sizeof(text), "%u view thread(s): observer receives directional Dodge with MeshYaw 57344, montage, export and record update while pruning retired Sprint (del=%zu)",
                      threads, del);
        CHECK(saw_dodge_add && del == 2, text);
        const size_t seen_after_dodge = seen.size();
        presence_idle(rig, all, now, 20);   // 0.8 s -> Dodge expires
        seen = presence_seen_items(b, ability_object, &del);
        std::snprintf(text, sizeof(text), "%u view thread(s): Dodge end sends in-place Montage=0 stop with AnimationCounter 1 (items=%zu, del=%zu)",
                      threads, seen.size(), del);
        CHECK(seen.size() == seen_after_dodge + 1 && del == 2 && seen.back().element == dodge_elem &&
                  seen.back().ability == content::kGuidDodge && seen.back().montage == 0 && seen.back().counter == 1,
              text);

        // 4. Refused trigger emits zero observer updates
        const size_t seen_before_refusal = seen.size();
        const size_t del_before_refusal = del;
        a.out.push_back(a.j.client->actor(a_pawn_ch, presence_trigger_bunch(ability_guid, kPresenceNotRun, next_id++), true));
        presence_idle(rig, all, now, 8);
        seen = presence_seen_items(b, ability_object, &del);
        std::snprintf(text, sizeof(text), "%u view thread(s): refused trigger sends zero ability updates to observer", threads);
        CHECK(seen.size() == seen_before_refusal && del == del_before_refusal, text);

        // 5. Combat cast-bar ability (Mage_MagmaField, CastDuration 2.0 s) + caster death cleanup sends in-place Montage=0
        if (real_db) {
            sa->teach_ability(kPresenceMagmaField);
            const size_t seen_before_magma = seen.size();
            const int32_t magma_id = next_id++;
            a.out.push_back(a.j.client->actor(a_pawn_ch, presence_trigger_bunch(ability_guid, kPresenceMagmaField, magma_id, 0, 1.0, 0.0, repl::Vec3d{kX + 300.0, kY, kZ}), true));
            presence_idle(rig, all, now, 10);
            seen = presence_seen_items(b, ability_object, &del);
            std::snprintf(text, sizeof(text), "%u view thread(s): observer receives MagmaField with CastDuration 2.0, montage, export and record update (%zu items, del=%zu)",
                          threads, seen.size(), del);
            CHECK(seen.size() == seen_before_magma + 1 && del == 3 && seen.back().ability == kPresenceMagmaField &&
                      std::fabs(seen.back().cast_duration - 2.0f) < 1e-3f && seen.back().montage != 0 && seen.back().with_exports &&
                      seen.back().with_record_update && seen.back().instigator == pawn_object,
                  text);
            const int32_t magma_elem = seen.empty() ? 0 : seen.back().element;
            const int32_t magma_ctr = seen.empty() ? 0 : seen.back().counter;
            const size_t seen_before_death = seen.size();

            // Kill caster mid-cast -> observer receives in-place Montage=0 with incremented AnimationCounter
            PlayerHandle handle;
            for (const PlayerHandle& h : rig.ep.players()) {
                if (h.player == sa) handle = h;
            }
            CHECK(handle && handle.player->gm_kill(*handle.connection, now, "test").ok, "(caster dies mid-cast)");
            presence_idle(rig, all, now, 10);
            seen = presence_seen_items(b, ability_object, &del);
            bool saw_magma_stop = false;
            for (size_t i = seen_before_death; i < seen.size(); ++i) {
                if (seen[i].element == magma_elem && seen[i].ability == kPresenceMagmaField && seen[i].montage == 0 && seen[i].counter == magma_ctr + 1) {
                    saw_magma_stop = true;
                }
            }
            std::snprintf(text, sizeof(text), "%u view thread(s): caster death mid-cast sends in-place Montage=0 with incremented AnimationCounter (del=%zu)", threads, del);
            CHECK(saw_magma_stop && del == 3, text);
        }

        // 6. Wire audit: dynamic ReplicatedRecordsToLoad entries carry valid TypeId; zero ClientEndAbility, KnownAbilities or Cooldowns sent to observer
        const PresenceAbilityWireAudit audit = presence_audit_ability_wire(b, ability_object);
        auto has_rec = [&](int64_t g) {
            for (const auto& [rg, rt] : audit.records_added) {
                if (rg == g && rt == content::kTypeAbilityRecord) return true;
            }
            return false;
        };
        std::snprintf(text, sizeof(text), "%u view thread(s): observer wire carries Sprint, Dodge%s records with TypeId, and zero ClientEndAbility/KnownAbilities/Cooldowns", threads,
                      real_db ? " and MagmaField" : "");
        CHECK(has_rec(content::kGuidSprint) && has_rec(content::kGuidDodge) && (!real_db || has_rec(kPresenceMagmaField)) &&
                  audit.end_ability_rpcs == 0 && audit.known_abilities_updates == 0 && audit.cooldown_updates == 0,
              text);
    }
}
AOC_REGISTER_TEST(test_presence_other_players_see_casts_dodge_sprint_and_death);

struct PresenceClientHit {
    bool              reliable = false;
    bool              with_exports = false;
    uint32_t          rpc_field = 0;
    repl::HitInstance hit;
};

/// Collects ClientHitConfirmationsReliable (`reliable=true`) or unreliable ClientHitConfirmations (`reliable=false`) received on `viewer`'s PC channel.
static std::vector<PresenceClientHit> presence_seen_client_hits(const PresenceClient& viewer, uint32_t pc_channel, bool reliable) {
    std::vector<PresenceClientHit> out;
    const schema::ClassSchema& cls = class_named("AoCPlayerControllerBP_C");
    const std::string_view wanted = reliable ? "ClientHitConfirmationsReliable" : "ClientHitConfirmations";
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.channel != pc_channel || d.open || d.close || d.content.bit_pos() <= 8) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& v : *views) {
            if (!v.header.is_actor || v.header.has_rep_layout) continue;
            size_t p = v.payload_pos;
            const size_t end = v.payload_pos + v.payload_bits;
            if (const auto calls = repl::read_rpc_fields(cls, d.content.data(), end, p)) {
                for (const repl::RpcCall& c : *calls) {
                    if (!c.decoded || !c.rpc || std::string_view(c.rpc->name) != wanted) continue;
                    if (const auto parsed = repl::parse_hit_confirmations(c)) {
                        for (const repl::HitInstance& h : parsed->hits) {
                            out.push_back({d.reliable, !d.exports.empty(), c.rpc->field_index, h});
                        }
                    }
                }
            }
        }
    }
    return out;
}

/// Counts any ProxyMulticastHitConfirmation calls on any AbilityComponent block delivered to `viewer` (must always be 0 on game clients).
static size_t presence_count_proxy_hit_rpcs(const PresenceClient& viewer) {
    size_t count = 0;
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.open || d.close || d.content.bit_pos() <= 8) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& v : *views) {
            if (v.header.is_actor) continue;
            size_t p = v.payload_pos;
            const size_t end = v.payload_pos + v.payload_bits;
            if (v.header.has_rep_layout && !repl::read_rep_block(cls, d.content.data(), end, p)) continue;
            if (p >= end) continue;
            if (const auto calls = repl::read_rpc_fields(cls, d.content.data(), end, p)) {
                for (const repl::RpcCall& c : *calls) {
                    if (c.rpc && std::string_view(c.rpc->name) == "ProxyMulticastHitConfirmation") ++count;
                }
            }
        }
    }
    return count;
}

/// Decodes initial open bunch on `channel` for StealthInfo.bInStealth and StatRepInt32EveryoneProxy StealthLevel.
struct PresenceOpenStealth {
    std::optional<bool>  stealth;
    std::optional<float> stealth_level;
};

static PresenceOpenStealth presence_open_stealth(const PresenceClient& viewer, uint32_t channel, uint64_t stats_object, const repl::Actor& owner_pawn) {
    PresenceOpenStealth out;
    const schema::ClassSchema& pawn_cls = class_named("PlayerPawn_C");
    const schema::ClassSchema& stats_cls = class_named("UAoCStatsComponent");
    std::set<int64_t> extended_stats;
    for (const repl::Subobject& s : owner_pawn.subobjects) {
        if (!s.obj.schema || std::string_view(s.obj.schema->name) != "UAoCStatsComponent") continue;
        repl::FastArrays arrays = s.obj.arrays;
        if (const repl::FastArrayState* arr = arrays.get(*s.obj.schema, "StatRepInt32EveryoneProxy")) {
            for (const repl::FastArrayItem& it : arr->items()) {
                const auto f = it.values.values.find(1);
                const auto* st = f != it.values.values.end() ? f->second.get_if<repl::StatInt32Inst>() : nullptr;
                if (st && st->extended) extended_stats.insert(st->record);
            }
        }
    }
    repl::CodecOptions stat_opts;
    stat_opts.stat_int32_extended = [&extended_stats](int64_t record) { return extended_stats.count(record) != 0; };
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.channel != channel || !d.open || d.content.bit_pos() <= 64) continue;
        const size_t bits = d.content.bit_pos();
        for (size_t off = 64; off < bits; ++off) {
            const auto views = repl::read_content_blocks(d.content.data(), bits, off);
            if (!views || views->size() < 2 || !(*views)[0].header.is_actor || !(*views)[0].header.has_rep_layout) continue;
            bool found_stats = false;
            for (const repl::BlockView& v : *views) {
                if (!v.header.is_actor && v.header.object.ObjectId == stats_object) found_stats = true;
            }
            if (!found_stats) continue;
            PresenceOpenStealth candidate;
            for (const repl::BlockView& v : *views) {
                size_t p = v.payload_pos;
                const size_t end = v.payload_pos + v.payload_bits;
                if (v.header.is_actor && v.header.has_rep_layout) {
                    if (const auto st = repl::read_rep_block(pawn_cls, d.content.data(), end, p)) {
                        if (const repl::Value* bv = st->get(pawn_cls, "StealthInfo.bInStealth")) {
                            if (const bool* b = bv->get_if<bool>()) candidate.stealth = *b;
                        }
                    }
                } else if (!v.header.is_actor && v.header.object.ObjectId == stats_object) {
                    if (v.header.has_rep_layout && !repl::read_rep_block(stats_cls, d.content.data(), end, p)) continue;
                    if (p >= end) continue;
                    if (const auto fields = repl::read_fast_array_fields(stats_cls, d.content.data(), end, p, stat_opts)) {
                        for (const repl::FastArrayField& f : *fields) {
                            if (std::string(stats_cls.field(f.field)->name) != "StatRepInt32EveryoneProxy") continue;
                            for (const auto& ch : f.delta.changed) {
                                const auto it = ch.values.values.find(1);
                                const auto* st = it != ch.values.values.end() ? it->second.get_if<repl::StatInt32Inst>() : nullptr;
                                if (st && st->record == bootstrap::kStatStealthLevel) candidate.stealth_level = std::bit_cast<float>(st->value);
                            }
                        }
                    }
                }
            }
            if (candidate.stealth.has_value() && candidate.stealth_level.has_value()) return candidate;
        }
    }
    return out;
}

/// Collects StealthInfo.bInStealth updates sent on `channel` (an observer's channel for another player's pawn).
static std::vector<bool> presence_seen_stealth_updates(const PresenceClient& viewer, uint32_t channel) {
    std::vector<bool> out;
    const schema::ClassSchema& cls = class_named("PlayerPawn_C");
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.channel != channel || d.open || d.close || d.content.bit_pos() <= 8) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& v : *views) {
            if (!v.header.is_actor || !v.header.has_rep_layout) continue;
            size_t p = v.payload_pos;
            const auto st = repl::read_rep_block(cls, d.content.data(), v.payload_pos + v.payload_bits, p);
            if (!st) continue;
            if (const repl::Value* bv = st->get(cls, "StealthInfo.bInStealth")) {
                if (const bool* b = bv->get_if<bool>()) out.push_back(*b);
            }
        }
    }
    return out;
}

/// Collects StatRepInt32EveryoneProxy updates for `stat_record` on `stats_object` received by `viewer`.
static std::vector<float> presence_seen_stat_updates(const PresenceClient& viewer, uint64_t stats_object, int64_t stat_record) {
    std::vector<float> out;
    const schema::ClassSchema& cls = class_named("UAoCStatsComponent");
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.channel <= 6 || d.open || d.close || d.content.bit_pos() <= 8) continue;
        const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!views) continue;
        for (const repl::BlockView& v : *views) {
            if (v.header.is_actor || v.header.object.ObjectId != stats_object) continue;
            size_t p = v.payload_pos;
            const size_t end = v.payload_pos + v.payload_bits;
            if (v.header.has_rep_layout && !repl::read_rep_block(cls, d.content.data(), end, p)) continue;
            if (p >= end) continue;
            const auto fields = repl::read_fast_array_fields(cls, d.content.data(), end, p);
            if (!fields) continue;
            for (const repl::FastArrayField& f : *fields) {
                if (std::string(cls.field(f.field)->name) != "StatRepInt32EveryoneProxy") continue;
                for (const auto& ch : f.delta.changed) {
                    const auto it = ch.values.values.find(1);
                    const auto* st = it != ch.values.values.end() ? it->second.get_if<repl::StatInt32Inst>() : nullptr;
                    if (st && st->record == stat_record) out.push_back(std::bit_cast<float>(st->value));
                }
            }
        }
    }
    return out;
}

/// Scans an open bunch on `channel` for `ability_object`'s ReplicatedActiveAbilities items (MontagePosition & bMayJumpToPosition).
static std::vector<PresenceSeenItem> presence_open_items(const PresenceClient& viewer, uint32_t channel, uint64_t ability_object) {
    std::vector<PresenceSeenItem> out;
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    for (const fake::Delivered& d : viewer.j.got) {
        if (d.channel != channel || !d.open || d.content.bit_pos() <= 64) continue;
        const size_t bits = d.content.bit_pos();
        for (size_t off = 64; off < bits; ++off) {
            const auto views = repl::read_content_blocks(d.content.data(), bits, off);
            if (!views || views->size() < 2) continue;
            bool matched = false;
            for (const repl::BlockView& v : *views) {
                if (v.header.is_actor || v.header.object.ObjectId != ability_object) continue;
                size_t p = v.payload_pos;
                const size_t end = v.payload_pos + v.payload_bits;
                if (v.header.has_rep_layout && !repl::read_rep_block(cls, d.content.data(), end, p)) continue;
                if (p >= end) continue;
                const auto fields = repl::read_fast_array_fields(cls, d.content.data(), end, p);
                if (!fields) continue;
                for (const repl::FastArrayField& f : *fields) {
                    if (std::string(cls.field(f.field)->name) != "ReplicatedActiveAbilities") continue;
                    for (const auto& c : f.delta.changed) {
                        const auto val = [&](uint16_t handle) -> const repl::Value* {
                            const auto it = c.values.values.find(handle);
                            return it == c.values.values.end() ? nullptr : &it->second;
                        };
                        PresenceSeenItem s;
                        if (const repl::Value* x = val(1)) s.ability = x->get_if<int64_t>() ? *x->get_if<int64_t>() : 0;
                        if (const repl::Value* x = val(11)) s.montage = x->get_if<emit::FIntrepidNetworkGUID>() ? x->get_if<emit::FIntrepidNetworkGUID>()->ObjectId : 0;
                        if (const repl::Value* x = val(13)) s.position = x->get_if<float>() ? *x->get_if<float>() : 0.0f;
                        if (const repl::Value* x = val(14)) s.jump = x->get_if<bool>() && *x->get_if<bool>();
                        out.push_back(s);
                        matched = true;
                    }
                }
            }
            if (matched) break;
        }
    }
    return out;
}

static void test_presence_s2_targets_ground_circles_hits_late_join_and_stealth() {
    std::printf("players seeing each other (S2): targets/exports, visible ground circles, ClientHitConfirmations fan-out, late-join MontagePosition and observer stealth on 0 and 3 view threads\n");
    const char* real = std::getenv("AOC_CONTENT_DB");
    if (!real || !*real) {
        std::printf("  (no AOC_CONTENT_DB: skipped)\n");
        return;
    }
    char text[420];
    for (const unsigned threads : {0u, 3u}) {
        // ---- Part A: 3 awake players A (caster), B (target), C (observer) + late joiner D (I1, I2, I3, I4) ----
        {
            g_counter = 1;
            PresenceEndpoints e(threads, true);
            {
                std::string gerr;
                auto nav = nav::AreaNav::from_file(navfix::build_file(), &gerr);
                CHECK(nav && e.fx.world->adopt_ground(std::move(nav), gerr), "(world ground and CombatWorld started)");
            }
            Rig& rig = *e.rig;
            Clock::time_point now = t0;
            std::vector<PresenceClient*> all;
            PresenceClient caster(50610, "mage"), target(50611, "bram"), obs(50613, "ayla");
            svc::Character mage = cyb_record();
            mage.class_id = 8;
            mage.class_name = "Mage";
            mage.archetype_id = 17750;
            mage.level = 25;
            presence_join(rig, all, caster, mage, now);
            presence_join(rig, all, target, presence_record(presence_id(2), "bram", 4), now);
            presence_join(rig, all, obs, presence_record(presence_id(6), "ayla", 6), now);
            presence_phase_in(rig, all, caster, now);
            presence_phase_in(rig, all, target, now);
            presence_phase_in(rig, all, obs, now);
            presence_idle(rig, all, now, 25);

            PlayerSession* sc = const_cast<PlayerSession*>(rig.ep.player_at(caster.addr));
            PlayerSession* st = const_cast<PlayerSession*>(rig.ep.player_at(target.addr));
            PlayerSession* so = const_cast<PlayerSession*>(rig.ep.player_at(obs.addr));
            CHECK(sc && st && so, "(caster, target and observer sessions ready)");
            if (!sc || !st || !so) return;

            const auto caster_ability = sc->bootstrap().setup().guids.ability;
            const auto caster_pawn = sc->bootstrap().setup().guids.pawn;
            const uint64_t caster_pawn_id = caster_pawn.ObjectId;
            const auto target_pawn = st->bootstrap().setup().guids.pawn;
            const auto target_cyl = st->bootstrap().setup().guids.collision_cylinder;
            const uint32_t caster_pawn_ch = sc->channel_of(bs::Role::Pawn);
            const uint32_t caster_pc_ch = sc->channel_of(bs::Role::PlayerController);
            const uint32_t target_pc_ch = st->channel_of(bs::Role::PlayerController);
            const uint32_t obs_pc_ch = so->channel_of(bs::Role::PlayerController);
            int32_t next_id = 0;

            const abilities::Catalog* cat = e.fx.world->ability_catalog();
            const abilities::AbilityDef* frost = cat ? cat->ability_named("Mage_Frostbolt") : nullptr;
            const abilities::AbilityDef* magma = cat ? cat->ability_named("Mage_MagmaField") : nullptr;
            const abilities::AbilityDef* lament = cat ? cat->ability_named("Mage_ChillingLament") : nullptr;
            const abilities::AbilityDef* heal = cat ? cat->ability_named("Cleric_Mend") : nullptr;
            CHECK(frost && magma && heal, "(catalog has Frostbolt, MagmaField and Mend)");
            if (!frost || !magma || !heal) return;
            sc->teach_ability(frost->row.guid);
            sc->teach_ability(magma->row.guid);
            sc->teach_ability(heal->row.guid);
            if (lament) sc->teach_ability(lament->row.guid);

            // I1: Targeted Frostbolt at target player's full 3-word cylinder GUID with bPvpForceFlag=true
            const int32_t frost_id = next_id++;
            caster.out.push_back(caster.j.client->actor(
                caster_pawn_ch,
                presence_trigger_bunch(caster_ability, frost->row.guid, frost_id, 0, 1.0, 0.0, std::nullopt, target_cyl, /*pvp_force=*/true),
                true));
            presence_idle(rig, all, now, 12);
            std::vector<PresenceSeenItem> seen = presence_seen_items(obs, caster_ability.ObjectId);
            std::snprintf(text, sizeof(text), "%u view thread(s): I1 targeted Frostbolt mirrors full 3-word cylinder GUID, TargetTransforms, bPvpForceFlag=true and exports", threads);
            CHECK(!seen.empty() && seen.back().ability == frost->row.guid && seen.back().targets == 1 &&
                      seen.back().first_target == target_cyl && seen.back().target_transforms == 1 &&
                      seen.back().pvp_force && seen.back().with_exports,
                  text);

            // Wait for Frostbolt to finish, injure target player B slightly, then verify I3 (ClientHitConfirmations fan-out) on Cleric_Mend A -> B
            presence_idle(rig, all, now, 65);
            for (const PlayerHandle& h : rig.ep.players()) {
                if (h.player == st) st->take_damage(*h.connection, 80.0, now);
            }
            presence_idle(rig, all, now, 6);
            const size_t a_rel_before = presence_seen_client_hits(caster, caster_pc_ch, true).size();
            const size_t a_unrel_before = presence_seen_client_hits(caster, caster_pc_ch, false).size();
            const size_t b_rel_before = presence_seen_client_hits(target, target_pc_ch, true).size();
            const size_t b_unrel_before = presence_seen_client_hits(target, target_pc_ch, false).size();
            const size_t c_unrel_before = presence_seen_client_hits(obs, obs_pc_ch, false).size();
            const int32_t mend_id = next_id++;
            caster.out.push_back(caster.j.client->actor(
                caster_pawn_ch,
                presence_trigger_bunch(caster_ability, heal->row.guid, mend_id, 0, 1.0, 0.0, std::nullopt, target_cyl),
                true));
            presence_idle(rig, all, now, 40);

            const auto a_rel = presence_seen_client_hits(caster, caster_pc_ch, true);
            const auto a_unrel = presence_seen_client_hits(caster, caster_pc_ch, false);
            const auto b_rel = presence_seen_client_hits(target, target_pc_ch, true);
            const auto b_unrel = presence_seen_client_hits(target, target_pc_ch, false);
            const auto c_unrel = presence_seen_client_hits(obs, obs_pc_ch, false);
            std::snprintf(text, sizeof(text), "%u view thread(s): I3 zero ProxyMulticastHitConfirmation RPCs sent to A, B or C", threads);
            CHECK(presence_count_proxy_hit_rpcs(caster) == 0 && presence_count_proxy_hit_rpcs(target) == 0 &&
                      presence_count_proxy_hit_rpcs(obs) == 0,
                  text);
            std::snprintf(text, sizeof(text), "%u view thread(s): I3 caster A receives ClientHitConfirmationsReliable (%zu -> %zu) and 0 unreliable observer confirms (%zu -> %zu)",
                          threads, a_rel_before, a_rel.size(), a_unrel_before, a_unrel.size());
            CHECK(a_rel.size() > a_rel_before && a_rel.back().reliable && a_unrel.size() == a_unrel_before, text);
            std::snprintf(text, sizeof(text), "%u view thread(s): I3 target B receives ClientHitConfirmationsReliable once (%zu -> %zu) and 0 duplicate unreliable confirms (%zu -> %zu)",
                          threads, b_rel_before, b_rel.size(), b_unrel_before, b_unrel.size());
            CHECK(b_rel.size() == b_rel_before + 1 && b_rel.back().reliable && b_unrel.size() == b_unrel_before, text);
            bool c_mend_ok = false;
            for (size_t i = c_unrel_before; i < c_unrel.size(); ++i) {
                const PresenceClientHit& ch = c_unrel[i];
                if (!ch.reliable && ch.rpc_field == 170 && ch.with_exports && ch.hit.instigator == caster_pawn &&
                    !ch.hit.targets.empty() && ch.hit.targets[0].hit_comp == target_pawn) {
                    c_mend_ok = true;
                }
            }
            std::snprintf(text, sizeof(text), "%u view thread(s): I3 awake observer C receives unreliable ClientHitConfirmations (field 170) with Instigator=A, target=B and cylinder export (%zu -> %zu)",
                          threads, c_unrel_before, c_unrel.size());
            CHECK(c_mend_ok, text);

            // I2 + I4: Mage_MagmaField (visible ground circle, 2.0 s cast bar) + late-joining 4th player D mid-cast
            const size_t obs_items_before_magma = presence_seen_items(obs, caster_ability.ObjectId).size();
            const int32_t magma_id = next_id++;
            caster.out.push_back(caster.j.client->actor(
                caster_pawn_ch,
                presence_trigger_bunch(caster_ability, magma->row.guid, magma_id, 0, 1.0, 0.0, repl::Vec3d{kX + 300.0, kY, kZ}),
                true));
            presence_idle(rig, all, now, 18);   // ~0.72 s into 2.0 s cast bar

            // Late joiner D enters mid-cast: must receive MontagePosition > 0.3 s + bMayJumpToPosition=true, and ZERO replayed past ClientHitConfirmations!
            PresenceClient late(50612, "late");
            presence_join(rig, all, late, presence_record(presence_id(3), "late", 5), now);
            presence_phase_in(rig, all, late, now);
            presence_idle(rig, all, now, 8);
            const PlayerSession* sl = rig.ep.player_at(late.addr);
            const uint32_t late_caster_ch = sl && sl->actor_view() ? sl->actor_view()->channel_of(caster_pawn_id) : 0;
            const uint32_t late_pc_ch = sl ? sl->channel_of(bs::Role::PlayerController) : 0;
            const auto late_open = late_caster_ch ? presence_open_items(late, late_caster_ch, caster_ability.ObjectId) : std::vector<PresenceSeenItem>{};
            bool late_mid_cast_ok = false;
            for (const PresenceSeenItem& it : late_open) {
                if (it.ability == magma->row.guid && it.montage != 0 && it.jump && it.position > 0.3f && it.position <= 2.01f) late_mid_cast_ok = true;
            }
            std::snprintf(text, sizeof(text), "%u view thread(s): I4 late joiner opens mid-cast pawn with MontagePosition > 0.3 s and bMayJumpToPosition=true", threads);
            CHECK(late_mid_cast_ok, text);

            const auto late_past_hits = late_pc_ch ? presence_seen_client_hits(late, late_pc_ch, false) : std::vector<PresenceClientHit>{};
            std::snprintf(text, sizeof(text), "%u view thread(s): I3 late joiner D receives 0 replayed past ClientHitConfirmations (%zu) and 0 ProxyMulticastHitConfirmation (%zu)",
                          threads, late_past_hits.size(), presence_count_proxy_hit_rpcs(late));
            CHECK(late_past_hits.empty() && presence_count_proxy_hit_rpcs(late) == 0, text);

            // Already-watching observer must receive ONLY the single MagmaField add (zero extra per-tick MontagePosition updates while casting!)
            const size_t obs_items_during_magma = presence_seen_items(obs, caster_ability.ObjectId).size();
            std::snprintf(text, sizeof(text), "%u view thread(s): I4 existing observer receives zero extra per-tick MontagePosition updates during cast (%zu -> %zu)",
                          threads, obs_items_before_magma, obs_items_during_magma);
            CHECK(obs_items_during_magma == obs_items_before_magma + 1, text);

            // Wait for MagmaField zone to open, fade out, and destroy: verify awake observer sees ActorKind::Effect open + bFadingOut + Destroyed!
            bool saw_effect_awake = false;
            uint32_t obs_effect_ch = 0;
            bool saw_effect_open = false, saw_effect_fade = false, saw_effect_close = false;
            const schema::ClassSchema& eff_cls = class_named("AAoCAbilityLingeringEffect");
            size_t scan_idx = 0;
            for (int step_i = 0; step_i < 450 && !(saw_effect_open && saw_effect_fade && saw_effect_close); ++step_i) {
                presence_idle(rig, all, now, 1);
                if (!saw_effect_awake && so->actor_view()) {
                    e.fx.world->registry().for_each([&](const world::WorldActor& wa) {
                        if (wa.kind == world::ActorKind::Effect && wa.owner == static_cast<uint64_t>(sc->bootstrap().setup().player_id) &&
                            so->actor_view()->state_of(wa.id) == world::ClientState::Awake) {
                            saw_effect_awake = true;
                            obs_effect_ch = so->actor_view()->channel_of(wa.id);
                        }
                    });
                }
                if (obs_effect_ch != 0) {
                    for (; scan_idx < obs.j.got.size(); ++scan_idx) {
                        const fake::Delivered& d = obs.j.got[scan_idx];
                        if (d.channel != obs_effect_ch) continue;
                        if (d.open) saw_effect_open = true;
                        if (d.close) saw_effect_close = true;
                        if (!d.open && !d.close && d.content.bit_pos() > 8) {
                            if (const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0)) {
                                for (const repl::BlockView& v : *views) {
                                    if (!v.header.is_actor || !v.header.has_rep_layout) continue;
                                    size_t p = v.payload_pos;
                                    if (const auto st_rep = repl::read_rep_block(eff_cls, d.content.data(), v.payload_pos + v.payload_bits, p)) {
                                        if (const repl::Value* fv = st_rep->get(eff_cls, "bFadingOut")) {
                                            if (fv->get_if<bool>() && *fv->get_if<bool>()) saw_effect_fade = true;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            std::snprintf(text, sizeof(text), "%u view thread(s): I2 awake observer receives MagmaField ground circle open (%d), bFadingOut (%d), and Destroyed close (%d)",
                          threads, saw_effect_open, saw_effect_fade, saw_effect_close);
            CHECK(saw_effect_awake && saw_effect_open && saw_effect_fade && saw_effect_close, text);
        }

        // ---- Part B: Ranger observer stealth (StealthInfo.bInStealth + live StealthLevel + decoded late-join open + stealth break) (I5) ----
        {
            g_counter = 1;
            PresenceEndpoints e(threads, true);
            Rig& rig = *e.rig;
            Clock::time_point now = t0;
            std::vector<PresenceClient*> all;
            PresenceClient ranger(50620, "ranger"), obs(50621, "ayla");
            svc::Character rc = cyb_record();
            rc.class_id = 1;
            rc.class_name = "Ranger";
            rc.archetype_id = 17746;
            rc.level = 25;
            presence_join(rig, all, ranger, rc, now);
            presence_join(rig, all, obs, presence_record(presence_id(2), "ayla", 4), now);
            presence_phase_in(rig, all, ranger, now);
            presence_phase_in(rig, all, obs, now);
            presence_idle(rig, all, now, 25);

            PlayerSession* sr = const_cast<PlayerSession*>(rig.ep.player_at(ranger.addr));
            PlayerSession* so = const_cast<PlayerSession*>(rig.ep.player_at(obs.addr));
            CHECK(sr && so && so->actor_view(), "(ranger and observer sessions ready)");
            if (!sr || !so || !so->actor_view()) return;

            const auto ranger_ability = sr->bootstrap().setup().guids.ability;
            const uint64_t ranger_pawn_id = sr->bootstrap().setup().guids.pawn.ObjectId;
            const uint64_t ranger_stats_id = sr->bootstrap().setup().guids.stats.ObjectId;
            const uint32_t ranger_pawn_ch = sr->channel_of(bs::Role::Pawn);
            const uint32_t obs_ranger_ch = so->actor_view()->channel_of(ranger_pawn_id);
            CHECK(obs_ranger_ch != 0, "(observer has ranger pawn open)");

            const abilities::Catalog* cat = e.fx.world->ability_catalog();
            const abilities::AbilityDef* camo = cat ? cat->ability_named("Ranger_Camouflage") : nullptr;
            CHECK(camo != nullptr && !camo->hits.empty(), "(catalog has Ranger_Camouflage)");
            if (!camo || camo->hits.empty()) return;
            sr->teach_ability(camo->row.guid);
            ranger.out.push_back(ranger.j.client->actor(ranger_pawn_ch, presence_trigger_bunch(ranger_ability, camo->row.guid, 1), true));
            presence_idle(rig, all, now, 4);
            {
                const schema::RpcSchema* hrpc = class_named("UAoCAbilityComponent").rpc("RequestHitVerification_Server");
                repl::HitRequest req;
                req.ability_guid = camo->row.guid;
                req.hit_guid = camo->hits[0].hit_guid;
                req.targeting_guid = camo->targetings.empty() ? repl::kTargetingDefaultSelf : camo->targetings[0].guid;
                req.components.push_back({sr->bootstrap().setup().guids.pawn, std::nullopt, 0.0f});
                req.actor_location = repl::quantize_vector(1, kX, kY, kZ);
                const auto hp = hrpc ? repl::hit_request_params(*hrpc, req) : std::nullopt;
                CHECK(hp.has_value(), "(Camouflage hit request builds)");
                if (hp) ranger.out.push_back(ranger.j.client->actor(ranger_pawn_ch, presence_ability_rpc_bunch(ranger_ability, "RequestHitVerification_Server", *hp), true));
            }
            presence_idle(rig, all, now, 20);

            const auto st_on = presence_seen_stealth_updates(obs, obs_ranger_ch);
            const auto sl_on = presence_seen_stat_updates(obs, ranger_stats_id, bootstrap::kStatStealthLevel);
            std::snprintf(text, sizeof(text), "%u view thread(s): I5 observer receives StealthInfo.bInStealth=true and StealthLevel=20 on Camouflage", threads);
            CHECK(st_on.size() == 1 && st_on[0] && !sl_on.empty() && std::fabs(sl_on.back() - 20.0f) < 1e-3f, text);

            // Late-joining observer opens already-stealthed ranger: decode actual open wire bunch for StealthInfo.bInStealth=true and StealthLevel=20
            PresenceClient late(50622, "late");
            presence_join(rig, all, late, presence_record(presence_id(3), "late", 5), now);
            presence_phase_in(rig, all, late, now);
            presence_idle(rig, all, now, 10);
            const PlayerSession* sl = rig.ep.player_at(late.addr);
            const uint32_t late_ranger_ch = sl && sl->actor_view() ? sl->actor_view()->channel_of(ranger_pawn_id) : 0;
            const PresenceOpenStealth late_st = late_ranger_ch ? presence_open_stealth(late, late_ranger_ch, ranger_stats_id, sr->bootstrap().pawn()) : PresenceOpenStealth{};
            std::snprintf(text, sizeof(text), "%u view thread(s): I5 late joiner decoded open bunch carries StealthInfo.bInStealth=true and StealthLevel=20", threads);
            CHECK(sl && sl->actor_view() && sl->actor_view()->state_of(ranger_pawn_id) == world::ClientState::Awake &&
                      late_st.stealth.has_value() && *late_st.stealth &&
                      late_st.stealth_level.has_value() && std::fabs(*late_st.stealth_level - 20.0f) < 1e-3f,
                  text);

            // Action break drops stealth -> observer receives StealthInfo.bInStealth=false and StealthLevel=25
            CHECK(sr->ability_pipeline() && sr->ability_pipeline()->break_stealth_on_action(sr->ability_pipeline()->now()),
                  "(action stealth-break fires)");
            presence_idle(rig, all, now, 12);
            const auto st_off = presence_seen_stealth_updates(obs, obs_ranger_ch);
            const auto sl_off = presence_seen_stat_updates(obs, ranger_stats_id, bootstrap::kStatStealthLevel);
            std::snprintf(text, sizeof(text), "%u view thread(s): I5 stealth break replicates StealthInfo.bInStealth=false and StealthLevel=25 to observer", threads);
            CHECK(st_off.size() == 2 && !st_off[1] && !sl_off.empty() && std::fabs(sl_off.back() - 25.0f) < 1e-3f, text);
        }

        // ---- Part C: Rogue_Stealth cleared on < 5% MaxHP lethal hit via take_damage on death tick to observers (I5) ----
        {
            g_counter = 1;
            PresenceEndpoints e(threads, true);
            Rig& rig = *e.rig;
            Clock::time_point now = t0;
            std::vector<PresenceClient*> all;
            PresenceClient rogue(50630, "rogue"), obs(50631, "ayla");
            svc::Character rg = cyb_record();
            rg.class_id = 5;
            rg.class_name = "Rogue";
            rg.archetype_id = 17752;
            rg.level = 25;
            presence_join(rig, all, rogue, rg, now);
            presence_join(rig, all, obs, presence_record(presence_id(2), "ayla", 4), now);
            presence_phase_in(rig, all, rogue, now);
            presence_phase_in(rig, all, obs, now);
            presence_idle(rig, all, now, 25);

            PlayerSession* srog = const_cast<PlayerSession*>(rig.ep.player_at(rogue.addr));
            PlayerSession* so = const_cast<PlayerSession*>(rig.ep.player_at(obs.addr));
            CHECK(srog && so && so->actor_view(), "(rogue and observer sessions ready)");
            if (!srog || !so || !so->actor_view()) return;

            const auto rogue_ability = srog->bootstrap().setup().guids.ability;
            const uint64_t rogue_pawn_id = srog->bootstrap().setup().guids.pawn.ObjectId;
            const uint32_t rogue_pawn_ch = srog->channel_of(bs::Role::Pawn);
            const uint32_t obs_rogue_ch = so->actor_view()->channel_of(rogue_pawn_id);
            const abilities::Catalog* cat = e.fx.world->ability_catalog();
            const abilities::AbilityDef* st = cat ? cat->ability_named("Rogue_Stealth") : nullptr;
            CHECK(st != nullptr && !st->hits.empty(), "(catalog has Rogue_Stealth)");
            if (!st || st->hits.empty()) return;

            srog->teach_ability(st->row.guid);
            rogue.out.push_back(rogue.j.client->actor(rogue_pawn_ch, presence_trigger_bunch(rogue_ability, st->row.guid, 1), true));
            presence_idle(rig, all, now, 4);
            {
                const schema::RpcSchema* hrpc = class_named("UAoCAbilityComponent").rpc("RequestHitVerification_Server");
                repl::HitRequest req;
                req.ability_guid = st->row.guid;
                req.hit_guid = st->hits[0].hit_guid;
                req.targeting_guid = st->targetings.empty() ? repl::kTargetingDefaultSelf : st->targetings[0].guid;
                req.components.push_back({srog->bootstrap().setup().guids.pawn, std::nullopt, 0.0f});
                req.actor_location = repl::quantize_vector(1, kX, kY, kZ);
                if (const auto hp = hrpc ? repl::hit_request_params(*hrpc, req) : std::nullopt) {
                    rogue.out.push_back(rogue.j.client->actor(rogue_pawn_ch, presence_ability_rpc_bunch(rogue_ability, "RequestHitVerification_Server", *hp), true));
                }
            }
            presence_idle(rig, all, now, 20);
            const auto st_on = presence_seen_stealth_updates(obs, obs_rogue_ch);
            std::snprintf(text, sizeof(text), "%u view thread(s): I5 observer sees Rogue_Stealth StealthInfo.bInStealth=true", threads);
            CHECK(st_on.size() == 1 && st_on[0] && srog->bootstrap().stealthed(), text);

            // Lower Health to 10 (< 5% MaxHP) then deal 15 lethal damage via take_damage: fragility threshold not crossed, death MUST clear stealth!
            srog->set_current_value(content::kGuidHealth, 10.0f);
            for (const PlayerHandle& h : rig.ep.players()) {
                if (h.player == srog) srog->take_damage(*h.connection, 15.0, now);
            }
            presence_idle(rig, all, now, 10);
            const auto st_dead = presence_seen_stealth_updates(obs, obs_rogue_ch);
            std::snprintf(text, sizeof(text), "%u view thread(s): I5 <5%% MaxHP lethal hit in Rogue_Stealth clears stealth on owner and observer on death tick", threads);
            CHECK(srog->dead() && !srog->bootstrap().stealthed() && st_dead.size() == 2 && !st_dead[1], text);
        }
    }
}
AOC_REGISTER_TEST(test_presence_s2_targets_ground_circles_hits_late_join_and_stealth);
