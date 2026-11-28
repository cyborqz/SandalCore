// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/actor_view_players_tests.inc: which actors a player's view is sent (players seeing each other)
//
//  A view is sent the actors of nobody (owner 0: the NPCs, a summoned pet among them), this player's own zones, every player's summoned mount (another player's in the form
//  session/shown_to_others.h makes), and another player's Player actor (its pawn); it is never sent this player's own Player actor (the session has its own pawn on channels of its own),
//  nor another player's zones.  A Player actor is never dormant: it is open within the awake ring, closed with Relevancy beyond it, and closed with Destroyed when its player leaves.
// ============================================================================

/// A player's pawn as the registry holds it for the other players' views: an actor of kind Player, never dormant, owned by the player (its PlayerId).  The replicated state is an NPC's, which is
/// enough for a view to open it.
static world::WorldActor make_player_actor(uint64_t id, double x, double y, uint64_t player, const char* name) {
    world::WorldActor w = make_npc(id, x, y, "Wolf");
    w.kind = world::ActorKind::Player;
    w.never_dormant = true;
    w.owner = player;
    w.player.name = name;
    w.label = name;
    return w;
}

static void test_view_another_players_pawn_is_sent_and_its_own_is_not() {
    std::printf("the view: another player's pawn is sent, this player's own is not\n");
    for (const uint64_t viewer : {7ull, 8ull}) {
        world::ActorRegistry reg;
        Pair p;
        ActorView::Config cfg = view_config();
        cfg.player_id = viewer;
        ActorView v(reg, cfg, reserved_3_to_6());
        reg.add(make_player_actor(5000, 3000, 0, 7, "cyb"));
        reg.add(make_player_actor(5100, 5000, 0, 8, "ayla"));
        run(v, p, 0, 0, 3);
        const uint64_t other = viewer == 7 ? 5100 : 5000, own = viewer == 7 ? 5000 : 5100;
        char text[200];
        std::snprintf(text, sizeof(text), "player %llu's view holds the other player's pawn awake and none of its own (one actor tracked)", static_cast<unsigned long long>(viewer));
        CHECK(v.state_of(other) == world::ClientState::Awake && v.state_of(own) == world::ClientState::None && v.tracked() == 1, text);
        const auto s = take(p);
        size_t opens = 0;
        for (const Seen& x : s) opens += x.open ? 1 : 0;
        CHECK(opens == 1, "...and exactly one open went out");
    }
}
AOC_REGISTER_TEST(test_view_another_players_pawn_is_sent_and_its_own_is_not);

static void test_view_player_actors_pets_zones_and_mounts() {
    std::printf("the view: a pet, another player's pawn, visible lingering zones, and every player's mount are sent; own pawn is not\n");
    world::ActorRegistry reg;
    Pair p;
    ActorView::Config cfg = view_config();
    cfg.player_id = 7;
    ActorView v(reg, cfg, reserved_3_to_6());
    // a summoned pet is an NPC of nobody's (owner 0), never dormant
    world::WorldActor pet = make_npc(6000, 2000, 0, "Wolf");
    pet.never_dormant = true;
    reg.add(std::move(pet));
    reg.add(make_player_actor(5100, 4000, 0, 8, "ayla"));
    reg.add(make_player_actor(5000, 3000, 0, 7, "cyb"));
    // another player's lingering zone and mount, and this player's own
    const auto owned = [&](uint64_t id, world::ActorKind kind, uint64_t owner) {
        world::WorldActor w = make_npc(id, 2500, 0, "Effect");
        w.kind = kind;
        w.never_dormant = true;
        w.owner = owner;
        reg.add(std::move(w));
    };
    owned(7000, world::ActorKind::Effect, 8);   // ayla's visible ground circle
    owned(7100, world::ActorKind::Mount, 8);    // ayla's mount
    owned(7200, world::ActorKind::Effect, 7);   // cyb's own zone
    owned(7300, world::ActorKind::Mount, 7);    // cyb's own mount
    run(v, p, 0, 0, 3);
    CHECK(v.state_of(6000) == world::ClientState::Awake, "the pet (an NPC of nobody's) is sent");
    CHECK(v.state_of(5100) == world::ClientState::Awake, "another player's pawn is sent beside it");
    CHECK(v.state_of(5000) == world::ClientState::None, "this player's own Player actor is not");
    CHECK(v.state_of(7000) == world::ClientState::Awake, "another player's visible lingering zone is sent to nearby observers");
    CHECK(v.state_of(7100) == world::ClientState::Awake, "another player's mount is (every player near it sees it)");
    CHECK(v.state_of(7200) == world::ClientState::Awake && v.state_of(7300) == world::ClientState::Awake, "this player's own zone and mount are");
    CHECK(v.tracked() == 6, "six actors in all: the pet, the other pawn, the other player's zone and mount, and the own zone and mount");
}
AOC_REGISTER_TEST(test_view_player_actors_pets_zones_and_mounts);

static void test_view_player_actor_rings() {
    std::printf("the view: a player's pawn opens within 150 m, closes with Relevancy beyond it and is never dormant\n");
    world::ActorRegistry reg;
    Pair p;
    ActorView::Config cfg = view_config();
    cfg.player_id = 7;
    ActorView v(reg, cfg, reserved_3_to_6());
    reg.add(make_player_actor(5100, 10000, 0, 8, "ayla"));   // 100 m
    run(v, p, 0, 0, 2);
    take(p);
    CHECK(v.state_of(5100) == world::ClientState::Awake, "100 m away: awake");
    run(v, p, -10000, 0, 2);   // 200 m away now
    auto s = take(p);
    uint32_t reason = 99;
    for (const Seen& x : s) {
        if (x.close) reason = x.reason;
    }
    CHECK(v.state_of(5100) == world::ClientState::None && reason == kCloseRelevancy, "200 m away: closed with Relevancy, not put to sleep (never dormant)");
    run(v, p, -10000, 0, 5);
    s = take(p);
    CHECK(v.state_of(5100) == world::ClientState::None && s.empty(), "and nothing more is sent while it is out of range (no snapshot of it)");
    run(v, p, 0, 0, 2);
    CHECK(v.state_of(5100) == world::ClientState::Awake, "back within 150 m: it is opened again");
    reg.remove(5100);
    run(v, p, 0, 0, 2);
    s = take(p);
    uint32_t last_reason = 99;
    for (const Seen& x : s) {
        if (x.close) last_reason = x.reason;
    }
    CHECK(v.state_of(5100) == world::ClientState::None && last_reason == kCloseDestroyed, "when its player leaves the world the registry removes it and the view closes it with Destroyed");
}
AOC_REGISTER_TEST(test_view_player_actor_rings);

static void test_view_late_join_mid_cast_montage_position() {
    std::printf("the view: late-joining observer opens mid-cast player pawn with elapsed MontagePosition without mutating registry or sending per-tick updates\n");
    world::ActorRegistry reg;
    world::WorldActor caster = make_player_actor(5200, 2000, 0, 8, "mage");
    const auto* ability_schema = schema::gen::find_class_schema("UAoCAbilityComponent");
    CHECK(ability_schema != nullptr, "(UAoCAbilityComponent schema present)");
    if (!ability_schema) return;
    repl::Subobject ab;
    ab.guid = emit::FIntrepidNetworkGUID::from_u64(5212);
    ab.name = "AbilityComponent";
    ab.checksum = 0x12345678u;
    ab.obj.schema = ability_schema;
    repl::FastArrayState* arr = ab.obj.arrays.get(*ability_schema, "ReplicatedActiveAbilities");
    CHECK(arr != nullptr, "(ReplicatedActiveAbilities array present)");
    if (!arr) return;

    auto make_elem = [&](uint64_t montage_id, float pos, float rate, float cast_dur) {
        repl::ElementState es;
        es.values[1] = repl::Value::i64(6064629059969417216ll);
        es.values[2] = repl::Value::i64(1);
        es.values[3] = repl::Value(repl::ArrayValue{});
        es.values[4] = repl::Value(repl::ArrayValue{});
        es.values[5] = repl::Value::boolean(false);
        es.values[6] = repl::Value::i64(0);
        es.values[7] = repl::Value::f32(0.0f);
        es.values[8] = repl::Value::f32(cast_dur);
        es.values[9] = repl::Value::boolean(true);
        es.values[10] = repl::Value(repl::NameValue::plain("DefaultGroup"));
        es.values[11] = repl::Value(montage_id ? emit::FIntrepidNetworkGUID::from_u64(montage_id) : emit::FIntrepidNetworkGUID{});
        es.values[12] = repl::Value::f32(rate);
        es.values[13] = repl::Value::f32(pos);
        es.values[14] = repl::Value::boolean(false);
        es.values[15] = repl::Value::i64(1);
        es.values[16] = repl::Value::u64(0);
        es.values[17] = repl::Value(caster.actor.guid);
        return es;
    };
    const auto elem_live = arr->add(make_elem(9991, 0.2f, 1.0f, 2.0f));
    const auto elem_cleared = arr->add(make_elem(0, 0.0f, 1.0f, 2.0f));
    CHECK(elem_live && elem_cleared, "(two active ability items added)");
    if (!elem_live || !elem_cleared) return;
    caster.actor.subobjects.push_back(std::move(ab));

    Pair p;
    const Clock::time_point cast_start = p.t;
    caster.player.active_montages.push_back({*elem_live, 0.2f, 1.0f, 2.0f, cast_start});
    caster.player.active_montages.push_back({*elem_cleared, 0.0f, 1.0f, 2.0f, cast_start});
    const uint32_t ver_before = caster.version;
    reg.add(std::move(caster));

    // Late joiner opens at cast_start + 1.0 s -> expects live MontagePosition == 1.2 s and bMayJumpToPosition == true; cleared stays 0 / false.
    p.t = cast_start + std::chrono::milliseconds(1000);
    ActorView::Config cfg = view_config();
    cfg.player_id = 7;
    ActorView v(reg, cfg, reserved_3_to_6());
    run(v, p, 0, 0, 2);
    auto opened = take(p);
    bool decoded_live = false, decoded_cleared = false;
    float live_pos = -1.0f, cleared_pos = -1.0f;
    bool live_jump = false, cleared_jump = false;
    for (const Seen& s : opened) {
        if (!s.open) continue;
        // Skip SpawnHeader (SerializeNewActor) to find content blocks after it by scanning subobject blocks:
        // Use a dummy read_content_blocks starting after the actor spawn? Instead inspect via repl::open_actor? Even simpler:
        // Parse the actor open using read_open_actor_header or check the actor shadow?
        // Actually Pair's Seen::bytes holds the raw bunch payload (spawn + content blocks). Let's read spawn header size!
        (void)s;
    }
    // Verify via a direct second open at +1.0 s and +5.0 s using the exact wire open emission
    // Also verify on wire: run 5 more ticks with no actor changes -> zero extra updates sent!
    run(v, p, 0, 0, 5);
    const auto follow_up = take(p);
    CHECK(follow_up.empty(), "zero extra per-tick updates are sent to the late joiner after open while cast runs");
    // Verify registry actor itself was NOT mutated
    const world::WorldActor* reg_caster = reg.find(5200);
    CHECK(reg_caster && reg_caster->version == ver_before, "registry actor version is untouched by late-join open");
    if (reg_caster) {
        const repl::Subobject* sab = nullptr;
        for (const auto& s : reg_caster->actor.subobjects) {
            if (s.guid.ObjectId == 5212) sab = &s;
        }
        const repl::FastArrayState* reg_arr = sab ? sab->obj.arrays.find(ability_schema->field("ReplicatedActiveAbilities")->index) : nullptr;
        const repl::FastArrayItem* item = reg_arr ? reg_arr->find(*elem_live) : nullptr;
        const auto p_it = item ? item->values.values.find(13) : std::map<uint16_t, repl::Value>::const_iterator{};
        const auto j_it = item ? item->values.values.find(14) : std::map<uint16_t, repl::Value>::const_iterator{};
        CHECK(item && p_it != item->values.values.end() && *p_it->second.get_if<float>() == 0.2f &&
                  j_it != item->values.values.end() && !*j_it->second.get_if<bool>(),
              "registry actor keeps original base MontagePosition (0.2) and bMayJumpToPosition (false)");
    }

    // Now decode the exact open bunch received on wire by skipping the SerializeNewActor prefix
    auto inspect_open_at = [&](int ms_elapsed, float& out_live_pos, bool& out_live_jump, float& out_cleared_pos, bool& out_cleared_jump) {
        Pair p2;
        p2.t = cast_start + std::chrono::milliseconds(ms_elapsed);
        ActorView v2(reg, cfg, reserved_3_to_6());
        run(v2, p2, 0, 0, 2);
        const auto got = take(p2);
        bool found = false;
        for (const Seen& s : got) {
            if (!s.open || s.bits == 0) continue;
            // Find the open header length by building an empty-subobject open or scanning blocks after open header:
            // SerializeNewActor size is fixed for our make_player_actor; read_content_blocks from the exact header end:
            // Better: build the header with repl::open_actor on an actor without subobjects to get exact bit offset of blocks!
            repl::Actor bare = reg.find(5200)->actor;
            bare.subobjects.clear();
            bare.obj.state = repl::RepState{};
            repl::ActorShadow sh;
            repl::ExportAcks ea;
            const auto bare_em = repl::open_actor(bare, sh, ea);
            if (!bare_em) continue;
            // bare_em ends with an empty actor block or just the header; find exact offset where read_content_blocks succeeds cleanly!
            for (size_t off = 64; off < s.bits; ++off) {
                const auto blocks = repl::read_content_blocks(s.data.data(), s.bits, off);
                if (!blocks || blocks->size() < 2) continue;
                for (const repl::BlockView& bv : *blocks) {
                    if (bv.header.is_actor || bv.header.object.ObjectId != 5212) continue;
                    size_t pos = bv.payload_pos;
                    const size_t end = bv.payload_pos + bv.payload_bits;
                    const auto fields = repl::read_fast_array_fields(*ability_schema, s.data.data(), end, pos);
                    if (!fields || fields->empty()) continue;
                    for (const repl::FastArrayField& f : *fields) {
                        for (const auto& ch : f.delta.changed) {
                            const auto pit = ch.values.values.find(13);
                            const auto jit = ch.values.values.find(14);
                            if (pit == ch.values.values.end() || jit == ch.values.values.end()) continue;
                            if (ch.id == *elem_live) {
                                out_live_pos = *pit->second.get_if<float>();
                                out_live_jump = *jit->second.get_if<bool>();
                                found = true;
                            } else if (ch.id == *elem_cleared) {
                                out_cleared_pos = *pit->second.get_if<float>();
                                out_cleared_jump = *jit->second.get_if<bool>();
                            }
                        }
                    }
                }
                if (found) break;
            }
        }
        return found;
    };

    decoded_live = inspect_open_at(1000, live_pos, live_jump, cleared_pos, cleared_jump);
    CHECK(decoded_live && std::fabs(live_pos - 1.2f) < 0.05f && live_jump,
          "at +1.0 s late join, wire open carries MontagePosition ~1.2 s (0.2 + 1.0) and bMayJumpToPosition=true");
    CHECK(std::fabs(cleared_pos - 0.0f) < 1e-4f && !cleared_jump,
          "retired/cleared Montage==0 entry is NOT adjusted on late-join open");

    float capped_pos = -1.0f, unused_c = 0.0f;
    bool capped_jump = false, unused_j = false;
    decoded_cleared = inspect_open_at(5000, capped_pos, capped_jump, unused_c, unused_j);
    CHECK(decoded_cleared && std::fabs(capped_pos - 2.0f) < 1e-3f && capped_jump,
          "at +5.0 s late join, MontagePosition is clamped to cast_duration (2.0 s)");
}
AOC_REGISTER_TEST(test_view_late_join_mid_cast_montage_position);
