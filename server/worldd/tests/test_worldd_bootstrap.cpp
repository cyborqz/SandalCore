// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  server/worldd/tests/test_worldd_bootstrap.cpp
//
//  worldd's native bootstrap (server/worldd/bootstrap, plan A5): the sequence of
//  one joining player built from a PlayerSetup, against what the original
//  server sent (libs/aocnet/tests/capture_blocks.h, capture_aoc_codecs.h and
//  tests/capture_bootstrap.h, all cut from fixtures/replay_data.bin by
//  tools/capture/gen_all.py) and decoded with libaocnet's readers.
//
//  Golden: with the captured character's setup (captured_character_setup(): the
//  values the original sent for its character, RandomChar, and the capture's
//  GUIDs) the builder's chains equal the captured bits:
//    PlayerController open   pkt#22  exports (3545 bits) and content (1314)     bit for bit
//    ClientSetHUD            pkt#22  its export (873) and block (173)           bit for bit
//    pkt#23's six RPCs       the 3550-bit bunch whole; the 263-bit one but the clock (see below)
//    GameState               pkt#28  the export bunch (3473 bits), SerializeNewActor and the
//                            RepLayout block (Tier 2: all 33 handles, 7324 bits). EXCLUDED: the
//                            five fast arrays (estates, nodes, quests: world state)
//    load tracker 1011...1   pkt#72  its block; EXCLUDED: the quest and FTUE subobjects
//    pawn open               pkt#78  exports (6321) and content (29350)         bit for bit
//    storage payloads        pkt#82, #93, #97 (+ #597, #607 on the PC): the three empty ones
//                            bit for bit; the Equipment payload holds 13 items in the capture
//                            and is checked for its size
//    ClientRestart ...       pkt#97  the 268-bit bunch                           bit for bit
//    PC after possession     pkt#103 the actor block (1552 bits); EXCLUDED: XPTracker and the
//                            quest cache
//    pawn second state       pkt#107 exports (4209) and content (78235)         bit for bit
//    PlayerState open        pkt#434 exports (1177) and content (1453)          bit for bit
//    phase-in, combat echo   pkt#2523 (194 bits), pkt#620 (281 bits), unreliable in the original
//    move acknowledgements   pkt#1900, #1913, #1927 (68 bits)
//  The one value that is not the capture's: ClientSetTime. Its synchronized time follows from the world time by a
//  constant read off the capture that holds to about 0.06 s, and its game time is the world clock's
//  (world/world_clock.h), so the test checks its structure and that it is within 0.5 s of the captured values, not its bits.
//  The world clock has its own tests at the end (the rule of 6 game seconds per real second by day and 9 by night, against pairs of
//  pushes measured in the original game; the whole set of them when AOC_CLOCK_SAMPLES names the file that holds it).
//
//  Offline harness: the whole join_sequence() in each GameState mode is decoded with read_content_blocks,
//  read_rep_block, read_fast_array_fields and read_rpc_fields: every block reads to its last bit, the classes
//  and their order are the spec's, key values are right, and every chain fits Connection's limits.
// ============================================================================
#include "bootstrap/bootstrap.h"
#include "bootstrap/captured_gamestate.h"
#include "bootstrap/captured_level_list.h"
#include "bootstrap/captured_replies.h"
#include "bootstrap/captured_setup.h"
#include "capture_aoc_codecs.h"
#include "capture_bootstrap.h"
#include "capture_lingering.h"
#include "net/connection.h"
#include "protocol/repl/replicator.h"
#include "protocol/schema/generated/index.h"
#include "protocol/server_guid_allocator.h"
#include "protocol/wire/packet_reader.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <initializer_list>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace bs = aoc::worldd::bootstrap;
namespace wc = aoc::worldd::world;
using namespace aoc::protocol;
using namespace aoc::protocol::repl;
using emit::BunchWriter;
using emit::FIntrepidNetworkGUID;
namespace schema = aoc::protocol::schema;
namespace gen = aoc::protocol::schema::gen;
namespace captured = aoc::worldd::bootstrap::captured;
using bs::PlayerBootstrap;
using bs::Role;
using bs::Send;
using bs::StorageKind;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

// ---- comparing with the capture ------------------------------------------------------------------------------------------------
// [Cyb ~ C O A]

struct Ref {
    const char* name;
    size_t      bits;
    const char* hex;
};

template <class B>
static Ref ref(const B& b) { return {b.name, b.bits, b.hex}; }

static bool same_as(const BunchWriter& w, const Ref& b) {
    const auto want = capture_blocks::bytes_of(b.hex);
    size_t diff = 0;
    if (w.bit_pos() != b.bits) {
        std::printf("    wrote %zu bits, expected %zu (%s)", w.bit_pos(), b.bits, b.name);
        const size_t n = w.bit_pos() < b.bits ? w.bit_pos() : b.bits;
        if (!capture_blocks::same_bit_range(w.data(), want.data(), n, &diff)) std::printf("; first differing bit %zu", diff);
        std::printf("\n");
        return false;
    }
    if (!capture_blocks::same_bit_range(w.data(), want.data(), b.bits, &diff)) {
        std::printf("    first differing bit %zu (%s)\n", diff, b.name);
        return false;
    }
    return true;
}

/// The first `n` bits of `w` and of `b` are equal.
static bool same_prefix(const BunchWriter& w, const Ref& b, size_t n) {
    if (w.bit_pos() < n || b.bits < n) {
        std::printf("    %zu / %zu bits, wanted a prefix of %zu (%s)\n", w.bit_pos(), b.bits, n, b.name);
        return false;
    }
    const auto want = capture_blocks::bytes_of(b.hex);
    size_t diff = 0;
    if (!capture_blocks::same_bit_range(w.data(), want.data(), n, &diff)) {
        std::printf("    first differing bit %zu (%s)\n", diff, b.name);
        return false;
    }
    return true;
}

/// `s` carries exactly these export bunches and this payload.
static bool emitted_as(const std::optional<Send>& s, std::initializer_list<Ref> exports, const Ref& content) {
    if (!s || s->emission.exports.size() != exports.size()) {
        std::printf("    %zu export bunches, expected %zu\n", s ? s->emission.exports.size() : 0, exports.size());
        return false;
    }
    size_t i = 0;
    for (const Ref& x : exports) {
        if (!same_as(s->emission.exports[i++], x)) return false;
    }
    return same_as(s->emission.payload, content);
}

static BunchWriter joined(std::initializer_list<Ref> parts) {
    BunchWriter w;
    for (const Ref& b : parts) {
        const auto bytes = capture_blocks::bytes_of(b.hex);
        w.write_bit_range(bytes.data(), 0, b.bits);
    }
    return w;
}

static FIntrepidNetworkGUID guid(uint64_t id, uint32_t server = 0, uint32_t rnd = 0) {
    FIntrepidNetworkGUID g;
    g.ObjectId = id;
    g.ServerId = server;
    g.Randomizer = rnd;
    return g;
}

static bs::PlayerSetup captured_setup() {
    auto s = bs::captured_character_setup();
    if (!s) {
        std::printf("  [FAIL] the captured character does not build\n");
        std::exit(2);
    }
    return std::move(*s);
}

/// A bootstrap of the captured character; every step fresh, with no export acknowledged.
static PlayerBootstrap captured_bootstrap(bs::GameStateMode mode = bs::GameStateMode::Tier2) {
    PlayerBootstrap pb(captured_setup(), mode);
    if (!pb.ok()) {
        std::printf("  [FAIL] the captured character's bootstrap does not build: %s\n", pb.error().c_str());
        std::exit(2);
    }
    return pb;
}

// ---- the golden chains ---------------------------------------------------------------------------------------------------------

static void test_player_controller() {
    std::printf("PlayerController open and its RPCs (pkt#22, #23)\n");
    PlayerBootstrap pb = captured_bootstrap();
    const auto open = pb.player_controller_open();
    CHECK(open && open->role == Role::PlayerController && open->opens_channel && open->reliable(), "the open is the PlayerController's first chain, reliable");
    CHECK(emitted_as(open, {ref(capture_blocks::kPcOpenExports0)}, ref(capture_blocks::kPcOpenContent)),
          "pkt#22: the 3545-bit export bunch and the 1314-bit payload (7 properties, GlobalGMCommands) match bit for bit");
    CHECK(open && open->emission.exported.size() == 7 && open->emission.exported_by_bunch.size() == 1, "7 GUIDs exported with their path, in one bunch");

    const auto hud = pb.hud();
    CHECK(hud && hud->role == Role::PlayerController && !hud->opens_channel &&
              emitted_as(hud, {ref(capture_blocks::kRpcClientSetHUDExports)}, ref(capture_blocks::kRpcClientSetHUD)),
          "pkt#22: ClientSetHUD, the 873-bit class export and the 173-bit block, bit for bit");

    const auto first = pb.voice_and_level_list();
    const BunchWriter want958 = joined({ref(capture_blocks::kRpcClientVoiceHandshakeComplete), ref(capture_blocks::kRpcClientEnableNetworkVoice),
                                        ref(capture_blocks::kRpcClientUpdateMultipleLevelsStreamingStatusCompressed)});
    CHECK(first && first->emission.exports.empty() && first->reliable() && first->emission.payload.bit_pos() == 3550 &&
              capture_blocks::same_bit_range(first->emission.payload.data(), want958.data(), 3550, nullptr),
          "pkt#23 chSeq 958: voice handshake, voice off and the captured 429-byte level list, 3550 bits, bit for bit");

    const auto second = pb.flush_bandwidth_and_time();
    const BunchWriter want959 = joined({ref(capture_blocks::kRpcClientFlushLevelStreaming), ref(capture_blocks::kRpcClientCapBandwidth),
                                        ref(capture_blocks::kRpcClientSetTime)});
    CHECK(second && second->emission.payload.bit_pos() == 263 &&
              capture_blocks::same_bit_range(second->emission.payload.data(), want959.data(), 89, nullptr),
          "pkt#23 chSeq 959: 263 bits; ClientFlushLevelStreaming and ClientCapBandwidth(200000) equal the capture's 89 bits");
    // ClientSetTime: the values within the formula's accuracy of the captured ones
    if (second) {
        const schema::ClassSchema& cls = *pb.player_controller().obj.schema;
        const auto blocks = read_content_blocks(second->emission.payload.data(), 263, 0);
        size_t p = blocks && blocks->size() == 3 ? (*blocks)[2].payload_pos : 0;
        const auto calls = p ? read_rpc_fields(cls, second->emission.payload.data(), p + (*blocks)[2].payload_bits, p) : std::nullopt;
        const RpcCall* set_time = calls && calls->size() == 1 ? &(*calls)[0] : nullptr;
        const double* g = set_time && set_time->decoded ? set_time->params.values.at(1).get_if<double>() : nullptr;
        const double* y = set_time && set_time->decoded ? set_time->params.values.at(2).get_if<double>() : nullptr;
        CHECK(g && y && std::string(set_time->rpc->name) == "ClientSetTime" && std::fabs(*g - 174944068.06996086) < 0.5 &&
                  std::fabs(*y - 15061647.01444424) < 0.5,
              "ClientSetTime from the world time: NewGameTime and NewSynchronizedTime within 0.5 s of pkt#23's (the formula's accuracy)");
    }
    const bs::ClientTimes t = bs::client_times(1593462.375, captured_setup().clock);
    CHECK(std::fabs(t.synchronized_time - (1593462.375 + 13468184.6)) < 1e-6 && std::fabs(t.game_time - 174944068.06996086) < 1e-6,
          "client_times: synchronized = world + 13468184.6, game = the world clock's (the captured login's time at its world time)");
}

static void test_game_state() {
    std::printf("GameState open (pkt#28)\n");
    // The original's world time at the open (80 ms after the PlayerController's).
    bs::PlayerSetup setup = captured_setup();
    setup.world_time = std::bit_cast<double>(captured::kGameStateWorldTimeBits);
    PlayerBootstrap pb(setup, bs::GameStateMode::Tier2);
    CHECK(pb.ok(), "the Tier 2 GameState builds");
    const auto open = pb.game_state_open();
    CHECK(open && open->role == Role::GameState && open->opens_channel && open->reliable(), "the open is the GameState's first chain, reliable");
    CHECK(open && open->emission.exports.size() == 1 && same_as(open->emission.exports[0], ref(captured::kGameStateOpenExports)),
          "the export bunch (the CDO, the level, AoCGameModeBaseBP_C) equals the original's 3473 bits");
    CHECK(open && open->emission.exported.size() == 7, "7 GUIDs exported with their path");
    if (!open) return;
    // SerializeNewActor is 3 GUIDs and 4 absent bits; then the actor's block: the RepLayout part up to the fast arrays
    const auto ours = read_content_blocks(open->emission.payload.data(), open->emission.payload.bit_pos(), 388);
    const auto bytes = captured::bytes_of(captured::kGameStateOpenContent);
    const auto theirs = read_content_blocks(bytes.data(), captured::kGameStateOpenContent.bits, 388);
    CHECK(ours && theirs && ours->size() == 1 && theirs->size() == 1 && (*ours)[0].header.is_actor && (*theirs)[0].header.is_actor,
          "SerializeNewActor is 388 bits and one actor block follows, in both");
    CHECK(capture_blocks::same_bit_range(open->emission.payload.data(), bytes.data(), 388, nullptr),
          "SerializeNewActor (the GameState GUID, the archetype, the level, nothing else) equals the original's");
    CHECK(ours && (*ours)[0].payload_bits == captured::kGameStateRepLayoutBits, "Tier 2's block is the whole RepLayout part: 7324 bits");
    if (ours && theirs) {
        // compare the two RepLayout blocks bit by bit, each from its own payload start
        BunchWriter a, b;
        a.write_bit_range(open->emission.payload.data(), (*ours)[0].payload_pos, captured::kGameStateRepLayoutBits);
        b.write_bit_range(bytes.data(), (*theirs)[0].payload_pos, captured::kGameStateRepLayoutBits);
        CHECK(a.bit_pos() == b.bit_pos() && capture_blocks::same_bit_range(a.data(), b.data(), a.bit_pos(), nullptr),
              "the RepLayout block (33 handles: the 6 of Tier 1, GameTimeScalar, the 25 CombatSettings values, ServiceConnectionFlags) equals the original's, bit for bit");
        CHECK((*theirs)[0].payload_bits > (*ours)[0].payload_bits, "excluded: the original's actor block goes on with five fast arrays (123,427 bits in all)");
    }
}
// C.O.A captures, C_Y_B code

static void test_load_tracker_and_pawn_open() {
    std::printf("CharacterLoadTracker 1011...1 (pkt#72), the pawn's open (pkt#78) and its storage payloads\n");
    PlayerBootstrap pb = captured_bootstrap();
    pb.player_controller_open();   // the update is what changed since the open
    const auto tracker = pb.load_tracker_before_possession();
    CHECK(tracker && tracker->role == Role::PlayerController && tracker->emission.exports.empty() &&
              same_as(tracker->emission.payload, ref(capture_bootstrap::kPcTrackerBlock)),
          "pkt#72: the PlayerController's block with CharacterLoadTracker 1011...1 (841 bits) equals the original's; excluded: the quest and FTUE subobjects after it");

    const auto open = pb.pawn_open();
    CHECK(open && open->role == Role::Pawn && open->opens_channel, "the pawn's open is the pawn channel's first chain");
    CHECK(emitted_as(open, {ref(capture_blocks::kPawnOpenExports0)}, ref(capture_blocks::kPawnOpenContent)),
          "pkt#78: the 6321-bit export bunch (8 components) and the 29350-bit payload (the actor, 8 components, the 26,861-bit customization) match bit for bit");

    auto payload = [&](StorageKind k, Role r) { return pb.storage_payload(k, r); };
    // the parameters' bits: 692 header bits + one 178-bit slot per MaximumItems + 145 trailing bits (transcript section 1.3)
    auto param_bits = [&](const std::optional<Send>& s) -> size_t {
        if (!s) return 0;
        const auto blocks = read_content_blocks(s->emission.payload.data(), s->emission.payload.bit_pos(), 0);
        if (!blocks || blocks->size() != 1) return 0;
        size_t pos = (*blocks)[0].payload_pos;
        const auto h = read_field_header(*pb.pawn().obj.schema, s->emission.payload.data(), pos + (*blocks)[0].payload_bits, pos);
        return h ? h->payload_bits : 0;
    };
    const auto backpack = payload(StorageKind::Backpack, Role::Pawn);
    CHECK(param_bits(backpack) == 692 + 70 * 178 + 145 && param_bits(payload(StorageKind::Equipment, Role::Pawn)) == 692 + 83 * 178 + 145,
          "the parameters of an empty storage are 692 + slots x 178 + 145 bits (13297 for the Backpack's 70 slots)");
    CHECK(emitted_as(backpack, {ref(capture_bootstrap::kPawnBackpackPayloadExports0)}, ref(capture_bootstrap::kPawnBackpackPayloadContent)),
          "pkt#82: the empty Backpack payload (692 + 70 x 178 + 145 bits) and the component's export equal the original's");
    const auto equipment = payload(StorageKind::Equipment, Role::Pawn);
    // the capture's Equipment holds 13 items: the empty one is checked for its size alone
    CHECK(equipment && equipment->emission.exports.size() == 1 && equipment->emission.payload.bit_pos() == 18 + 23 + 692 + 83 * 178 + 145,
          "pkt#89: the empty Equipment payload (83 slots) is 692 + 83 x 178 + 145 bits in an 18-bit block header and a 23-bit field header (the original's holds 13 items: excluded)");
    const auto quest = payload(StorageKind::QuestStorage, Role::Pawn);
    CHECK(emitted_as(quest, {ref(capture_bootstrap::kPawnQuestPayloadExports0)}, ref(capture_bootstrap::kPawnQuestPayloadContent)),
          "pkt#93: the empty QuestStorage payload (100 slots) equals the original's");
    const auto resource = payload(StorageKind::Resource0, Role::Pawn);
    CHECK(emitted_as(resource, {}, ref(capture_bootstrap::kPawnResourcePayloadContent)),
          "pkt#97: the empty resource storage payload (24 slots, Dimension 6 x 4, no export) equals the original's");

    // the same payloads on the PlayerController, the replies to ServerRequestClientLoad
    const auto pc_backpack = payload(StorageKind::Backpack, Role::PlayerController);
    CHECK(pc_backpack && pc_backpack->role == Role::PlayerController &&
              emitted_as(pc_backpack, {ref(capture_bootstrap::kPcBackpackPayloadExports0)}, ref(capture_bootstrap::kPcBackpackPayloadContent)),
          "pkt#597: the Backpack payload on the PlayerController equals the original's");
    const auto pc_resource = payload(StorageKind::Resource0, Role::PlayerController);
    CHECK(emitted_as(pc_resource, {}, ref(capture_bootstrap::kPcResourcePayloadContent)), "pkt#607: the resource payload on the PlayerController equals the original's");
    const auto reply = payload(StorageKind::Resource0, Role::Pawn);
    CHECK(emitted_as(reply, {}, ref(capture_bootstrap::kPawnResourceReplyContent)), "pkt#773: the reply to ServerRequestStorageData equals the original's");
    CHECK(!pb.storage_payload(StorageKind::Backpack, Role::PlayerState) && !pb.storage_payload(StorageKind::Backpack, Role::GameState),
          "a storage payload goes to the pawn or the PlayerController only");

    // once the component's export is acknowledged only the block goes
    pb.mark_exported(backpack->emission.exported_by_bunch[0]);
    const auto quiet = payload(StorageKind::Backpack, Role::Pawn);
    CHECK(quiet && quiet->emission.exports.empty() && quiet->emission.payload.bit_pos() == capture_bootstrap::kPawnBackpackPayloadContent.bits,
          "with the export acknowledged the payload has no export bunch");
}

static void test_possession() {
    std::printf("possession: ClientRestart (pkt#97), the PlayerController (pkt#103), the pawn's second state (pkt#107)\n");
    PlayerBootstrap pb = captured_bootstrap();
    pb.player_controller_open();
    pb.load_tracker_before_possession();
    pb.pawn_open();
    const auto restart = pb.restart_camera_rotation();
    CHECK(restart && restart->emission.exports.empty() && restart->emission.payload.bit_pos() == 268 &&
              same_as(restart->emission.payload, ref(capture_bootstrap::kPcRestartContent)),
          "pkt#97: ClientRestart(pawn), ClientSetCameraMode(EName 204) and ClientSetRotation((0, 16550, 0), true): 268 bits, bit for bit");
    CHECK(restart && same_prefix(restart->emission.payload, ref(capture_blocks::kRpcClientRestart), 173), "ClientRestart's block is the captured 173 bits");

    const auto update = pb.possession_update();
    CHECK(update && update->role == Role::PlayerController && update->emission.exports.size() == 1 && update->emission.exported.size() == 1 &&
              update->emission.exported[0].ObjectId == 10341558,
          "pkt#103: the update exports CollisionCylinder (the component the PlayerController attaches to) and nothing else");
    CHECK(update && same_as(update->emission.payload, ref(capture_bootstrap::kPcPossessionBlock)),
          "pkt#103: the actor block (Pawn, ControllersOriginalPawn, Name, AttachmentReplication, CharacterLoadTracker 0111...1; 1552 bits) equals the original's; excluded: XPTracker and the quest cache");
    CHECK(!pb.possession_update(), "a second update has nothing to send");

    const auto second = pb.pawn_second_state();
    CHECK(emitted_as(second, {ref(capture_blocks::kPawnPossessedExports0)}, ref(capture_blocks::kPawnPossessedContent)),
          "pkt#107: the 4209-bit export bunch (8 entries) and the 78235-bit payload (RemoteRole 2, Instigator, PlayerState, Controller, bHidden 1, Alignment, "
          "BaseCharacterInfo, Ability, Stats with 442 stats, OwnerInfo, appearance ids, the dynamic resource storage) match bit for bit");
    CHECK(second && second->emission.exported.size() == 9, "nine GUIDs exported with their path: seven components, the resource storage class and its package");
    CHECK(!pb.pawn_second_state(), "the second state is sent once");
}

static void test_player_state() {
    std::printf("PlayerState open (pkt#434)\n");
    PlayerBootstrap pb = captured_bootstrap();
    pb.export_acks().mark(guid(16442478405498561049ull));   // PersistentLevel: exported by the opens before, acknowledged by pkt#434
    const auto open = pb.player_state_open();
    CHECK(open && open->role == Role::PlayerState && open->opens_channel &&
              emitted_as(open, {ref(capture_blocks::kPlayerStateOpenExports0)}, ref(capture_blocks::kPlayerStateOpenContent)),
          "pkt#434: the archetype's export (1177 bits) and the 1453-bit payload (PlayerId 1874, the login's name and unique id) match bit for bit");

    // the name is cut to 20 characters; the unique id is whole
    bs::PlayerSetup s = captured_setup();
    s.login.name_option = "SHORT";
    s.login.unique_id = "SHORT-ID";
    PlayerBootstrap other(s, bs::GameStateMode::Tier1);
    const Value* name = other.player_state().obj.state.get(*other.player_state().obj.schema, "PlayerNamePrivate");
    CHECK(name && *name == Value::str("SHORT"), "a name shorter than 20 characters is whole");
    s.login.name_option = std::string(19, 'a') + "\xC3\xA9" + "bcd";   // 20 characters, the 20th two bytes
    PlayerBootstrap utf(s, bs::GameStateMode::Tier1);
    const Value* cut = utf.player_state().obj.state.get(*utf.player_state().obj.schema, "PlayerNamePrivate");
    CHECK(cut && *cut == Value::str(std::string(19, 'a') + "\xC3\xA9"), "the name is cut at 20 characters, never inside a UTF-8 sequence");
}

static void test_replies() {
    std::printf("the replies: phase-in, combat settings, group and action bar, move acknowledgements\n");
    PlayerBootstrap pb = captured_bootstrap();
    CHECK(!pb.phase_in(), "no phase-in before the pawn's second state");
    pb.player_controller_open();   // later updates are what changed since the open
    pb.pawn_open();
    pb.pawn_second_state();
    pb.mark_exported(std::vector<FIntrepidNetworkGUID>{guid(10341540, 60, 1860730596u), guid(10341538, 60, 1860730596u)});   // BaseCharacterInfo acknowledged
    const auto phase = pb.phase_in();
    CHECK(phase && phase->role == Role::Pawn && !phase->opens_channel && phase->emission.exports.empty() &&
              same_as(phase->emission.payload, ref(capture_bootstrap::kPhaseIn)),
          "pkt#2523: bHidden 0 and BaseCharacterInfo bIsPhasedOut 0 / bClientIsReadyToPhaseIn 1: the original's 194 bits");
    CHECK(phase && phase->reliable(), "sent reliable (the original's was unreliable): a lost update could not be recovered from the shadow");
    CHECK(!pb.phase_in(), "nothing changed: no second phase-in");
// C.O.A and C Y B

    // the nine settings pkt#620 carries, as the client's request would give them
    std::vector<bs::PropertyValue> values = {
        {"CharacterInGameSettings.CombatSettings.Targeting.TabTarget.MayHarmAngle", Value::f32(140)},
        {"CharacterInGameSettings.CombatSettings.Targeting.TabTarget.ProximityRadius", Value::f32(400)},
        {"CharacterInGameSettings.CombatSettings.Targeting.TabTarget.MaxDistance", Value::f32(3500)},
        {"CharacterInGameSettings.CombatSettings.Targeting.TabTarget.ForwardOffset", Value::f32(0)},
        {"CharacterInGameSettings.CombatSettings.Targeting.TabTarget.TabTargetMethod", Value::u64(3)},
        {"CharacterInGameSettings.CombatSettings.Targeting.bEnableHoverCasting", Value::boolean(false)},
        {"CharacterInGameSettings.CombatSettings.Targeting.SoftLock.VisualsMask", Value::u64(3)},
        {"CharacterInGameSettings.CombatSettings.Input.BufferDuration", Value::f32(0.5f)},
        {"CharacterInGameSettings.CombatSettings.Rendering.PartyVFX", Value::u64(1)},
    };
    const auto echo = pb.combat_settings_echo(values);
    CHECK(echo && echo->role == Role::PlayerController && echo->emission.exports.empty() && same_as(echo->emission.payload, ref(capture_bootstrap::kCombatEcho)),
          "pkt#620: the nine CombatSettings values: the original's 281 bits");
    CHECK(!pb.combat_settings_echo(values), "the same values again: nothing to send (the original resent them at pkt#774; its shadow is the replicator's)");
    std::vector<bs::PropertyValue> bad = {{"NoSuchProperty", Value::f32(1)}};
    CHECK(!pb.combat_settings_echo(bad), "a path the PlayerController does not have is refused");

    // the group and the action bar are the original's blocks
    const auto group = pb.empty_group();
    const auto bar = pb.default_action_bar();
    auto rpc_name = [&](const std::optional<Send>& s) -> std::string {
        if (!s) return "";
        const auto blocks = read_content_blocks(s->emission.payload.data(), s->emission.payload.bit_pos(), 0);
        if (!blocks || blocks->size() != 1) return "";
        size_t pos = (*blocks)[0].payload_pos;
        const auto calls = read_rpc_fields(*pb.player_controller().obj.schema, s->emission.payload.data(), pos + (*blocks)[0].payload_bits, pos);
        return calls && calls->size() == 1 ? (*calls)[0].rpc->name : "";
    };
    CHECK(group && group->emission.payload.bit_pos() == 527 && rpc_name(group) == "ClientUpdateGroup", "ClientUpdateGroup: the empty group, 527 bits (pkt#606)");
    CHECK(bar && bar->emission.payload.bit_pos() == 2537 && rpc_name(bar) == "ClientReceiveActionbarSlotPayload", "ClientReceiveActionbarSlotPayload: the default action bar, 2537 bits (pkt#77)");

    // a small payload, as the retail server sends one (contract A15: the Fishing bar's entries are sent the same way): one slot of bank 18 for the mount's dash (a recorded capture, packet 19062).
    // The second parameter is bAutoGranted: false in this payload and in the login's, and false in the original server's call that fills the Fishing bar at a bite; this server's pet bar payload sets it.
    {
        repl::ActionbarPayload one;
        repl::ActionbarSlot dash;
        dash.bank_index = repl::ActionbarBank::Vehicle;
        dash.slot_index = 1;
        dash.use.use_type = repl::ActionbarUseType::Ability;
        dash.use.instigator = repl::ActionbarInstigator::Mount;
        dash.use.ability_id = 6064631555335526877ll;
        one.slots.push_back(dash);
        const auto sent = pb.action_bar(one);
        const Ref retail_one{"the retail payload of one bank-18 slot (packet 19062)", 557,
                             "de205433803000400200002000000020d49d61d648649e4205000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000"};
        CHECK(sent && same_as(sent->emission.payload, retail_one), "ClientReceiveActionbarSlotPayload with one slot (bank 18, slot 1, an Ability of the Mount, bAutoGranted false): retail's 557 bits, bit for bit");
        // the login's payload as retail sent it (packet 77: 2537 bits): its bAutoGranted is false, as ours sends it
        const auto login = capture_blocks::bytes_of(captured::kActionBarBlock.hex);
        const auto views = read_content_blocks(login.data(), captured::kActionBarBlock.bits, 0);
        std::optional<repl::ActionbarPayload> login_payload;
        for (const BlockView& v : views ? *views : std::vector<BlockView>{}) {
            size_t pos = v.payload_pos;
            const auto calls = read_rpc_fields(*pb.player_controller().obj.schema, login.data(), pos + v.payload_bits, pos);
            for (const repl::RpcCall& c : calls ? *calls : std::vector<repl::RpcCall>{}) {
                if (const auto parsed = repl::parse_actionbar_payload(c)) login_payload = *parsed;
            }
        }
        CHECK(login_payload && !login_payload->auto_granted && login_payload->slots.size() == 5, "the login's payload of the capture (packet 77) reads: the five default slots and bAutoGranted false");
    }

    // ClientMoveResponsePacked, the acknowledgement of a good move: the original's three first
    for (const Ref& r : {ref(capture_bootstrap::kMoveResponse1), ref(capture_bootstrap::kMoveResponse2), ref(capture_bootstrap::kMoveResponse3)}) {
        const auto bytes = capture_blocks::bytes_of(r.hex);
        wire::PacketReader rd(bytes.data(), bytes.size(), r.bits);
        rd.read_bits(36);   // block header (2 + 8), field header (8 + 8), the 10-bit prefix is the next 10: 36 bits in all, 26 + 10
        const uint32_t bits = static_cast<uint32_t>(rd.read_bits(32));
        const auto ack = pb.good_move_ack(std::bit_cast<float>(bits));
        CHECK(ack && ack->role == Role::Pawn && !ack->reliable() && ack->emission.exports.empty() && same_as(ack->emission.payload, r),
              (std::string("the acknowledgement of a good move equals the original's 68 bits (") + r.name + ")").c_str());
    }
}

// ---- the decoder ---------------------------------------------------------------------------------------------------------------

static CodecOptions stat_options() {
    CodecOptions o;
    o.stat_int32_extended = [](int64_t record) {
        const uint32_t hi = static_cast<uint32_t>(static_cast<uint64_t>(record) >> 32);
        return hi == 0x5429e8c0u || hi == 0x5429e8c4u;
    };
    return o;
}

struct Block {
    bool                       is_actor = true;
    bool                       has_rep = false;
    bool                       dynamic = false;
    FIntrepidNetworkGUID       object;
    std::string                name;          // the component's name, "" for the actor
    std::optional<RepState>    rep;
    std::vector<FastArrayField> fast;
    std::vector<RpcCall>       rpcs;
    size_t                     payload_bits = 0;
    bool                       read_to_end = false;
    std::vector<std::pair<uint32_t, size_t>> raw_fields;   // a field loop the readers do not model: (field, bits)
};

struct Decoded {
    bool                 ok = false;
    FIntrepidNetworkGUID actor;
    std::vector<Block>   blocks;
    size_t               new_actor_bits = 0;
    std::optional<QuantVec> location;
    std::optional<Rot>   rotation;
};

static const schema::ClassSchema* class_of_role(Role r) {
    switch (r) {
        case Role::PlayerController: return gen::find_class_schema("AoCPlayerControllerBP_C");
        case Role::GameState: return gen::find_class_schema("AoCGameStateBP_C");
        case Role::Pawn: return gen::find_class_schema("PlayerPawn_C");
        case Role::PlayerState: return gen::find_class_schema("AoCPlayerStateBP_C");
    }
    return nullptr;
}

/// UPackageMapClient::SerializeNewActor (replicator.cpp write_new_actor, tools/decode_actor_open.py read_new_actor) and a
/// PlayerController's two extra fields.
static bool read_new_actor(const BunchWriter& w, bool player_controller, Decoded& d) {
    wire::PacketReader r(w.data(), w.byte_size(), w.bit_pos());
    auto read_guid = [&] {
        FIntrepidNetworkGUID g;
        const uint64_t lo = r.read_uint32(), hi = r.read_uint32();
        g.ObjectId = lo | (hi << 32);
        g.ServerId = r.read_uint32();
        g.Randomizer = r.read_uint32();
        return g;
    };
    d.actor = read_guid();
    read_guid();   // the archetype
    read_guid();   // the level
    auto vector = [&](std::optional<QuantVec>* out) {
        if (!r.read_bit()) return true;
        if (!r.read_bit()) return false;   // every captured open quantizes
        const auto v = read_quantized_vector(r);
        if (!v) return false;
        if (out) *out = *v;
        return true;
    };
    if (!vector(&d.location)) return false;
    if (r.read_bit()) {
        const auto rot = read_struct("FRotator", r);
        const Rot* p = rot ? rot->get_if<Rot>() : nullptr;
        if (!p) return false;
        d.rotation = *p;
    }
    if (!vector(nullptr) || !vector(nullptr)) return false;
    if (player_controller) {
        r.read_uint8();
        r.read_uint32();
    }
    if (r.overflowed()) return false;
    d.new_actor_bits = r.pos();
    return true;
}

static const schema::ClassSchema* subobject_class(const PlayerBootstrap& pb, const FIntrepidNetworkGUID& g, std::string* name, bool* dynamic) {
    for (const Actor* a : {&pb.pawn(), &pb.player_controller()}) {
        if (const Subobject* s = a->find(g)) {
            *dynamic = s->dynamic_class.has_value();
            *name = s->dynamic_class ? s->dynamic_class->front().name : s->name;
            return s->obj.schema;
        }
    }
    return nullptr;
}
// -- C | O | A x C.Y.B --

/// Every block of the send, read to its last bit with libaocnet's readers.
static Decoded decode(const PlayerBootstrap& pb, const Send& s) {
    Decoded d;
    const BunchWriter& w = s.emission.payload;
    size_t pos = 0;
    if (s.opens_channel) {
        if (!read_new_actor(w, s.role == Role::PlayerController, d)) return d;
        pos = d.new_actor_bits;
    }
    const auto views = read_content_blocks(w.data(), w.bit_pos(), pos);
    if (!views) return d;
    const CodecOptions opts = stat_options();
    d.ok = true;
    for (const BlockView& v : *views) {
        Block b;
        b.is_actor = v.header.is_actor;
        b.has_rep = v.header.has_rep_layout;
        b.object = v.header.object;
        b.payload_bits = v.payload_bits;
        const schema::ClassSchema* cls = nullptr;
        if (v.header.is_actor) {
            cls = class_of_role(s.role);
        } else {
            cls = subobject_class(pb, v.header.object, &b.name, &b.dynamic);
        }
        size_t p = v.payload_pos;
        const size_t end = v.payload_pos + v.payload_bits;
        if (!cls) {
            b.read_to_end = v.payload_bits == 0;   // GlobalGMCommands: no schema, nothing to say
        } else if (v.header.has_rep_layout) {
            b.rep = read_rep_block(*cls, w.data(), end, p, opts);
            if (b.rep && p < end) {
                size_t q = p;
                const auto f = read_fast_array_fields(*cls, w.data(), end, q, opts);
                if (f) {
                    b.fast = *f;
                    p = q;
                } else {   // a field loop the readers do not model (the captured GameState's quest cache): list the fields
                    size_t r = p;
                    while (r < end) {
                        const auto h = read_field_header(*cls, w.data(), end, r);
                        if (!h) break;
                        b.raw_fields.emplace_back(h->field, h->payload_bits);
                        r += h->payload_bits;
                    }
                    p = r;
                }
            }
            b.read_to_end = b.rep.has_value() && p == end;
        } else if (v.payload_bits == 0) {
            b.read_to_end = true;
        } else {
            size_t q = p;
            if (const auto f = read_fast_array_fields(*cls, w.data(), end, q, opts)) {
                b.fast = *f;
                p = q;
            } else {
                q = p;
                if (const auto r = read_rpc_fields(*cls, w.data(), end, q, opts)) {
                    b.rpcs = *r;
                    p = q;
                }
            }
            b.read_to_end = p == end;
        }
        if (!v.header.is_actor && b.name.empty()) b.name = "?";
        d.blocks.push_back(std::move(b));
    }
    return d;
}

/// "actor(rep) sub:BaseCharacterInfo(rep+fast) ..." / "actor.ClientSetHUD".
static std::string summary(const Decoded& d) {
    std::string out;
    for (const Block& b : d.blocks) {
        if (!out.empty()) out += ' ';
        out += b.is_actor ? "actor" : "sub:" + b.name;
        if (!b.rpcs.empty()) {
            for (const RpcCall& c : b.rpcs) out += std::string(".") + c.rpc->name;
        } else if (b.payload_bits == 0) {
            out += "(empty)";
        } else if (b.has_rep) {
            out += (b.fast.empty() && b.raw_fields.empty()) ? "(rep)" : "(rep+fast)";
        } else {
            out += "(fast)";
        }
    }
    return out;
}

static bool all_read(const Decoded& d) {
    if (!d.ok) return false;
    for (const Block& b : d.blocks) {
        if (!b.read_to_end) return false;
    }
    return !d.blocks.empty();
}
// == C.Y.B | C O A ==

static const Value* value_of(const Block& b, const schema::ClassSchema& cls, std::string_view path) {
    return b.rep ? b.rep->get(cls, path) : nullptr;
}

/// A chain's parts as Connection splits it: each export bunch, then the content whole up to kMaxSingleBunchBits, else
/// parts of kMaxPartialBunchBits.
static size_t parts_of(const Send& s) {
    const size_t bits = s.emission.payload.bit_pos();
    const size_t content = bits <= aoc::worldd::Connection::kMaxSingleBunchBits ? 1 : (bits + 7615) / 7616;
    return s.emission.exports.size() + content;
}

static std::optional<std::vector<Send>> sequence_of(PlayerBootstrap& pb) {
    auto seq = pb.join_sequence();
    if (!seq) std::printf("    join_sequence failed (%s)\n", pb.error().c_str());
    return seq;
}

static void check_limits(const std::vector<Send>& seq, const char* what) {
    bool parts_ok = true, export_ok = true, shape_ok = true;
    std::map<Role, size_t> per_channel;
    static const char* const kRole[] = {"PC", "GameState", "pawn", "PlayerState"};
    size_t total_bits = 0;
    for (const Send& s : seq) {
        size_t export_bits = 0;
        for (const BunchWriter& e : s.emission.exports) export_bits += e.bit_pos();
        total_bits += export_bits + s.emission.payload.bit_pos();
        std::printf("    %-11s %-40s exports %5zu bits, payload %6zu bits, %2zu parts\n", kRole[static_cast<size_t>(s.role)], s.what,
                    export_bits, s.emission.payload.bit_pos(), parts_of(s));
    }
    std::printf("    in all %zu bits (%.1f KB)\n", total_bits, total_bits / 8192.0);
    for (const Send& s : seq) {
        const size_t parts = parts_of(s);
        if (parts > aoc::worldd::Connection::kMaxUnackedReliable) parts_ok = false;
        for (const BunchWriter& e : s.emission.exports) {
            if (e.bit_pos() > aoc::worldd::Connection::kMaxSingleBunchBits || e.bit_pos() == 0) export_ok = false;
        }
        if (s.emission.exported_by_bunch.size() != s.emission.exports.size()) shape_ok = false;
        if (s.emission.payload.bit_pos() == 0 || s.emission.payload.bit_pos() > aoc::worldd::Connection::kMaxPartialBits) shape_ok = false;
        if (s.reliable()) per_channel[s.role] += parts;
    }
    bool window_ok = true;
    size_t worst = 0;
    for (const auto& [role, parts] : per_channel) {
        worst = std::max(worst, parts);
        if (parts > aoc::worldd::Connection::kMaxUnackedReliable) window_ok = false;
    }
    char msg[200];
    std::snprintf(msg, sizeof msg, "%s: every chain has at most 256 parts and every export bunch at most 7621 bits", what);
    CHECK(parts_ok && export_ok && shape_ok, msg);
    std::snprintf(msg, sizeof msg, "%s: no channel has more than 256 reliable parts in flight if nothing is acknowledged (the most: %zu)", what, worst);
    CHECK(window_ok, msg);
}

// Node citizenship: contributed by MrJambix in #19.
static void test_citizen_node() {
    std::printf("OwnerInfo.CitizenNodeGuid and CharactersNodeData: the account's citizenship\n");
    PlayerBootstrap pb = captured_bootstrap(bs::GameStateMode::Tier3);
    CHECK(pb.pawn_second_state().has_value(), "the pawn's second state goes out first");
    constexpr int64_t kNode = 753981145547737344;
    CHECK(pb.set_citizen_node(kNode) && pb.setup().citizen_node == kNode, "the node is set, in setup() too");
    const auto up = pb.currencies_update();
    CHECK(up.has_value(), "the OwnerInfo update is built");
    if (!up) return;
    const Decoded d = decode(pb, *up);
    CHECK(all_read(d), "every block of the update reads to its last bit");
    const Subobject* owner = pb.pawn().find(pb.setup().guids.owner_info);
    bool node = false, listed = true;
    size_t entries = 0;
    for (const Block& b : d.blocks) {
        if (b.is_actor || !owner || b.object.ObjectId != owner->guid.ObjectId) continue;
        if (const Value* v = value_of(b, *owner->obj.schema, "CitizenNodeGuid")) node = v->get_if<int64_t>() && *v->get_if<int64_t>() == kNode;
        if (const Value* v = value_of(b, *owner->obj.schema, "CharactersNodeData")) {
            if (const auto* arr = v->get_if<aoc::protocol::repl::ArrayValue>()) {
                entries = arr->elements.size();
                for (const auto& e : arr->elements) {
                    const auto it = e.values.find(4);
                    listed = listed && it != e.values.end() && it->second.get_if<int64_t>() && *it->second.get_if<int64_t>() == kNode;
                }
            }
        }
    }
    CHECK(node, "the update carries CitizenNodeGuid");
    CHECK(pb.setup().account_characters.empty() || (entries == pb.setup().account_characters.size() && listed), "... and every character of the account names the node");
    PlayerBootstrap tier2 = captured_bootstrap();
    CHECK(!tier2.set_citizen_node(kNode) && tier2.setup().citizen_node == kNode, "a Tier2 join keeps it in setup() alone (its OwnerInfo has no node fields)");
}

// Nodes 4: GameState field 27 (handle 173), bVassalshipProtectionEnabled: the vassal protection the data turns on (kVassalshipProtectionEnabled).  A Tier 3 join, the default and the one
// that carries the node data, sends it true; retail's login block does not carry it, so a Tier 1 or Tier 2 join (the captured block, bit for bit) and the Captured one do not.
static void test_vassalship_protection() {
    std::printf("GameState field 27, bVassalshipProtectionEnabled\n");
    const schema::ClassSchema& gs_cls = *class_of_role(Role::GameState);
    for (const auto& [mode, name, carries] : {std::tuple{bs::GameStateMode::Tier1, "Tier 1", false}, std::tuple{bs::GameStateMode::Tier2, "Tier 2", false},
                                             std::tuple{bs::GameStateMode::Tier3, "Tier 3", true}}) {
        PlayerBootstrap pb = captured_bootstrap(mode);
        const auto seq = sequence_of(pb);
        CHECK(seq.has_value() && seq->size() == 16, "the join sequence builds");
        if (!seq || seq->size() != 16) continue;
        const Decoded d = decode(pb, (*seq)[4]);
        CHECK(all_read(d) && !d.blocks.empty() && d.blocks[0].rep, "the GameState's open reads to its last bit");
        if (d.blocks.empty()) continue;
        const Value* flag = value_of(d.blocks[0], gs_cls, "bVassalshipProtectionEnabled");
        char msg[160];
        if (carries) {
            std::snprintf(msg, sizeof msg, "%s: the GameState carries bVassalshipProtectionEnabled = true", name);
            CHECK(flag && *flag == Value::boolean(true), msg);
            std::snprintf(msg, sizeof msg, "%s: and it is the one handle the captured block does not have (34 handles: the 33 of Tier 2 and field 27)", name);
            CHECK(d.blocks[0].rep->values().size() == 34, msg);
        } else {
            std::snprintf(msg, sizeof msg, "%s: the GameState does not carry it (retail's login block does not)", name);
            CHECK(!flag, msg);
        }
    }
}

// ---- the whole sequence ------------------------------------------------------------------------------------------------

static void test_sequence(bs::GameStateMode mode, const char* name) {
    std::printf("the join sequence, GameState %s\n", name);
    PlayerBootstrap pb = captured_bootstrap(mode);
    const auto seq = sequence_of(pb);
    CHECK(seq.has_value() && seq->size() == 16, "join_sequence: sixteen chains (plan D1 added the XPTracker)");
    if (!seq || seq->size() != 16) return;
    const std::vector<Send>& s = *seq;

    // order, roles and which chains open a channel
    const Role roles[] = {Role::PlayerController, Role::PlayerController, Role::PlayerController, Role::PlayerController, Role::GameState,
                          Role::PlayerController, Role::Pawn, Role::Pawn, Role::Pawn, Role::Pawn, Role::Pawn, Role::PlayerController,
                          Role::PlayerController, Role::Pawn, Role::PlayerState, Role::PlayerController};
    bool order = true;
    for (size_t i = 0; i < s.size(); ++i) order = order && s[i].role == roles[i];
    CHECK(order, "order: PlayerController open, HUD, two RPC bunches, GameState, tracker, pawn open, four storage payloads, restart, possession, pawn second state, PlayerState, the XPTracker");
    CHECK(s[0].opens_channel && s[4].opens_channel && s[6].opens_channel && s[14].opens_channel,
          "the four actors' first chains open their channels");
    int opens = 0;
    for (const Send& x : s) opens += x.opens_channel ? 1 : 0;
    CHECK(opens == 4, "and no other chain does");
    bool reliable = true;
    for (const Send& x : s) reliable = reliable && x.reliable();
    CHECK(reliable, "every chain of the join is reliable");

    std::vector<Decoded> d;
    for (const Send& x : s) d.push_back(decode(pb, x));
    bool all = true;
    for (size_t i = 0; i < d.size(); ++i) {
        if (!all_read(d[i])) {
            std::printf("    chain %zu (%s) does not read to its last bit\n", i, s[i].what);
            all = false;
        }
    }
    CHECK(all, "every block of every chain reads to its last bit with read_content_blocks / read_rep_block / read_fast_array_fields / read_rpc_fields");
// [C O A x Cyb]

    // classes and order of the blocks
    CHECK(summary(d[0]) == "actor(rep) sub:GlobalGMCommands(empty)", "PlayerController open: the actor's properties and the dynamic GlobalGMCommands");
    CHECK(summary(d[1]) == "actor.ClientSetHUD", "ClientSetHUD");
    // one content block per RPC call
    CHECK(summary(d[2]) == "actor.ClientVoiceHandshakeComplete actor.ClientEnableNetworkVoice actor.ClientUpdateMultipleLevelsStreamingStatusCompressed",
          "voice handshake, voice, the level list");
    CHECK(summary(d[3]) == "actor.ClientFlushLevelStreaming actor.ClientCapBandwidth actor.ClientSetTime", "flush, bandwidth cap, clock");
    CHECK(summary(d[4]) == "actor(rep)" || summary(d[4]) == "actor(rep+fast)", "GameState: one actor block");
    CHECK(summary(d[5]) == "actor(rep)", "the load tracker: the PlayerController's block");
    CHECK(summary(d[6]) == "actor(rep) sub:BaseCharacterInfo(rep) sub:CombatInfo(rep) sub:OwnerInfo(empty) sub:BackpackComponent(empty) "
                           "sub:EquipmentComponent(empty) sub:QuestStorageComponent(empty) sub:RewardStorageComponent(empty) sub:Character Appearance(rep)",
          "pawn open: the actor and its eight components in the original's order");
    for (size_t i = 7; i <= 10; ++i) CHECK(summary(d[i]) == "actor.ClientReceiveStoragePayload", "a ClientReceiveStoragePayload on the pawn");
    CHECK(summary(d[11]) == "actor.ClientRestart actor.ClientSetCameraMode actor.ClientSetRotation", "ClientRestart, camera mode, rotation");
    CHECK(summary(d[12]) == "actor(rep)", "the PlayerController after possession");
    CHECK(summary(d[13]) == "actor(rep) sub:AlignmentComponent(rep) sub:BaseCharacterInfo(rep+fast) sub:CombatInfo(rep) sub:AbilityComponent(rep) "
                            "sub:StatsComponent(fast) sub:OwnerInfo(rep) sub:Character Appearance(rep) sub:ResourceStorageComponent(rep)",
          "pawn second state: the actor, Alignment, BaseCharacterInfo with HeldItems, CombatInfo, Ability, Stats, OwnerInfo, appearance ids, the resource storage");
    CHECK(summary(d[14]) == "actor(rep)", "PlayerState open: the actor");
    CHECK(summary(d[15]).find("sub:XPTracker") != std::string::npos && !s[15].opens_channel, "the XPTracker: the PlayerController's last chain, a component block on the open channel");

    // key values
    const schema::ClassSchema& pc_cls = *class_of_role(Role::PlayerController);
    const schema::ClassSchema& pawn_cls = *class_of_role(Role::Pawn);
    const schema::ClassSchema& ps_cls = *class_of_role(Role::PlayerState);
    const schema::ClassSchema& gs_cls = *class_of_role(Role::GameState);
    {
        const Block& a = d[0].blocks[0];
        const Value* spawn = value_of(a, pc_cls, "SpawnLocation");
        const Vec3d* v = spawn ? spawn->get_if<Vec3d>() : nullptr;
        const Value* ps = value_of(a, pc_cls, "PlayerState");
        const auto* psg = ps ? ps->get_if<FIntrepidNetworkGUID>() : nullptr;
        CHECK(d[0].actor == guid(10341530, 60, 1860730596u) && v && v->x == -777664.5 && v->y == 616578.6875 && psg && psg->ObjectId == 10341528,
              "PlayerController open: the actor GUID, SpawnLocation (-777664.5, 616578.6875, 15952.05) and the PlayerState's GUID");
        CHECK(d[0].location && d[0].location->x == -7776645 && d[0].location->y == 6165787 && d[0].location->z == 159520,
              "SerializeNewActor carries the spawn point (x10 quantized)");
    }
    {
        const Block& info = d[6].blocks[1];
        const schema::ClassSchema& info_cls = *gen::find_component_schema("BaseCharacterInfo");
        const Value* name = value_of(info, info_cls, "CharacterName");
        const Value* a = value_of(info, info_cls, "CharacterGuid.A");
        const Value* d4 = value_of(info, info_cls, "CharacterGuid.D");
        CHECK(name && *name == Value::str("RandomChar") && a && *a == Value::i64(static_cast<int32_t>(3635609113u)) && d4 &&
                  *d4 == Value::i64(static_cast<int32_t>(1814768596u)),
              "pawn open: CharacterName and the four CharacterGuid words");
        CHECK(!value_of(info, info_cls, "Race") && !value_of(info, info_cls, "Gender") && !value_of(info, info_cls, "Level"),
              "a level-1 Kaelar male sends no Race, Gender or Level (the class defaults)");
        const schema::ClassSchema& combat_cls = *gen::find_component_schema("CombatInfo");
        const Value* cls = value_of(d[6].blocks[2], combat_cls, "PrimaryClassId.Guid");
        CHECK(cls && *cls == Value::i64(108640158570105ll), "pawn open: CombatInfo.PrimaryClassId is the Bard's record Guid");
        const schema::ClassSchema& app_cls = *gen::find_component_schema("Character Appearance");
        const Value* custom = value_of(d[6].blocks[8], app_cls, "CharacterCustomization");
        const auto* cc = custom ? custom->get_if<CharacterCustomization>() : nullptr;
        CHECK(cc && cc->random_seed && *cc->random_seed == 1454 && cc->sections_values && cc->sections_values->size() == 30 &&
                  cc->face_morph_weights && cc->face_morph_weights->size() == 83,
              "pawn open: the customization (RandomSeed 1454, 30 SectionsValues, 83 FaceMorphWeightMaps)");
        const Block& actor = d[6].blocks[0];
        const Value* owner = value_of(actor, pawn_cls, "Owner");
        const Value* remote = value_of(actor, pawn_cls, "RemoteRole");
        const Value* move = value_of(actor, pawn_cls, "ReplicatedMovement");
        const auto* o = owner ? owner->get_if<FIntrepidNetworkGUID>() : nullptr;
        const auto* m = move ? move->get_if<RepMovement>() : nullptr;
        CHECK(o && o->ObjectId == 10341530 && remote && *remote == Value::u64(1) && m && m->location.x == -77766450 && m->rotation.yaw == 65,
              "pawn open: Owner is the PlayerController, RemoteRole 1 (simulated), ReplicatedMovement at the spawn point, yaw byte 65");
        CHECK(d[6].rotation && d[6].rotation->yaw == 16550, "SerializeNewActor's rotation is the yaw as a compressed short, 16550");
    }
    {
        const Block& stats = d[13].blocks[5];
        size_t items = 0, fields = 0;
        std::map<uint32_t, size_t> by_field;
        for (const FastArrayField& f : stats.fast) {
            items += f.delta.changed.size();
            by_field[f.field] = f.delta.changed.size();
            ++fields;
        }
        CHECK(fields == 4 && items == 443 && by_field[3] == 335 && by_field[5] == 96 && by_field[6] == 11 && by_field[10] == 1,
              "pawn second state: StatsComponent has 335 Owner, 96 OwnerProxy and 11 EveryoneProxy stats and the float array's item (442 stats)");
        const schema::ClassSchema& ab_cls = *gen::find_component_schema("AbilityComponent");
        const Value* known = value_of(d[13].blocks[4], ab_cls, "KnownAbilities");
        const Value* records = value_of(d[13].blocks[4], ab_cls, "ReplicatedRecordsToLoad");
        const auto* ka = known ? known->get_if<ArrayValue>() : nullptr;
        const auto* ra = records ? records->get_if<ArrayValue>() : nullptr;
        CHECK(ka && ra && ka->elements.size() == 57 && ra->elements.size() == 58, "pawn second state: 57 KnownAbilities and 58 ReplicatedRecordsToLoad");
        const Value* hidden = value_of(d[13].blocks[0], pawn_cls, "bHidden");
        const Value* remote = value_of(d[13].blocks[0], pawn_cls, "RemoteRole");
        CHECK(hidden && *hidden == Value::boolean(true) && remote && *remote == Value::u64(2),
              "pawn second state: bHidden 1, RemoteRole 2 (autonomous)");
        const schema::ClassSchema& info_cls = *gen::find_component_schema("BaseCharacterInfo");
        const Value* server = value_of(d[13].blocks[2], info_cls, "ServerId");
        const Value* phased = value_of(d[13].blocks[2], info_cls, "bIsPhasedOut");
        const Value* possessed = value_of(d[13].blocks[2], info_cls, "bHasBeenPossessed");
        CHECK(server && *server == Value::i64(60) && phased && *phased == Value::boolean(true) && possessed && *possessed == Value::boolean(true),
              "pawn second state: ServerId 60, bIsPhasedOut 1, bHasBeenPossessed 1");
    }
    {
        const Value* name = value_of(d[12].blocks[0], pc_cls, "Name");
        const Value* tracker = value_of(d[12].blocks[0], pc_cls, "CharacterLoadTracker");
        const auto* t = tracker ? tracker->get_if<LoadTracker>() : nullptr;
        CHECK(name && *name == Value::str("RandomChar") && t && t->flags.size() == 25 && !t->flags[0] && t->flags[1] && t->flags[24],
              "after possession: Name and CharacterLoadTracker 0111...1");
        const Value* tr0 = value_of(d[5].blocks[0], pc_cls, "CharacterLoadTracker");
        const auto* t0 = tr0 ? tr0->get_if<LoadTracker>() : nullptr;
        CHECK(t0 && t0->flags.size() == 25 && t0->flags[0] && !t0->flags[1] && t0->flags[2],
              "before possession: CharacterLoadTracker 1011...1");
        const Value* pid = value_of(d[14].blocks[0], ps_cls, "PlayerId");
        const Value* uid = value_of(d[14].blocks[0], ps_cls, "UniqueId");
        const auto* u = uid ? uid->get_if<UniqueNetId>() : nullptr;
        CHECK(pid && *pid == Value::i64(1874) && u && u->flags == 8 && u->id == "DESKTOP-EXAMPLE1-US-45739BC044607BD9A50196AF41F22492",
              "PlayerState: PlayerId and the login's unique id");
    }
    {   // the GameState by mode
        const Block& g = d[4].blocks[0];
        if (mode == bs::GameStateMode::Captured) {
            CHECK(d[4].actor == guid(4608, 60, 1860730596u) && g.rep && g.raw_fields.size() == 5 && g.read_to_end,
                  "Captured: the original's actor block (GUID 4608), its RepLayout part and the five fast-array fields up to the last bit");
            CHECK(g.raw_fields.size() == 5 && g.raw_fields[0].first == 25 && g.raw_fields[1].first == 26 && g.raw_fields[2].first == 28 &&
                      g.raw_fields[3].first == 29 && g.raw_fields[4].first == 32,
                  "Captured: EstateIDToOwnerGuid, NodeIDToClientNodeData, the two node maps and ReplicatedGlobalQuestCache");
        } else {
            const Value* has_begun = value_of(g, gs_cls, "bReplicatedHasBegunPlay");
            const Value* mode_class = value_of(g, gs_cls, "GameModeClass");
            const auto* mc = mode_class ? mode_class->get_if<FIntrepidNetworkGUID>() : nullptr;
            const Value* time = value_of(g, gs_cls, "ReplicatedWorldTimeSecondsDouble");
            const size_t handles = g.rep ? g.rep->values().size() : 0;
            CHECK(d[4].actor == guid(4608, 60, 1860730596u) && has_begun && *has_begun == Value::boolean(true) && mc && mc->ObjectId == 17588721769397045729ull &&
                      time && *time == Value::f64(1593462.375),
                  "GameState: bReplicatedHasBegunPlay 1, GameModeClass AoCGameModeBaseBP_C, the world time");
            if (mode == bs::GameStateMode::Tier1) {
                CHECK(handles == 6 && !value_of(g, gs_cls, "GameTimeScalar") && !value_of(g, gs_cls, "ServiceConnectionFlags") && g.fast.empty(),
                      "Tier 1: six handles (AuthServerIDReplicated, RemoteRole, Role, GameModeClass, bReplicatedHasBegunPlay, the world time), no combat settings, no world arrays");
            } else {
                const Value* scalar = value_of(g, gs_cls, "GameTimeScalar");
                const Value* flags = value_of(g, gs_cls, "ServiceConnectionFlags");
                const Value* combat = value_of(g, gs_cls, "CombatSettings.General.InCombatTimer");
                CHECK(handles == 33 && scalar && *scalar == Value::f32(6) && flags && *flags == Value::u64(18357) && combat && *combat == Value::f32(6) && g.fast.empty(),
                      "Tier 2: 33 handles: GameTimeScalar 6, ServiceConnectionFlags 18357 and the 25 combat settings, no world arrays");
            }
        }
    }
    check_limits(s, name);
}
// [C_Y_B :: C O A]

static void test_native_character() {
    std::printf("a character that is not the capture's\n");
    bs::PlayerSetup s = captured_setup();
    s.name = "cyb";
    s.race = static_cast<uint8_t>(bs::ClientRace::Dunir);
    s.gender = static_cast<uint8_t>(bs::ClientGender::Female);
    s.level = 7;
    s.x = 1000.25;
    s.y = -2000.5;
    s.z = 300;
    s.yaw_degrees = -90;
    s.held_items = {};          // unequipped: no HeldItems, no AppearanceIDs
    s.appearance_ids.clear();
    s.weapon_skill_line = {};
    s.character_guid = {1, 0x80000000u, 3, 0xFFFFFFFFu};
    s.server_id = 7;
    s.world_time = 1000.5;
    s.player_id = 3;
    s.login.name_option = "dev-machine";
    s.login.unique_id = "dev-machine";
    PlayerBootstrap pb(s, bs::GameStateMode::Tier2);
    CHECK(pb.ok(), "a native setup builds");
    const auto seq = sequence_of(pb);
    CHECK(seq.has_value() && seq->size() == 16, "the whole sequence builds");
    if (!seq) return;
    std::vector<Decoded> d;
    for (const Send& x : *seq) d.push_back(decode(pb, x));
    bool all = true;
    for (const Decoded& x : d) all = all && all_read(x);
    CHECK(all, "every block reads to its last bit");
    const schema::ClassSchema& info_cls = *gen::find_component_schema("BaseCharacterInfo");
    const Block& info = d[6].blocks[1];
    const Value* race = value_of(info, info_cls, "Race");
    const Value* gender = value_of(info, info_cls, "Gender");
    const Value* level = value_of(info, info_cls, "Level");
    const Value* b = value_of(info, info_cls, "CharacterGuid.B");
    CHECK(race && *race == Value::u64(6) && gender && *gender == Value::u64(1) && level && *level == Value::i64(7) && b && *b == Value::i64(static_cast<int32_t>(0x80000000u)),
          "BaseCharacterInfo: Race (Dunir 6), Gender 1, Level 7 and the Guid words as int32");
    CHECK(summary(d[13]) == "actor(rep) sub:AlignmentComponent(rep) sub:BaseCharacterInfo(rep) sub:CombatInfo(rep) sub:AbilityComponent(rep) "
                            "sub:StatsComponent(fast) sub:OwnerInfo(rep) sub:ResourceStorageComponent(rep)",
          "unequipped: no HeldItems and no AppearanceIDs in the second state");
    CHECK(d[0].location && d[0].location->x == 10003 && d[0].location->y == -20005 && d[0].location->z == 3000,
          "the spawn point is quantized x10, halves rounded away from zero: 1000.25 -> 10003, -2000.5 -> -20005");
    const schema::ClassSchema& pawn_cls = *class_of_role(Role::Pawn);
    const Value* move = value_of(d[6].blocks[0], pawn_cls, "ReplicatedMovement");
    const auto* m = move ? move->get_if<RepMovement>() : nullptr;
    CHECK(m && m->rotation.yaw == 192 && d[6].rotation && d[6].rotation->yaw == 49152,
          "yaw -90 degrees: the byte 192 and the compressed short 49152");
    const Value* ps_name = value_of(d[14].blocks[0], *class_of_role(Role::PlayerState), "PlayerNamePrivate");
    CHECK(ps_name && *ps_name == Value::str("dev-machine"), "the PlayerState carries the login name, not the character's");
    const Value* name = value_of(d[12].blocks[0], *class_of_role(Role::PlayerController), "Name");
    CHECK(name && *name == Value::str("cyb"), "the PlayerController's Name is the character's");

    // a value the replicator will not carry is reported when the bootstrap is built, not in the middle of a join
    bs::PlayerSetup bad = captured_setup();
    bad.name = std::string("a\0b", 3);
    PlayerBootstrap broken(bad, bs::GameStateMode::Tier1);
    CHECK(!broken.ok() && broken.error().find("CharacterName") != std::string::npos && !broken.join_sequence(),
          "a character name with a NUL is refused at construction, naming the property");
    {
        bs::PlayerSetup nan = captured_setup();
        nan.x = std::nan("");
        bs::PlayerSetup late = captured_setup();
        late.world_time = 3e9;
        bs::PlayerSetup race = captured_setup();
        race.race = 9;   // ECharacterRace::cCount
        bs::PlayerSetup gender = captured_setup();
        gender.gender = 2;
        CHECK(!PlayerBootstrap(nan, bs::GameStateMode::Tier1).ok() && !PlayerBootstrap(late, bs::GameStateMode::Tier1).ok() &&
                  !PlayerBootstrap(race, bs::GameStateMode::Tier1).ok() && !PlayerBootstrap(gender, bs::GameStateMode::Tier1).ok(),
              "a spawn point that is not finite, a world time past an int32 and a race or gender the client does not have are refused");
    }

    // checkpoint and restore: a refused chain is built again as it was
    PlayerBootstrap again(captured_setup(), bs::GameStateMode::Tier2);
    again.pawn_open();
    const auto cp = again.checkpoint();
    const auto first = again.pawn_second_state();
    again.restore(cp);
    // the components are added once; the shadow is back, so the same update comes out again
    const auto second = again.pawn_second_state();
    CHECK(first && second && first->emission.payload.bit_pos() == second->emission.payload.bit_pos() &&
              capture_blocks::same_bit_range(first->emission.payload.data(), second->emission.payload.data(), first->emission.payload.bit_pos(), nullptr),
          "restore(checkpoint) puts the shadows back: the refused update is built again, the same bits");
}

static void test_guids_and_parts() {
    std::printf("minted GUIDs and the pieces\n");
    ServerGuidAllocator alloc(60, 1860730596u);
    const auto g = bs::mint_session_guids(alloc, guid(4608, 60, 1860730596u));
    CHECK(g.player_state.ObjectId == ServerGuidAllocator::kFirstObjectId && g.player_controller.ObjectId == g.player_state.ObjectId + 2 &&
              g.stats.ObjectId == g.player_state.ObjectId + 2 * 17 && g.ftue.ObjectId == g.global_gm_commands.ObjectId + 2 && g.pawn.ObjectId == g.ftue.ObjectId + 2 && g.game_state.ObjectId == 4608 && g.pawn.ServerId == 60 && g.pawn.Randomizer == 1860730596u,
          "mint_session_guids: consecutive even ids under the ServerId, the GameState's passed through");
    bool even = true;
    for (const auto* x : {&g.player_state, &g.player_controller, &g.global_gm_commands, &g.ftue, &g.pawn, &g.base_character_info, &g.combat_info, &g.owner_info,
                          &g.backpack, &g.equipment, &g.quest_storage, &g.reward_storage, &g.appearance, &g.resource_storage[0], &g.resource_storage[1], &g.resource_storage[2], &g.collision_cylinder,
                          &g.alignment, &g.ability, &g.stats}) {
        even = even && (x->ObjectId % 2) == 0;
    }
    CHECK(even, "every minted ObjectId is even");

    const bs::StatsSetup stats = bs::captured_bard_level1_stats();
    CHECK(stats.owner.items.size() == 335 && stats.owner_proxy.items.size() == 96 && stats.everyone_proxy.items.size() == 11 &&
              stats.float_everyone_proxy.size() == 1 && stats.owner.array_key == 417,
          "the captured Bard's stats: 335 + 96 + 11 and one float item, Owner key 417");
    size_t extended = 0;
    for (const auto& it : stats.owner.items) extended += it.extended ? 1 : 0;
    CHECK(extended == 4, "four Owner stats carry Base and EquipmentValue");
    CHECK(bs::captured_bard_known_abilities().size() == 57 && bs::captured_bard_records_to_load().size() == 58, "the captured Bard's abilities: 57 known, 58 to load");
    CHECK(std::size(captured::kLevelStatuses) == 429 && captured::kLevelStatuses[8] == 0x8c && captured::kLevelStatuses[9] == 0x0a,
          "the level list: 429 bytes, the 8-byte prefix then 8C 0A");
    CHECK(bs::load_tracker(bs::kLoadTrackerSecond).flags.size() == 25 && bs::load_tracker(bs::kLoadTrackerSecond).flags[2] && !bs::load_tracker(bs::kLoadTrackerSecond).flags[9],
          "the four load tracker values are 25 flags each");
    CHECK(bs::game_state_tier2_values() && bs::game_state_tier2_values()->values().size() == 27, "the Tier 2 values read: 27 handles");
}

// ---- a lingering zone's actor (plan D2, review) -------------------------------------------------------------------------------------------

static FIntrepidNetworkGUID guid_of(const capture_lingering::Guid& g) { return guid(g.object_id, g.server_id, g.randomizer); }

/// The values of the retail actor's block, read with the generated AAoCAbilityLingeringEffect schema: the spec the server would have built it from.
static bool spec_from_capture(const capture_lingering::Open& open, bs::LingeringSpec& spec) {
    const auto bytes = capture_blocks::bytes_of(open.content_hex);
    const auto views = read_content_blocks(bytes.data(), open.content_bits, open.blocks_at);
    const schema::ClassSchema* cls = gen::find_class_schema("AAoCAbilityLingeringEffect");
    if (!views || views->size() != 4 || !cls || !(*views)[0].header.is_actor || !(*views)[0].header.has_rep_layout) return false;
    size_t pos = (*views)[0].payload_pos;
    const auto st = read_rep_block(*cls, bytes.data(), (*views)[0].payload_pos + (*views)[0].payload_bits, pos);
    if (!st || pos != (*views)[0].payload_pos + (*views)[0].payload_bits) return false;
    const auto word = [&](uint16_t h) -> uint32_t {
        const auto it = st->values().find(h);
        const int64_t* v = it == st->values().end() ? nullptr : it->second.get_if<int64_t>();
        return v ? static_cast<uint32_t>(*v) : 0u;
    };
    const auto i64 = [&](uint16_t h) -> int64_t {
        const auto it = st->values().find(h);
        const int64_t* v = it == st->values().end() ? nullptr : it->second.get_if<int64_t>();
        return v ? *v : 0;
    };
    const auto object = [&](uint16_t h) -> FIntrepidNetworkGUID {
        const auto it = st->values().find(h);
        const FIntrepidNetworkGUID* v = it == st->values().end() ? nullptr : it->second.get_if<FIntrepidNetworkGUID>();
        return v ? *v : FIntrepidNetworkGUID{};
    };
    spec.actor = guid_of(open.actor);
    spec.movement = guid_of(open.subobjects[0]);
    spec.ability = guid_of(open.subobjects[1]);
    spec.stats = guid_of(open.subobjects[2]);
    spec.pawn_mesh = object(14);                                  // AttachmentReplication.AttachComponent
    spec.zone = i64(24);                                          // LingeringEffectId
    spec.source = i64(25);                                        // SourceRecordGuid
    for (uint16_t i = 0; i < 4; ++i) {
        spec.effect_guid[i] = word(static_cast<uint16_t>(19 + i));      // LingeringEffectGuid.A..D
        spec.instance_guid[i] = word(static_cast<uint16_t>(28 + i));    // LingeringZoneInstGuid.A..D
    }
    // SerializeNewActor's numbers: the location as the wire holds it (cm x 10), the yaw, the velocity
    spec.x = static_cast<double>(open.location.x) / 10.0;
    spec.y = static_cast<double>(open.location.y) / 10.0;
    spec.z = static_cast<double>(open.location.z) / 10.0;
    spec.yaw_degrees = open.rotation[1] * 360.0 / 65536.0;
    if (open.velocity.present) spec.velocity = repl::QuantVec{repl::QuantVec::Mode::Scaled, open.velocity.x, open.velocity.y, open.velocity.z};
    return true;
}
// C_Y_B and C-O-A

static void test_lingering_actor() {
    std::printf("a lingering zone's actor (the retail capture: the opens of the Shielding and Mesmerizing dances, bit for bit)\n");
    const capture_lingering::Open& first = capture_lingering::kOpens[0];
    bs::PlayerSetup setup = captured_setup();
    setup.guids.pawn = guid(701178, first.actor.server_id, first.actor.randomizer);   // the retail pawn the actor attaches to and names as its Instigator
    PlayerBootstrap pb(std::move(setup), bs::GameStateMode::Tier2);
    CHECK(pb.ok() && pb.join_sequence().has_value(), "a bootstrap whose pawn is the capture's, joined");
    pb.export_acks().mark(guid(16442478405498561049ull));   // PersistentLevel and the plugin package: acknowledged by the opens before
    pb.export_acks().mark(guid(158953490572197689ull));
    CHECK(pb.lingering_count() == 0 && !pb.lingering_open(1).has_value(), "no actor, nothing to open");
    for (const capture_lingering::Open& open : capture_lingering::kOpens) {
        bs::LingeringSpec spec;
        CHECK(spec_from_capture(open, spec), "the capture's actor block reads with the generated schema (a rep layout block and three subobject blocks)");
        CHECK(spec.zone != 0 && spec.source != 0 && spec.pawn_mesh.ObjectId != 0, "...and names the zone, the ability and the pawn's mesh");
        CHECK(pb.lingering_add(spec) && !pb.lingering_add(spec), "the actor is added once");
        const std::optional<Send> send = pb.lingering_open(open.actor.object_id);
        CHECK(send && send->opens_channel && send->reliable() && send->effect_actor == open.actor.object_id, "its open is a reliable chain that opens a channel of its own");
        Ref export_ref{"the export bunch", open.export_bits, open.export_hex};
        Ref content_ref{"the content", open.content_bits, open.content_hex};
        const bool exports_ok = send && send->emission.exports.size() == 1 && same_as(send->emission.exports[0], export_ref);
        CHECK(exports_ok, "the export bunch equals the original's (packet 302: the archetype, the pawn's CharacterMesh0 and the three components; packet 856: the components)");
        CHECK(send && same_as(send->emission.payload, content_ref),
              "SerializeNewActor (location, rotation, velocity) and the four content blocks equal the original's: 2,044 bits, bit for bit");
        // a chain the connection did not take is built again from the checkpoint
        {
            const PlayerBootstrap::Checkpoint checkpoint = pb.checkpoint();
            const std::optional<Send> again = pb.lingering_open(open.actor.object_id);
            pb.restore(checkpoint);
            const std::optional<Send> third = pb.lingering_open(open.actor.object_id);
            CHECK(again && third && same_as(third->emission.payload, content_ref), "an open built again (a chain the connection refused) is the same");
        }
        if (send) pb.mark_exported(send->emission.exported);   // acknowledged: the next open names less
        // the fade-out: bFadingOut as one 28-bit block, as the retail actor's first update
        if (open.packet == 302) {
            const std::optional<Send> fade = pb.lingering_fade(open.actor.object_id);
            CHECK(fade && !fade->opens_channel && fade->effect_actor == open.actor.object_id && fade->emission.exports.empty() && fade->emission.payload.bit_pos() == 28,
                  "the fade-out is one 28-bit update on the actor's channel, as retail's (bFadingOut)");
            CHECK(!pb.lingering_fade(open.actor.object_id).has_value(), "(nothing changed, nothing to send twice)");
        }
    }
    CHECK(pb.lingering_count() == 2, "two actors held");
    // a zone the data does not attach (AttachType None: a ground circle): its actor names no AttachParent, and its open carries no mesh export
    {
        bs::LingeringSpec ground;
        ground.actor = guid(900001, first.actor.server_id, first.actor.randomizer);
        ground.movement = guid(900002, first.actor.server_id, first.actor.randomizer);
        ground.ability = guid(900003, first.actor.server_id, first.actor.randomizer);
        ground.stats = guid(900004, first.actor.server_id, first.actor.randomizer);
        ground.pawn_mesh = guid(900005, first.actor.server_id, first.actor.randomizer);
        ground.zone = 4242;
        ground.source = 4243;
        ground.attached = false;
        ground.x = 600.0;
        ground.y = 0.0;
        ground.z = 1000.0;
        const auto free = pb.lingering_actor_of(ground);
        const bool no_parent = free && free->obj.schema && free->obj.state.get(*free->obj.schema, "AttachmentReplication.AttachParent") == nullptr;
        CHECK(no_parent, "a zone whose AttachType is None names no AttachParent (it stands where it opens)");
        CHECK(pb.lingering_add(ground), "...and its actor is added");
        CHECK(pb.lingering_count() == 3, "(three actors held)");
        pb.lingering_remove(ground.actor.ObjectId);   // (it was this check's own: the rest of the test is of the two retail actors)
    }
    pb.lingering_remove(capture_lingering::kOpens[0].actor.object_id);
    pb.lingering_remove(capture_lingering::kOpens[1].actor.object_id);
    CHECK(pb.lingering_count() == 0 && !pb.lingering_open(capture_lingering::kOpens[0].actor.object_id).has_value(), "a closed actor is forgotten");
}

/// A guid-valued member of an actor's block (the Instigator, the AttachParent): present or not, and its NetGUID.
static FIntrepidNetworkGUID block_guid(const repl::Actor& a, const char* path, bool* present) {
    const repl::Value* v = a.obj.schema ? a.obj.state.get(*a.obj.schema, path) : nullptr;
    const FIntrepidNetworkGUID* g = v ? v->get_if<FIntrepidNetworkGUID>() : nullptr;
    *present = g != nullptr;
    return g ? *g : FIntrepidNetworkGUID{};
}

static void test_lingering_actor_of_a_creature() {
    std::printf("a creature's zone actor: built with no session, the creature as its Instigator; the player's own builder is the same with the pawn\n");
    const capture_lingering::Open& first = capture_lingering::kOpens[0];
    bs::PlayerSetup setup = captured_setup();
    const FIntrepidNetworkGUID pawn = guid(701178, first.actor.server_id, first.actor.randomizer);
    setup.guids.pawn = pawn;
    PlayerBootstrap pb(std::move(setup), bs::GameStateMode::Tier2);
    CHECK(pb.ok() && pb.join_sequence().has_value(), "a bootstrap whose pawn is the capture's, joined");
    bs::LingeringSpec spec;
    CHECK(spec_from_capture(first, spec), "the capture's spec reads");
    const FIntrepidNetworkGUID creature = guid(5000, first.actor.server_id, first.actor.randomizer);
    bool present = false;
    // a spec that names nobody: the pawn of the session, as it always was (the capture test above holds the bits)
    const auto as_player = pb.lingering_actor_of(spec);
    CHECK(as_player && block_guid(*as_player, "Instigator", &present) == pawn && present && block_guid(*as_player, "AttachmentReplication.AttachParent", &present) == pawn && present,
          "a zone that names no instigator has the session's pawn as its Instigator and its AttachParent");
    const auto with_pawn = PlayerBootstrap::lingering_actor_for(spec, pawn);
    CHECK(with_pawn && as_player && block_guid(*with_pawn, "Instigator", &present) == pawn && present && with_pawn->guid == as_player->guid, "the builder that needs no session, given the pawn, makes the same actor");
    // a creature's zone: on the ground, no AttachParent, the creature as its Instigator, and no session at all
    spec.attached = false;
    spec.instigator = creature;
    const auto ground = PlayerBootstrap::lingering_actor_for(spec, spec.instigator);
    CHECK(ground && block_guid(*ground, "Instigator", &present) == creature && present, "a zone on the ground names the creature as its Instigator");
    CHECK(ground && (block_guid(*ground, "AttachmentReplication.AttachParent", &present), !present), "... and no AttachParent");
    CHECK(ground && ground->subobjects.size() == 3 && ground->guid == spec.actor, "... with its three subobjects, under the guids the caller minted");
    // the session's own member honours the field too
    const auto named = pb.lingering_actor_of(spec);
    CHECK(named && block_guid(*named, "Instigator", &present) == creature && present, "lingering_actor_of takes the instigator a spec names");
    // an attached zone of a creature names the creature as the parent it attaches to
    spec.attached = true;
    const auto attached = PlayerBootstrap::lingering_actor_for(spec, creature);
    CHECK(attached && block_guid(*attached, "AttachmentReplication.AttachParent", &present) == creature && present, "an attached zone names the creature as its AttachParent");
    // nothing that does not fit is built
    spec.x = std::nan("");
    CHECK(!PlayerBootstrap::lingering_actor_for(spec, creature).has_value(), "a place that is not a number builds nothing");
}

// ---- the world clock (world/world_clock.h) --------------------------------------------------------------------------------------
// The game runs its day at 6 game seconds per real second from hour 6 up to hour 18 and its night at 9.  The server's clock has to run the same rule, or the sky jumps at every push.

/// The rule stepped the slow way, sharing nothing with the clock's closed form: the game seconds that pass in `real` seconds from `second_of_day` (0 up to 86,400), the rate chosen by
/// the hour the clock stands at and a step cut at every edge.
static double stepped_advance(double second_of_day, double real) {
    double s = second_of_day, advanced = 0, left = real;
    while (left > 1e-9) {
        const bool day = s >= 21600.0 && s < 64800.0;
        const double rate = day ? 6.0 : 9.0;
        const double edge = day ? 64800.0 : (s >= 64800.0 ? 86400.0 + 21600.0 : 21600.0);   // where the period ends (the next day's hour 6 counts on from 86,400)
        const double need = (edge - s) / rate;
        if (need > left) {
            advanced += left * rate;
            break;
        }
        advanced += edge - s;
        left -= need;
        s = edge >= 86400.0 ? edge - 86400.0 : edge;
    }
    return advanced;
}

/// Two pushes of ClientSetTime of the original game: the game time of the first, the game time of the second and the real seconds between them (the difference of their synchronized
/// clocks).  The pairs are the ones that fit the rule within 0.1 s; all 53 measured pairs fit within 0.35 s (the check after this one).
struct MeasuredPush {
    const char* what;
    double      first, second, real;
};
static const MeasuredPush kMeasuredPushes[] = {
    {"day, from hour 8.2", 166867867.858669, 166868588.000207, 120.0212},
    {"day, from hour 10.9", 165840770.583005, 165841490.920560, 120.0527},
    {"day, from hour 16.1", 165686900.832577, 165687621.146091, 120.0494},
    {"night, from hour 0.1", 166838870.210261, 166839950.419907, 120.0212},
    {"night, from hour 4.7", 169188177.418339, 169189096.803119, 102.1474},
    {"night, from hour 18.7", 169929739.111834, 169930819.030645, 119.9982},
    {"across hour 18, from hour 17.9", 169321931.930148, 169322763.819905, 118.4409},
};

static void test_world_clock_measured() {
    std::printf("the world clock: pushes measured in the original game, 6 game seconds per real second by day and 9 by night\n");
    for (const MeasuredPush& m : kMeasuredPushes) {
        const wc::WorldClock clock = wc::WorldClock::reading(m.first, 0.0);
        const double got = clock.game_time(m.real);
        char msg[240];
        std::snprintf(msg, sizeof(msg), "%s: %.2f game s in %.2f s (rate %.3f); the clock gives %.2f game s, %+.3f off", m.what, m.second - m.first, m.real, (m.second - m.first) / m.real,
                      got - m.first, got - m.second);
        CHECK(std::fabs(got - m.second) < 0.1, msg);
    }
}

static void test_world_clock_cycle() {
    std::printf("the world clock: one game day is 12,000 real seconds, from whatever hour the clock starts at\n");
    double worst = 0, worst_hour = 0;
    for (int i = 0; i < 48; ++i) {
        const wc::WorldClock c = wc::WorldClock::starting_at(i * 0.5);
        const double off = std::fabs(c.hour(0.0) - i * 0.5);
        worst_hour = std::max(worst_hour, std::min(off, 24.0 - off));   // (hour 0 may read as 23.999999999: the same moment)
        for (const double t : {0.0, 1.0, 600.5, 3599.75, 7199.9, 7200.0, 9000.0, 11999.5, 31337.25}) worst = std::max(worst, std::fabs(c.game_time(t + 12000.0) - c.game_time(t) - 86400.0));
    }
    char msg[200];
    std::snprintf(msg, sizeof(msg), "game(t + 12,000) - game(t) = 86,400 for 48 start hours (every half hour) at 9 times each (worst error %.2g s)", worst);
    CHECK(worst < 1e-6, msg);
    CHECK(worst_hour < 1e-9, "starting_at(h) reads h at world time 0, for the same 48 hours");
    const wc::WorldClock six = wc::WorldClock::starting_at(6.0);
    CHECK(std::fabs(six.game_time(7200.0) - six.game_time(0.0) - 43200.0) < 1e-6 && std::fabs(six.game_time(12000.0) - six.game_time(7200.0) - 43200.0) < 1e-6,
          "from hour 6: 7,200 s of day carry the clock 12 game hours on, then 4,800 s of night carry it 12 more");
    // the edges belong to the period that starts there: hour 18 is night, hour 6 is day
    const wc::WorldClock dusk = wc::WorldClock::starting_at(17.5);   // 1,800 game s, 300 real s, to hour 18
    CHECK(std::fabs(dusk.hour(300.0) - 18.0) < 1e-9 && std::fabs(dusk.game_time(300.0) - dusk.game_time(299.0) - 6.0) < 1e-6 && std::fabs(dusk.game_time(301.0) - dusk.game_time(300.0) - 9.0) < 1e-6,
          "the clock reaches hour 18 after 300 s: 6 game s per real second before it, 9 from it");
    const wc::WorldClock dawn = wc::WorldClock::starting_at(5.5);    // 1,800 game s, 200 real s, to hour 6
    CHECK(std::fabs(dawn.hour(200.0) - 6.0) < 1e-9 && std::fabs(dawn.game_time(200.0) - dawn.game_time(199.0) - 9.0) < 1e-6 && std::fabs(dawn.game_time(201.0) - dawn.game_time(200.0) - 6.0) < 1e-6,
          "the clock reaches hour 6 after 200 s: 9 game s per real second before it, 6 from it");
    CHECK(!wc::WorldClock::is_night(6.0) && !wc::WorldClock::is_night(17.99) && wc::WorldClock::is_night(18.0) && wc::WorldClock::is_night(23.99) && wc::WorldClock::is_night(0.0) &&
              wc::WorldClock::is_night(5.99),
          "night is hour 18 up to, not including, hour 6");
}

static void test_world_clock_start() {
    std::printf("the world clock: every start begins at the default hour\n");
    CHECK(wc::kDefaultStartHour == 7.0, "the default start is hour 7, in the morning (one constant)");
    // two worldd processes started 3,700 s apart: each reads the default hour at its own start and then follows the rule from there, so a restart starts the day over
    const wc::WorldClock first = wc::default_world_clock(), second = wc::default_world_clock();
    CHECK(std::fabs(first.hour(0.0) - 7.0) < 1e-9 && std::fabs(second.hour(0.0) - 7.0) < 1e-9 && first.game_time(0.0) == second.game_time(0.0),
          "a start reads hour 7 at world time 0 on the same date, whenever the process started");
    double worst = 0;
    for (const double wall : {3700.0, 3701.0, 4300.0, 7000.0, 11000.4, 20000.25, 86400.0}) {
        const double a = wall, b = wall - 3700.0;   // how long each process has run at this wall instant
        worst = std::max(worst, std::fabs(first.game_time(a) - first.game_time(0.0) - stepped_advance(25200.0, a)));
        worst = std::max(worst, std::fabs(second.game_time(b) - second.game_time(0.0) - stepped_advance(25200.0, b)));
    }
    char msg[200];
    std::snprintf(msg, sizeof(msg), "each process agrees with the rule stepped second by second from hour 7, 7 wall instants (worst %.2g game s)", worst);
    CHECK(worst < 1e-6, msg);
    CHECK(std::fabs(first.hour(3700.0) - (7.0 + 3700.0 * 6.0 / 3600.0)) < 1e-9 && std::fabs(second.hour(0.0) - 7.0) < 1e-9,
          "when the second process starts the first has run 3,700 s and reads hour 13.17: the restart starts the day over at hour 7");
    const auto shown = [](int hour, int minute, const char* half) {   // the map window's form: 12-hour clock, the minute with two digits
        char text[32];
        std::snprintf(text, sizeof(text), "%d:%02d %s", hour, minute, half);
        return std::string(text);
    };
    CHECK(wc::hour_text(7.0) == shown(7, 0, "AM") && wc::hour_text(12.0) == shown(12, 0, "PM") && wc::hour_text(0.25) == shown(12, 15, "AM") && wc::hour_text(19.5833) == shown(7, 34, "PM") &&
              wc::hour_text(23.999) == shown(11, 59, "PM"),
          "the hour as the map window shows it");
}

static void test_world_clock_first_login() {
    std::printf("the world clock: the first login of the original game and the pushes that followed it\n");
    // the game time the original server sent when a character joined (an evening hour) and the pushes it repeated every 120 s: 1,080 game s each
    const double world = 1593462.375, game = 174944068.06996086;
    const wc::WorldClock clock = wc::WorldClock::reading(game, world);
    CHECK(std::fabs(clock.game_time(world) - game) < 1e-6, "the clock reads the login's time at its world time");
    double worst = 0;
    for (int k = 1; k <= 7; ++k) worst = std::max(worst, std::fabs(clock.game_time(world + 120.0 * k) - (game + 1080.0 * k)));
    char msg[200];
    std::snprintf(msg, sizeof(msg), "the next 7 pushes, 120 s apart, are 1,080 game s on each, within 0.5 s (worst %.2g s)", worst);
    CHECK(worst < 0.5, msg);
    CHECK(wc::WorldClock::is_night(clock.hour(world)) && wc::WorldClock::is_night(clock.hour(world + 840.0)), "all of it is night (hour 19.6 up to hour 21.7)");
}

/// Every pair of pushes the private recordings hold, when AOC_CLOCK_SAMPLES names the file (one pair a line: the first game time, the second and the real seconds between them, apart from
/// lines that start with #): the rule has to give the second from the first within 0.5 s, by day and by night.
static void test_world_clock_samples() {
    std::printf("the world clock: every measured pair of pushes\n");
    const char* path = std::getenv("AOC_CLOCK_SAMPLES");
    if (!path || !*path) {
        std::printf("  [skip] SKIP: AOC_CLOCK_SAMPLES names no file of measured pairs of pushes\n");
        return;
    }
    std::ifstream in(path);
    CHECK(static_cast<bool>(in), "AOC_CLOCK_SAMPLES names a file that opens");
    if (!in) return;
    size_t pairs = 0, day = 0, night = 0;
    double worst = 0;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        double first = 0, second = 0, real = 0;
        if (std::sscanf(line.c_str(), "%lf %lf %lf", &first, &second, &real) != 3) continue;
        const wc::WorldClock clock = wc::WorldClock::reading(first, 0.0);
        worst = std::max(worst, std::fabs(clock.game_time(real) - second));
        ++pairs;
        (wc::WorldClock::is_night(std::fmod(first, 86400.0) / 3600.0) ? night : day) += 1;
    }
    char msg[240];
    std::snprintf(msg, sizeof(msg), "the file holds the measured pairs (%zu read: %zu starting by day, %zu by night)", pairs, day, night);
    CHECK(pairs >= 50 && day > 0 && night > 0, msg);
    std::snprintf(msg, sizeof(msg), "the rule gives the second push of every pair within 0.5 s (worst %.3f s)", worst);
    CHECK(worst < 0.5, msg);
}

/// NewGameTime and NewSynchronizedTime of a Send that holds one ClientSetTime.
static std::optional<std::pair<double, double>> decoded_times(PlayerBootstrap& pb, const std::optional<Send>& s) {
    if (!s) return std::nullopt;
    const auto blocks = read_content_blocks(s->emission.payload.data(), s->emission.payload.bit_pos(), 0);
    if (!blocks || blocks->size() != 1) return std::nullopt;
    size_t pos = (*blocks)[0].payload_pos;
    const auto calls = read_rpc_fields(*pb.player_controller().obj.schema, s->emission.payload.data(), pos + (*blocks)[0].payload_bits, pos);
    if (!calls || calls->size() != 1 || !(*calls)[0].decoded || std::string((*calls)[0].rpc->name) != "ClientSetTime") return std::nullopt;
    const double* g = (*calls)[0].params.values.at(1).get_if<double>();
    const double* y = (*calls)[0].params.values.at(2).get_if<double>();
    if (!g || !y) return std::nullopt;
    return std::make_pair(*g, *y);
}

static void test_world_clock_pushes() {
    std::printf("the world clock: the game time of the pushes of ClientSetTime\n");
    // The client keeps the larger of its last two game times, so a start that is lower than the client's own clock takes hold with the second push: every push has to carry the clock's own
    // time, and none may fall below the one before it (here across the edge at hour 18).
    bs::PlayerSetup setup = captured_setup();
    setup.clock = wc::WorldClock::starting_at(17.5);
    setup.world_time = 100.0;
    PlayerBootstrap pb(setup, bs::GameStateMode::Tier2);
    CHECK(pb.ok() && pb.player_controller_open().has_value(), "the bootstrap of a player on a clock that starts at hour 17.5 builds");
    double last = 0, worst = 0, worst_sync = 0;
    bool rising = true, all = true;
    for (const double t : {100.0, 145.5, 149.5, 269.5, 389.5, 509.5}) {   // the join, 1 s and 5 s after a phase-in 44.5 s later, then every 120 s
        const auto got = decoded_times(pb, pb.set_time(t, setup.clock));
        all = all && got.has_value();
        if (!got) continue;
        worst = std::max(worst, std::fabs(got->first - setup.clock.game_time(t)));
        worst_sync = std::max(worst_sync, std::fabs(got->second - (t + 13468184.6)));
        rising = rising && got->first > last;
        last = got->first;
    }
    char msg[200];
    std::snprintf(msg, sizeof(msg), "6 pushes decode, each carries the clock's game time (worst %.2g s) and its synchronized time as before (worst %.2g s)", worst, worst_sync);
    CHECK(all && worst < 1e-3 && worst_sync < 1e-6, msg);
    CHECK(rising, "no push is lower than the one before it, across hour 18");
    const auto first = decoded_times(pb, pb.set_time(100.0, wc::WorldClock::starting_at(7.0)));
    CHECK(first && std::fabs(first->first - wc::WorldClock::starting_at(7.0).game_time(100.0)) < 1e-3, "a push reads the clock it is given, not the one of the setup");
}

// ---- mail: the window, the list, the detail, the claims, the status marks and the unread count --------------------------------

static GuidValue mail_guid(uint32_t seed) { return GuidValue{seed, seed + 1, seed + 2, seed + 3}; }

/// A component id for the components the captured character predates (the session mints one after the captured ids): without it the
/// SocialComponent would take the quest component's zero id and the mail calls would land on the wrong component.
static FIntrepidNetworkGUID fixture_guid(uint64_t id) {
    FIntrepidNetworkGUID g;
    g.ObjectId = id;
    g.ServerId = bs::kCapturedServerId;
    g.Randomizer = bs::kCapturedRandomizer;
    return g;
}

/// The captured character with the SocialComponent's own id, as a session's bootstrap has it: the captured setup leaves the components
/// added since the capture (the quest, the social and the guild one) at the zero id, and the mail calls need the social one.
static PlayerBootstrap mail_bootstrap() {
    bs::PlayerSetup setup = captured_setup();
    setup.guids.social = fixture_guid(10341568);
    PlayerBootstrap pb(setup, bs::GameStateMode::Tier2);
    if (!pb.ok()) {
        std::printf("  [FAIL] the mail fixture's bootstrap does not build: %s\n", pb.error().c_str());
        std::exit(2);
    }
    return pb;
}

/// One fabricated list row: every value differs by its index, so a page read out of order is seen.
static MailHeader make_mail_header(size_t i) {
    MailHeader h;
    h.guid = mail_guid(static_cast<uint32_t>(1000 + 4 * i));
    h.sender = "sender " + std::to_string(i);
    h.subject = "subject " + std::to_string(i);
    h.has_attachments = (i % 2) == 0;
    h.status = (i % 3) == 0 ? 4 : ((i % 3) == 1 ? 2 : 6);
    h.expiration_time = 1700000000000LL + static_cast<int64_t>(i);
    h.issue_time = 1600000000000LL + static_cast<int64_t>(i);
    return h;
}

static std::vector<MailHeader> make_mail_headers(size_t n) {
    std::vector<MailHeader> out;
    out.reserve(n);
    for (size_t i = 0; i < n; ++i) out.push_back(make_mail_header(i));
    return out;
}

/// One fabricated attachment in the shape the item codec accepts: an item with its own guid and creation time and no arrays.
static ItemInstance make_mail_item() {
    ItemInstance item;
    item.has_item = true;
    item.record_id = 6064630560782155776ull;
    item.quantity = 3;
    item.quality = 5;
    item.durability = 100.0f;
    item.guid = mail_guid(4000);
    item.creation_time = 1700000000000LL;
    return item;
}

static MailPersistenceData make_mail_data() {
    MailPersistenceData d;
    d.guid = mail_guid(2000);
    d.sender_guid = mail_guid(2100);
    d.recipient_guid = mail_guid(2200);
    d.subject = "a detail subject";
    d.type = 3;
    d.batch_num = 7;
    d.created_time = 1700000000000LL;
    d.expiration_time = 1700003600000LL;
    d.node = 33;
    d.sender = "detail sender";
    d.message.title = "the title";
    d.message.body = "the body";
    d.message.system = false;
    MailItem item;
    item.item = make_mail_item();
    item.claimed = false;
    d.items.push_back(std::move(item));
    d.currency_claimed = false;
    d.status = 4;
    return d;
}

/// The one decoded call `rpc` on the block `block_name` (nullptr: the actor), or nullptr; the caller CHECKs the result.
static const RpcCall* mail_one_call(const Decoded& d, const char* rpc, const char* block_name) {
    if (!d.ok || d.blocks.size() != 1) return nullptr;
    const Block& b = d.blocks[0];
    if (block_name ? (b.is_actor || b.name != block_name) : !b.is_actor) return nullptr;
    if (b.rpcs.size() != 1 || !b.rpcs[0].decoded || !b.rpcs[0].rpc) return nullptr;
    if (std::string_view(b.rpcs[0].rpc->name) != rpc) return nullptr;
    return &b.rpcs[0];
}

/// The FGuid's four words (handles first..first+3) of one call.
static bool mail_guid_param(const RpcCall& call, uint16_t first, GuidValue* out) {
    uint32_t words[4] = {};
    for (uint16_t i = 0; i < 4; ++i) {
        const auto it = call.params.values.find(static_cast<uint16_t>(first + i));
        if (it == call.params.values.end()) return false;
        const int64_t* v = it->second.get_if<int64_t>();
        if (!v) return false;
        words[i] = static_cast<uint32_t>(*v);
    }
    *out = GuidValue{words[0], words[1], words[2], words[3]};
    return true;
}

/// The Int32 parameter at `handle`, or nullptr.
static const int64_t* mail_int_param(const RpcCall& call, uint16_t handle) {
    const auto it = call.params.values.find(handle);
    return it == call.params.values.end() ? nullptr : it->second.get_if<int64_t>();
}

/// The UInt32 parameter at `handle`, or nullptr.
static const uint64_t* mail_uint_param(const RpcCall& call, uint16_t handle) {
    const auto it = call.params.values.find(handle);
    return it == call.params.values.end() ? nullptr : it->second.get_if<uint64_t>();
}

/// One ClientUpdateMailHeaders chain: its headers, whether the Headers and Version parameters are on the wire, its version and bComplete.
/// False when the chain is not exactly such a page.
static bool mail_read_page(const Decoded& d, std::vector<MailHeader>* headers, bool* headers_present, bool* version_present, uint64_t* version,
                           bool* complete) {
    headers->clear();
    *headers_present = false;
    *version_present = false;
    *version = 0;
    *complete = false;
    const RpcCall* call = mail_one_call(d, "ClientUpdateMailHeaders", nullptr);
    if (!call) return false;
    const auto c = call->params.values.find(3);
    const bool* complete_value = c == call->params.values.end() ? nullptr : c->second.get_if<bool>();
    if (!complete_value) return false;
    *complete = *complete_value;
    const auto v = call->params.values.find(2);
    if (v != call->params.values.end()) {
        const uint64_t* number = v->second.get_if<uint64_t>();
        if (!number) return false;
        *version_present = true;
        *version = *number;
    }
    const auto h = call->params.values.find(1);
    if (h == call->params.values.end()) return true;
    const ArrayValue* array = h->second.get_if<ArrayValue>();
    if (!array) return false;
    *headers_present = true;
    for (const ElementState& e : array->elements) {
        const auto it = e.values.find(1);
        if (it == e.values.end()) return false;
        const MailHeader* header = it->second.get_if<MailHeader>();
        if (!header) return false;
        headers->push_back(*header);
    }
    return true;
}

/// Checks a whole page set against the headers given: the page count, each header by its own guid and whole value, the version on every
/// page (absent for 0), bComplete on the last only and the Headers parameter absent only for an empty page.
static void mail_check_pages(const PlayerBootstrap& pb, const std::optional<std::vector<Send>>& sends, const std::vector<MailHeader>& want,
                             uint64_t version, const char* what) {
    const size_t pages = want.empty() ? 1 : (want.size() + bs::kMaxMailHeadersPerPage - 1) / bs::kMaxMailHeadersPerPage;
    CHECK(sends.has_value(), what);
    if (!sends) return;
    CHECK(sends->size() == pages, "the page count is one page per 20 headers, at least one");
    if (sends->size() != pages) return;
    std::vector<MailHeader> got;
    bool all = true;
    for (size_t page = 0; page < pages; ++page) {
        const Decoded d = decode(pb, (*sends)[page]);
        std::vector<MailHeader> headers;
        bool headers_present = false, version_present = false, complete = false;
        uint64_t read_version = 0;
        const bool read = mail_read_page(d, &headers, &headers_present, &version_present, &read_version, &complete);
        const size_t from = page * bs::kMaxMailHeadersPerPage;
        const size_t n = want.empty() ? 0 : std::min(bs::kMaxMailHeadersPerPage, want.size() - from);
        bool page_ok = read && headers.size() == n && headers_present == (n != 0) && version_present == (version != 0) && read_version == version &&
                       complete == (page + 1 == pages);
        for (size_t i = 0; page_ok && i < n; ++i) {
            page_ok = headers[i].guid == want[from + i].guid && headers[i] == want[from + i];
        }
        char msg[240];
        std::snprintf(msg, sizeof(msg), "%s: page %zu of %zu has %zu headers, each by its own guid, Version %s and bComplete %d", what, page + 1, pages, n,
                      version_present ? std::to_string(read_version).c_str() : "absent", complete ? 1 : 0);
        CHECK(page_ok, msg);
        all = all && page_ok;
        got.insert(got.end(), headers.begin(), headers.end());
    }
    CHECK(all && got.size() == want.size() && got == want, "the headers are the ones given, in order, each pinned by guid and whole value");
}

/// The SocialComponent's NumUnreadMail in one PlayerController update: false when there is no such block or property.
static bool mail_unread_in_update(const PlayerBootstrap& pb, const Send& send, int64_t* count) {
    *count = -1;
    const Decoded d = decode(pb, send);
    const schema::ClassSchema* cls = gen::find_component_schema("SocialComponent");
    if (!d.ok || d.blocks.size() != 1 || d.blocks[0].is_actor || d.blocks[0].name != "SocialComponent" || !cls) return false;
    const Value* value = value_of(d.blocks[0], *cls, "NumUnreadMail");
    const int64_t* number = value ? value->get_if<int64_t>() : nullptr;
    if (!number) return false;
    *count = *number;
    return true;
}

static void test_mail_open() {
    std::printf("mail: the window's open call, its four words and the guard\n");
    PlayerBootstrap pb = mail_bootstrap();
    const GuidValue mailbox = mail_guid(5100);
    CHECK(!pb.open_mail_ui(mailbox).has_value(), "before the pawn's second state the window is refused");
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    const std::optional<Send> send = pb.open_mail_ui(mailbox);
    CHECK(send.has_value(), "after the join the window's open builds");
    if (!send) return;
    CHECK(send->role == Role::PlayerController && send->reliable() && !send->opens_channel, "the open is one reliable chain on the PlayerController's channel");
    const Decoded d = decode(pb, *send);
    const RpcCall* call = mail_one_call(d, "ClientOpenMailUI", nullptr);
    CHECK(call != nullptr, "the chain is one ClientOpenMailUI call on the PlayerController actor");
    CHECK(call && call->params.values.size() == 4, "the call carries the mailbox's four words and nothing else");
    if (!call) return;
    GuidValue got;
    CHECK(mail_guid_param(*call, 1, &got) && got == mailbox, "MailboxGuid.A, .B, .C and .D are the mailbox's four words, in order");
}

static void test_mail_headers() {
    std::printf("mail: the list's pages, the version and bComplete\n");
    PlayerBootstrap pb = mail_bootstrap();
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    // one page of 20, a second page for the 21st, two full pages for 40 and ten for the store's 200-mail cap
    const std::vector<MailHeader> twenty = make_mail_headers(20);
    const auto first = pb.mail_headers(std::span<const MailHeader>(twenty), 42);
    CHECK(first.has_value() && first->size() == 1, "20 headers build one page");
    if (!first) return;
    mail_check_pages(pb, first, twenty, 42, "20 headers");
    const std::vector<MailHeader> twenty_one = make_mail_headers(21);
    mail_check_pages(pb, pb.mail_headers(std::span<const MailHeader>(twenty_one), 42), twenty_one, 42, "21 headers");
    const std::vector<MailHeader> forty = make_mail_headers(40);
    mail_check_pages(pb, pb.mail_headers(std::span<const MailHeader>(forty), 42), forty, 42, "40 headers");
    const size_t store_cap = 200;   // the character store's live-mailbox cap
    const std::vector<MailHeader> two_hundred = make_mail_headers(store_cap);
    mail_check_pages(pb, pb.mail_headers(std::span<const MailHeader>(two_hundred), 42), two_hundred, 42, "200 headers");
    // the empty list: one page with no headers at all and bComplete 1
    mail_check_pages(pb, pb.mail_headers(std::span<const MailHeader>{}, 42), std::vector<MailHeader>{}, 42, "no mail");
    // the caller's version is carried as given; a 0 version is the parameter's default, so it is absent from the wire
    const std::vector<MailHeader> three = make_mail_headers(3);
    mail_check_pages(pb, pb.mail_headers(std::span<const MailHeader>(three), 43), three, 43, "version 43");
    mail_check_pages(pb, pb.mail_headers(std::span<const MailHeader>(three), 0), three, 0, "version 0");
    // the worst-case page: the store's sender and subject caps with a non-ASCII character, so both strings are UTF-16 on the wire
    std::vector<MailHeader> worst;
    worst.reserve(bs::kMaxMailHeadersPerPage);
    for (size_t i = 0; i < bs::kMaxMailHeadersPerPage; ++i) {
        MailHeader h = make_mail_header(i);
        h.sender = std::string(62, 'a') + "\xC3\xA9";     // 64 UTF-8 bytes, 63 characters
        h.subject = std::string(126, 'a') + "\xC3\xA9";   // 128 UTF-8 bytes, 127 characters
        worst.push_back(std::move(h));
    }
    const auto worst_page = pb.mail_headers(std::span<const MailHeader>(worst), 42);
    CHECK(worst_page.has_value() && worst_page->size() == 1, "a page of the longest UTF-16 headers builds one chain");
    if (!worst_page || worst_page->size() != 1) return;
    CHECK(parts_of((*worst_page)[0]) <= 10, "the longest-header page is at most ten parts of the connection's content limit");
}

static void test_mail_data() {
    std::printf("mail: the detail call\n");
    PlayerBootstrap pb = mail_bootstrap();
    const MailPersistenceData wanted = make_mail_data();
    CHECK(!pb.mail_data(wanted).has_value(), "before the social component the detail is refused");
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    const std::optional<Send> send = pb.mail_data(wanted);
    CHECK(send.has_value(), "after the join the detail builds");
    if (!send) return;
    CHECK(send->role == Role::PlayerController && send->reliable() && !send->opens_channel, "the detail is one reliable chain on the PlayerController's channel");
    const Decoded d = decode(pb, *send);
    const RpcCall* call = mail_one_call(d, "ClientGetMailData", "SocialComponent");
    CHECK(call != nullptr, "the chain is one ClientGetMailData call on the SocialComponent");
    if (!call) return;
    const auto it = call->params.values.find(1);
    const MailPersistenceData* got = it == call->params.values.end() ? nullptr : it->second.get_if<MailPersistenceData>();
    CHECK(got != nullptr, "the call carries MailData");
    if (!got) return;
    CHECK(*got == wanted, "MailData is the mail whole: its guids, subject, type, batch, times, node, sender, message, item and status");
    CHECK(got->currency.entries.empty() && !got->currency_claimed, "the empty currency container and the false claimed flag are carried as the value has them");
}

static void test_mail_claims() {
    std::printf("mail: the item and currency claims\n");
    PlayerBootstrap pb = mail_bootstrap();
    const GuidValue mail = mail_guid(6100);
    CHECK(!pb.mail_item_claimed(mail, 3).has_value() && !pb.mail_currency_claimed(mail).has_value(), "before the social component both claims are refused");
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    const std::optional<Send> zero = pb.mail_item_claimed(mail, 0);
    CHECK(zero.has_value(), "the item claim builds");
    if (!zero) return;
    CHECK(zero->role == Role::PlayerController && zero->reliable() && !zero->opens_channel, "the claim is one reliable chain on the PlayerController's channel");
    const Decoded zero_d = decode(pb, *zero);
    const RpcCall* zero_call = mail_one_call(zero_d, "ClientClaimMailItem", "SocialComponent");
    CHECK(zero_call != nullptr, "the chain is one ClientClaimMailItem call on the SocialComponent");
    if (!zero_call) return;
    GuidValue got;
    CHECK(mail_guid_param(*zero_call, 1, &got) && got == mail, "MailGuid.A to .D are the claimed mail's four words, in order");
    CHECK(zero_call->params.values.count(5) == 0, "an attachment index of 0 is left at the parameter's default and is absent from the wire");
    const std::optional<Send> three = pb.mail_item_claimed(mail, 3);
    CHECK(three.has_value(), "an item claim with index 3 builds");
    if (!three) return;
    const Decoded three_d = decode(pb, *three);
    const RpcCall* three_call = mail_one_call(three_d, "ClientClaimMailItem", "SocialComponent");
    CHECK(three_call != nullptr, "the chain is one ClientClaimMailItem call on the SocialComponent");
    if (!three_call) return;
    const int64_t* index = mail_int_param(*three_call, 5);
    CHECK(index && *index == 3, "an attachment index of 3 is carried as 3");
    const std::optional<Send> currency = pb.mail_currency_claimed(mail);
    CHECK(currency.has_value(), "the currency claim builds");
    if (!currency) return;
    CHECK(currency->role == Role::PlayerController && currency->reliable(), "the currency claim is one reliable chain");
    const Decoded currency_d = decode(pb, *currency);
    const RpcCall* currency_call = mail_one_call(currency_d, "ClientClaimMailCurrency", "SocialComponent");
    CHECK(currency_call != nullptr, "the chain is one ClientClaimMailCurrency call on the SocialComponent");
    if (!currency_call) return;
    CHECK(mail_guid_param(*currency_call, 1, &got) && got == mail, "the currency claim carries the mail's four words and nothing else");
    CHECK(currency_call->params.values.size() == 4, "(the claim has no amount parameter)");
}

static void test_mail_status() {
    std::printf("mail: the status marks, one by one and in bulk\n");
    PlayerBootstrap pb = mail_bootstrap();
    const std::vector<GuidValue> mails{mail_guid(7100), mail_guid(7200), mail_guid(7300)};
    CHECK(!pb.mail_status_update(std::span<const GuidValue>(mails), 4).has_value(), "before the social component the marks are refused");
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    const std::optional<Send> send = pb.mail_status_update(std::span<const GuidValue>(mails), 4);
    CHECK(send.has_value(), "three marks build one chain");
    if (!send) return;
    CHECK(send->role == Role::PlayerController && send->reliable() && !send->opens_channel, "the marks are one reliable chain on the PlayerController's channel");
    const Decoded d = decode(pb, *send);
    CHECK(d.ok && d.blocks.size() == mails.size(), "the chain carries one content block per mail");
    if (!d.ok || d.blocks.size() != mails.size()) return;
    bool all = true;
    GuidValue got;
    for (size_t i = 0; i < mails.size(); ++i) {
        const Block& b = d.blocks[i];
        const bool one = b.rpcs.size() == 1 && b.rpcs[0].decoded && b.rpcs[0].rpc != nullptr && std::string_view(b.rpcs[0].rpc->name) == "ClientUpdateMailStatus";
        const uint64_t* status = one ? mail_uint_param(b.rpcs[0], 5) : nullptr;
        const bool ok = one && !b.is_actor && b.name == "SocialComponent" && mail_guid_param(b.rpcs[0], 1, &got) && got == mails[i] && status && *status == 4;
        all = all && ok;
    }
    CHECK(all, "every block is one ClientUpdateMailStatus on the SocialComponent, for its own mail's guid, with status 4");
    const std::optional<Send> zero = pb.mail_status_update(std::span<const GuidValue>(mails).first(1), 0);
    CHECK(zero.has_value(), "a status of 0 builds one call");
    if (!zero) return;
    const Decoded zero_d = decode(pb, *zero);
    const RpcCall* zero_call = mail_one_call(zero_d, "ClientUpdateMailStatus", "SocialComponent");
    CHECK(zero_call != nullptr, "the chain is one ClientUpdateMailStatus call on the SocialComponent");
    CHECK(zero_call && mail_guid_param(*zero_call, 1, &got) && got == mails[0], "the call carries the first mail's four words");
    CHECK(zero_call && zero_call->params.values.count(5) == 0, "a status of 0 is left at the parameter's default and is absent from the wire");
    std::vector<GuidValue> full;
    full.reserve(bs::kMaxMailStatusUpdates);
    for (size_t i = 0; i < bs::kMaxMailStatusUpdates; ++i) full.push_back(mail_guid(static_cast<uint32_t>(10000 + 4 * i)));
    const std::optional<Send> at_limit = pb.mail_status_update(std::span<const GuidValue>(full), 4);
    CHECK(at_limit.has_value(), "a whole mailbox's 200 marks build one chain");
    if (at_limit) {
        CHECK(parts_of(*at_limit) <= aoc::worldd::Connection::kMaxUnackedReliable, "the 200-call chain fits the connection's unacked-reliable window");
    }
    std::vector<GuidValue> over = full;
    over.push_back(mail_guid(20000));
    CHECK(!pb.mail_status_update(std::span<const GuidValue>(over), 4).has_value(), "201 marks are refused (one more than the bound)");
    CHECK(!pb.mail_status_update(std::span<const GuidValue>{}, 4).has_value(), "no mail, no chain");
}

static void test_mail_unread() {
    std::printf("mail: the social component's unread count\n");
    PlayerBootstrap pb = mail_bootstrap();
    CHECK(!pb.set_num_unread_mail(2), "before the social component the unread count is refused");
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    CHECK(pb.set_num_unread_mail(2), "NumUnreadMail takes 2 after the join");
    const std::optional<Send> first = pb.friends_update();
    int64_t count = -1;
    CHECK(first.has_value() && mail_unread_in_update(pb, *first, &count) && count == 2, "friends_update carries NumUnreadMail 2 on the SocialComponent");
    CHECK(!pb.friends_update().has_value(), "an unchanged count sends nothing");
    CHECK(pb.set_num_unread_mail(5), "NumUnreadMail takes 5");
    const std::optional<Send> second = pb.friends_update();
    CHECK(second.has_value() && mail_unread_in_update(pb, *second, &count) && count == 5, "the next friends_update carries 5");
    CHECK(pb.set_num_unread_mail(5), "setting 5 again is accepted");
    CHECK(!pb.friends_update().has_value(), "setting the same value again sends nothing");
    CHECK(pb.set_num_unread_mail(0), "NumUnreadMail takes 0");
    const std::optional<Send> third = pb.friends_update();
    CHECK(third.has_value() && mail_unread_in_update(pb, *third, &count) && count == 0, "the change to 0 is carried as 0");
    CHECK(!pb.set_num_unread_mail(-1), "a negative count is refused");
    CHECK(!pb.friends_update().has_value(), "a negative count changes nothing (nothing to send)");
}

static void test_mail_refusals() {
    std::printf("mail: the guards and the refused inputs\n");
    PlayerBootstrap fresh = mail_bootstrap();
    const GuidValue mailbox = mail_guid(3100);
    const std::vector<MailHeader> one = make_mail_headers(1);
    const MailPersistenceData detail = make_mail_data();
    const GuidValue mail = mail_guid(3200);
    CHECK(!fresh.open_mail_ui(mailbox).has_value(), "before the pawn's second state the window is refused");
    CHECK(!fresh.mail_headers(std::span<const MailHeader>(one), 42).has_value(), "before the pawn's second state the list is refused");
    CHECK(!fresh.mail_data(detail).has_value(), "before the social component the detail is refused");
    CHECK(!fresh.mail_item_claimed(mail, 3).has_value() && !fresh.mail_currency_claimed(mail).has_value(), "before the social component the claims are refused");
    CHECK(!fresh.mail_status_update(std::span<const GuidValue>(&mail, 1), 4).has_value(), "before the social component the status marks are refused");
    CHECK(!fresh.set_num_unread_mail(0), "before the social component the unread count is refused");
    PlayerBootstrap pb = mail_bootstrap();
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    CHECK(pb.mail_data(detail).has_value(), "the positive control: a valid detail after the join builds");
    MailHeader bad = one.front();
    bad.subject = "a subject";
    bad.subject.push_back('\0');
    bad.subject += "and text after the NUL";
    const std::vector<MailHeader> bad_page{bad};
    CHECK(!pb.mail_headers(std::span<const MailHeader>(bad_page), 42).has_value(), "a header with a NUL in its subject is refused");
    CHECK(!pb.mail_status_update(std::span<const GuidValue>{}, 4).has_value(), "a status send with no mail is refused");
    CHECK(!pb.set_num_unread_mail(-1), "a negative unread count is refused");
    CHECK(!pb.friends_update().has_value(), "the negative count changed nothing");
}

static void test_mail_twice() {
    std::printf("mail: the same answer twice, and two bootstraps\n");
    PlayerBootstrap pb = mail_bootstrap();
    const auto seq = pb.join_sequence();
    CHECK(seq.has_value(), "the join builds");
    if (!seq) return;
    CHECK(!pb.friends_update().has_value(), "a freshly joined bootstrap has no count to send");
    const GuidValue mailbox = mail_guid(4100);
    const std::optional<Send> open_first = pb.open_mail_ui(mailbox);
    const std::optional<Send> open_second = pb.open_mail_ui(mailbox);
    CHECK(open_first.has_value() && open_second.has_value(), "the same open builds twice");
    if (!open_first || !open_second) return;
    CHECK(same_emission(open_first->emission, open_second->emission), "the same open built twice is the same bits");
    const std::vector<MailHeader> page = make_mail_headers(3);
    const auto headers_first = pb.mail_headers(std::span<const MailHeader>(page), 77);
    const auto headers_second = pb.mail_headers(std::span<const MailHeader>(page), 77);
    CHECK(headers_first.has_value() && headers_first->size() == 1 && headers_second.has_value() && headers_second->size() == 1, "the same page builds twice");
    if (!headers_first || !headers_second || headers_first->size() != 1 || headers_second->size() != 1) return;
    CHECK(same_emission((*headers_first)[0].emission, (*headers_second)[0].emission), "the same page built twice is the same bits");
    PlayerBootstrap other = mail_bootstrap();
    const auto other_seq = other.join_sequence();
    CHECK(other_seq.has_value(), "the second bootstrap's join builds");
    if (!other_seq) return;
    CHECK(pb.set_num_unread_mail(2) && other.set_num_unread_mail(7), "the two bootstraps take their own counts");
    const std::optional<Send> mine = pb.friends_update();
    const std::optional<Send> theirs = other.friends_update();
    int64_t count = -1;
    CHECK(mine.has_value() && mail_unread_in_update(pb, *mine, &count) && count == 2, "the first bootstrap sends its own count 2");
    count = -1;
    CHECK(theirs.has_value() && mail_unread_in_update(other, *theirs, &count) && count == 7, "the second bootstrap sends its own count 7");
}

// ---- bigger stacks in the gathering bags: the worn bag's stack-size list on its container's component -----------------------------------

/// The StorageMaxStackSizeModifiers a chain's block of `object` carries: nullopt when the chain has no block of it or the block holds no such list.
static std::optional<ArrayValue> stack_list_in(const PlayerBootstrap& pb, const Send& send, const FIntrepidNetworkGUID& object, bool& seen) {
    static const schema::ClassSchema* cls = gen::find_class_schema("UResourceStorageComponent");
    const Decoded d = decode(pb, send);
    std::optional<ArrayValue> out;
    for (const Block& b : d.blocks) {
        if (!(b.object == object)) continue;
        seen = true;
        if (const Value* v = cls ? value_of(b, *cls, "StorageMaxStackSizeModifiers") : nullptr) {
            if (const ArrayValue* a = v->get_if<ArrayValue>()) out = *a;
        }
    }
    return out;
}

static void test_bag_stack_modifiers() {
    std::printf("bigger stacks: the worn bag's list is the first state of its container's component\n");
    bs::PlayerSetup s = captured_setup();
    s.resource_bags[0].stack_mods = {{"Artisanship.Gathering.Mining", 0, 45.0f}};
    s.resource_bags[1] = bs::ResourceBagSetup{true, 6, 4, {}, {{"Artisanship.Gathering", 0, 999.0f}, {"Artisanship.Processing", 1, 2.5f}}};
    PlayerBootstrap pb(s, bs::GameStateMode::Tier2);
    CHECK(pb.ok(), "a setup whose bags have stack-size lists builds");
    const auto seq = sequence_of(pb);
    if (!seq) return;
    const bs::SessionGuids& g = pb.setup().guids;
    bool all = true;
    std::optional<ArrayValue> list[3];
    std::vector<size_t> chains[3];   // the chains that carry a block of each container's component, by index in the join sequence
    size_t last_payload = 0, pawn_open = 0;
    for (size_t i = 0; i < seq->size(); ++i) {
        all = all && all_read(decode(pb, (*seq)[i]));
        if (std::string((*seq)[i].what) == "ClientReceiveStoragePayload") last_payload = i;
        if ((*seq)[i].role == Role::Pawn && (*seq)[i].opens_channel) pawn_open = i;
        for (int c = 0; c < 3; ++c) {
            bool seen = false;
            if (auto got = stack_list_in(pb, (*seq)[i], g.resource_storage[c], seen)) list[c] = std::move(got);
            if (seen) chains[c].push_back(i);
        }
    }
    CHECK(all, "every block of every chain, the resource components' included, reads to its last bit");
    const auto element = [&](const std::optional<ArrayValue>& l, size_t i) -> const ElementState* { return l && i < l->elements.size() ? &l->elements[i] : nullptr; };
    const ElementState* mining = element(list[0], 0);
    const auto tag_of = [](const ElementState* e) -> const GameplayTag* {
        const auto it = e ? e->values.find(1) : std::map<uint16_t, Value>::const_iterator{};
        return e && it != e->values.end() ? it->second.get_if<GameplayTag>() : nullptr;
    };
    const auto at = [](const ElementState* e, uint16_t handle) -> const Value* {
        const auto it = e ? e->values.find(handle) : std::map<uint16_t, Value>::const_iterator{};
        return e && it != e->values.end() ? &it->second : nullptr;
    };
    CHECK(list[0] && list[0]->elements.size() == 1 && tag_of(mining) && !tag_of(mining)->name.hardcoded && tag_of(mining)->name.text == "Artisanship.Gathering.Mining" &&
              at(mining, 2) && *at(mining, 2) == Value::u64(0) && at(mining, 3) && *at(mining, 3) == Value::f32(45.0f),
          "Resource0's component carries one modifier as decoded from the chain: the tag Artisanship.Gathering.Mining (an FGameplayTag's FName), action Add, value 45");
    const ElementState* gathering = element(list[1], 0);
    const ElementState* processing = element(list[1], 1);
    CHECK(list[1] && list[1]->elements.size() == 2 && tag_of(gathering) && tag_of(gathering)->name.text == "Artisanship.Gathering" && at(gathering, 3) && *at(gathering, 3) == Value::f32(999.0f) &&
              tag_of(processing) && tag_of(processing)->name.text == "Artisanship.Processing" && at(processing, 2) && *at(processing, 2) == Value::u64(1) && at(processing, 3) && *at(processing, 3) == Value::f32(2.5f),
          "Resource1's component carries its two, in order, with their actions and values (a Mult 2.5 too)");
    CHECK(chains[2].empty() && !list[2], "Resource2 has no bag: no component, no list");
    CHECK(chains[0].size() == 1 && chains[0] == chains[1] && chains[0][0] > pawn_open && chains[0][0] > last_payload,
          "each component, with its list, is in one chain of the join: the pawn's second state, in the retail login's order (after the pawn's open and the storage payloads, which carry no list)");
    // a bag with no stack-size stat sends nothing: the captured setup's bits are what they were
    PlayerBootstrap plain(captured_setup(), bs::GameStateMode::Tier2);
    bool none = true;
    const auto plain_seq = sequence_of(plain);
    for (size_t i = 0; plain_seq && i < plain_seq->size(); ++i) {
        bool seen = false;
        none = none && !stack_list_in(plain, (*plain_seq)[i], plain.setup().guids.resource_storage[0], seen);
    }
    CHECK(plain_seq && none, "a bag with no such stat: the component carries no list (an empty list is the default and is not sent)");

    // a bag worn during the session opens a component with its own list; a bag taken off leaves its component with an empty one
    bs::ResourceBagSetup worn{true, 8, 5, {}, {{"Artisanship.Gathering.Lumberjacking", 0, 42.0f}}};
    const FIntrepidNetworkGUID fresh = guid(10341700, g.player_state.ServerId, g.player_state.Randomizer);
    CHECK(pb.set_resource_container(2, worn, fresh), "a bag worn into slot 25 after the join");
    const auto opened = pb.resource_containers_update();
    bool seen = false;
    const auto opened_list = opened ? stack_list_in(pb, *opened, fresh, seen) : std::nullopt;
    CHECK(opened && seen && opened_list && opened_list->elements.size() == 1 && tag_of(&opened_list->elements[0]) && tag_of(&opened_list->elements[0])->name.text == "Artisanship.Gathering.Lumberjacking" &&
              at(&opened_list->elements[0], 3) && *at(&opened_list->elements[0], 3) == Value::f32(42.0f),
          "the new component is sent in full with its list: Artisanship.Gathering.Lumberjacking +42");
    CHECK(pb.set_resource_container(2, bs::ResourceBagSetup{}, FIntrepidNetworkGUID{}), "the bag taken off again");
    const auto closed = pb.resource_containers_update();
    seen = false;
    const auto closed_list = closed ? stack_list_in(pb, *closed, fresh, seen) : std::nullopt;
    CHECK(closed && seen && closed_list && closed_list->elements.empty(), "the component it leaves behind is sent an empty list: a container with no bag has none");
}

/// The StorageMaxStackSizeModifiers a chain's block of a warehouse tab's component carries: nullopt when the chain has no block of it or the block holds no such list.
static std::optional<ArrayValue> tab_stack_list_in(const PlayerBootstrap& pb, const Send& send, const FIntrepidNetworkGUID& object, bool& seen) {
    static const schema::ClassSchema* cls = gen::find_class_schema("UWarehouseResourceStorageComponent");
    const Decoded d = decode(pb, send);
    std::optional<ArrayValue> out;
    for (const Block& b : d.blocks) {
        if (!(b.object == object)) continue;
        seen = true;
        if (const Value* v = cls ? value_of(b, *cls, "StorageMaxStackSizeModifiers") : nullptr) {
            if (const ArrayValue* a = v->get_if<ArrayValue>()) out = *a;
        }
    }
    return out;
}

static void test_warehouse_tab_stack_modifiers() {
    std::printf("bigger stacks: a specialized warehouse tab's list is the first state of its component\n");
    PlayerBootstrap pb(captured_setup(), bs::GameStateMode::Tier2);
    CHECK(pb.ok(), "a bootstrap builds");
    const auto seq = sequence_of(pb);
    if (!seq) return;
    const bs::SessionGuids& g = pb.setup().guids;
    const auto tab_of = [&](uint64_t id, int32_t index, std::vector<aoc::worldd::items::StackMod> mods) {
        bs::WarehouseComponent c;
        c.kind = bs::WarehouseComponent::Kind::MaterialTab;
        c.guid = guid(id, g.player_state.ServerId, g.player_state.Randomizer);
        c.node = 108646121231993ll;
        c.record = 6064631901460365316ll;
        c.index = index;
        c.read_only = false;
        c.listed = true;
        c.stack_mods = std::move(mods);
        return c;
    };
    const bs::WarehouseComponent mining = tab_of(10341800, 1, {{"Artisanship.Gathering.Mining", 0, 23.0f}});
    const bs::WarehouseComponent plain = tab_of(10341801, 2, {});
    const bs::WarehouseComponent mixed = tab_of(10341802, 3, {{"Artisanship.Gathering.Lumberjacking", 0, 23.0f}, {"Artisanship.Processing", 1, 2.5f}});
    CHECK(pb.set_warehouse_components({mining, plain, mixed}), "three tab components are set: one with a list, one without, one with two");
    const auto sent = pb.warehouse_update();
    CHECK(sent.has_value(), "the update is built");
    if (!sent) return;
    bool seen_mining = false, seen_plain = false, seen_mixed = false;
    const auto list = tab_stack_list_in(pb, *sent, mining.guid, seen_mining);
    const auto none = tab_stack_list_in(pb, *sent, plain.guid, seen_plain);
    const auto both = tab_stack_list_in(pb, *sent, mixed.guid, seen_mixed);
    const auto tag_of = [](const ElementState& e) -> const GameplayTag* {
        const auto it = e.values.find(1);
        return it == e.values.end() ? nullptr : it->second.get_if<GameplayTag>();
    };
    const auto at = [](const ElementState& e, uint16_t handle) -> const Value* {
        const auto it = e.values.find(handle);
        return it == e.values.end() ? nullptr : &it->second;
    };
    CHECK(seen_mining && list && list->elements.size() == 1 && tag_of(list->elements[0]) && tag_of(list->elements[0])->name.text == "Artisanship.Gathering.Mining" && at(list->elements[0], 2) &&
              *at(list->elements[0], 2) == Value::u64(0) && at(list->elements[0], 3) && *at(list->elements[0], 3) == Value::f32(23.0f),
          "the Mining tab's component is sent with one modifier as decoded from the chain: Artisanship.Gathering.Mining, Add, 23");
    CHECK(seen_plain && !none, "the component of a tab with no list is sent and carries none (an empty list is the default and is not sent)");
    CHECK(seen_mixed && both && both->elements.size() == 2 && tag_of(both->elements[0]) && tag_of(both->elements[0])->name.text == "Artisanship.Gathering.Lumberjacking" && tag_of(both->elements[1]) &&
              tag_of(both->elements[1])->name.text == "Artisanship.Processing" && at(both->elements[1], 2) && *at(both->elements[1], 2) == Value::u64(1) && at(both->elements[1], 3) &&
              *at(both->elements[1], 3) == Value::f32(2.5f),
          "a tab with two modifiers carries both, in order, with their actions and values");
}

static void test_guild_war_alignments_multi_war() {
    std::printf("Guild war alignments: group >=2 instigator + recipient wars into unique AlignmentContainer keys\n");
    PlayerBootstrap pb = captured_bootstrap(bs::GameStateMode::Tier2);
    bs::GuildWire wire;
    wire.guid = {0x1111u, 0x2222u, 0x3333u, 0x4444u};
    wire.name = "Multi War Guild";
    wire.ranks = {{"Guild Leader", (1ull << 35) - 1}, {"Officer", 0x7ffcfc7full}, {"Member", 0x65006014ull}};
    wire.level = 1;
    wire.capacity = 50;
    wire.level_cap = 10;
    wire.self.guid = {0x9999u, 0u, 0u, 1u};
    wire.self.name = "cyb";
    wire.self.guild_guid = wire.guid;
    wire.self.online = true;
    wire.members = {wire.self};
    wire.war_alignments = {
        {{0x57415201u, 0, 1, 1}, true},
        {{0x57415201u, 0, 2, 2}, true},
        {{0x57415201u, 0, 3, 3}, false},
    };
    CHECK(pb.set_guild(wire), "PlayerBootstrap accepts GuildWire with 3 multi-war alignments");
    const auto seq = sequence_of(pb);
    CHECK(seq.has_value(), "join_sequence builds before guild_open");
    if (!seq) return;

    const auto open = pb.guild_open();
    CHECK(open.has_value(), "guild_open builds with 2 instigator + 1 recipient active wars");
    if (!open) return;
    const Decoded d = decode(pb, *open);
    CHECK(all_read(d), "guild_open with 3 guild war alignments decodes cleanly on the wire");

    const Subobject* al = pb.pawn().find(pb.setup().guids.alignment);
    const AlignmentContainer* decoded_ac = nullptr;
    for (const Block& b : d.blocks) {
        if (b.is_actor || !al || b.object.ObjectId != al->guid.ObjectId) continue;
        if (const Value* v = value_of(b, *al->obj.schema, "Alignments")) decoded_ac = v->get_if<AlignmentContainer>();
    }
    const auto count_key = [](const AlignmentContainer& c, uint64_t k, size_t& out_guids) {
        size_t n = 0;
        out_guids = 0;
        for (const auto& inst : c.instances) {
            if (inst.key == k) {
                ++n;
                out_guids += inst.guids.size();
            }
        }
        return n;
    };
    size_t inst_guids = 0, rec_guids = 0;
    CHECK(decoded_ac && struct_accepts("FAlignmentContainer", Value(*decoded_ac)) &&
              count_key(*decoded_ac, bs::kAlignmentGuildWarInstigator, inst_guids) == 1 && inst_guids == 2 &&
              count_key(*decoded_ac, bs::kAlignmentGuildWarRecipient, rec_guids) == 1 && rec_guids == 1,
          "decoded Alignments satisfies FAlignmentContainer codec with 1 Instigator entry (2 GUIDs) + 1 Recipient entry (1 GUID)");

    const std::vector<bs::GuildWarAlignment> dup = {
        {{0x57415201u, 0, 1, 1}, true},
        {{0x57415201u, 0, 1, 1}, true},
        {{0x57415201u, 0, 2, 2}, true},
        {{0x57415201u, 0, 3, 3}, false},
    };
    CHECK(pb.set_guild_war_alignments(dup), "duplicate war GUIDs deduplicate cleanly in set_guild_war_alignments");
    const Value* held = al ? al->obj.state.get(*al->obj.schema, "Alignments") : nullptr;
    const auto* ac = held ? held->get_if<AlignmentContainer>() : nullptr;
    CHECK(ac && struct_accepts("FAlignmentContainer", Value(*ac)) &&
              count_key(*ac, bs::kAlignmentGuildWarInstigator, inst_guids) == 1 && inst_guids == 2 &&
              count_key(*ac, bs::kAlignmentGuildWarRecipient, rec_guids) == 1 && rec_guids == 1,
          "deduplicated Alignments passes FAlignmentContainer codec with 2 instigator + 1 recipient GUIDs");

    CHECK(pb.set_guild_war_alignments({}), "clearing war alignments succeeds");
    held = al ? al->obj.state.get(*al->obj.schema, "Alignments") : nullptr;
    ac = held ? held->get_if<AlignmentContainer>() : nullptr;
    CHECK(ac && struct_accepts("FAlignmentContainer", Value(*ac)) &&
              count_key(*ac, bs::kAlignmentGuildWarInstigator, inst_guids) == 0 &&
              count_key(*ac, bs::kAlignmentGuildWarRecipient, rec_guids) == 0,
          "both GuildWar* alignment keys are removed cleanly");
}

int main() {
    test_lingering_actor();
    test_lingering_actor_of_a_creature();
    test_player_controller();
    test_game_state();
    test_load_tracker_and_pawn_open();
    test_possession();
    test_player_state();
    test_replies();
    test_sequence(bs::GameStateMode::Tier1, "Tier 1");
    test_sequence(bs::GameStateMode::Tier2, "Tier 2");
    test_sequence(bs::GameStateMode::Captured, "Captured");
    test_native_character();
    test_bag_stack_modifiers();
    test_warehouse_tab_stack_modifiers();
    test_guids_and_parts();
    test_citizen_node();   // #19 (MrJambix)
    test_vassalship_protection();
    test_world_clock_measured();
    test_world_clock_cycle();
    test_world_clock_start();
    test_world_clock_first_login();
    test_world_clock_samples();
    test_world_clock_pushes();
    test_mail_open();
    test_mail_headers();
    test_mail_data();
    test_mail_claims();
    test_mail_status();
    test_mail_unread();
    test_mail_refusals();
    test_mail_twice();
    test_guild_war_alignments_multi_war();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
