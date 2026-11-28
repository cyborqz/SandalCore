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
#include "content/content_db.h"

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
    int32_t     element = 0;
    int64_t     ability = 0;
    int64_t     instance = 0;
    uint64_t    montage = 0;
    uint64_t    instigator = 0;
    float       cast_duration = 0;
    float       play_rate = 0;
    bool        jump = false;
    float       position = 0;
    int32_t     counter = 0;
    uint16_t    mesh_yaw = 0;
    size_t      targets = 0;
    size_t      target_transforms = 0;
    std::string group;
    bool        with_exports = false;   // the chain that carried it held an export
    bool        with_record_update = false;   // the same content block carried a RepLayout update (ReplicatedRecordsToLoad)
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
                    if (const repl::Value* x = val(3)) s.targets = x->get_if<repl::ArrayValue>() ? x->get_if<repl::ArrayValue>()->elements.size() : 0;
                    if (const repl::Value* x = val(4)) s.target_transforms = x->get_if<repl::ArrayValue>() ? x->get_if<repl::ArrayValue>()->elements.size() : 0;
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
                                          std::optional<repl::Vec3d> place = std::nullopt) {
    const schema::RpcSchema* rpc = class_named("UAoCAbilityComponent").rpc("ServerTriggerAbility");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(guid));
    if (ok && instance != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(instance));
    if (ok && anim_index != 0) ok = repl::set_rpc_param(*rpc, p, "AnimationIndex", repl::Value::i64(anim_index));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{in_x, in_y}));
    if (ok && place) {
        repl::ArrayValue transforms;
        repl::ElementState tt;
        tt.values[1] = repl::Value(repl::Quat{0.0, 0.0, 0.0});
        tt.values[2] = repl::Value(*place);
        tt.values[3] = repl::Value(repl::Vec3d{1.0, 1.0, 1.0});
        transforms.elements.push_back(std::move(tt));
        ok = repl::set_rpc_param(*rpc, p, "TargetTransforms", repl::Value(std::move(transforms)));
    }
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
