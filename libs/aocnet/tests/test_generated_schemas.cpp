// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  libs/aocnet/tests/test_generated_schemas.cpp
//
//  The generated class schemas against every fact
//  established before them:
//    - AActor/APawn handles 1-22 as protocol/schema/actor_rep_handles.h;
//    - PC handles 19-24, 51, 52 and ENetRole's 3 bits (pkt#22, #46, #72);
//    - PC field indices as protocol/wire/possession.h and level_visibility.h;
//    - pawn field 77 ServerClientIsReadyToPhaseIn;
//    - UAoCAbilityComponent 24/28 with SerializeInt max 31;
//    - UAoCStatsComponent 3/5/6/10 with SerializeInt max 23;
//    - ULevelingComponent (plan D1, the PlayerController's XPTracker): five fast maps (fields 2-6) and three RPCs, with SerializeInt max 11;
//    - UMountComponent (mounts, stage 1): 12 commands, 11 net fields, the three export names of a mount's component and the alias MountComponent_C;
//    - UIntrepidSocialComponent (friends): the PlayerController's SocialComponent, 6 commands, 17 net fields, 11 RPCs (all mail), the friend list's and the pending requests' item layouts;
//    - AAoCStaticMeshActor and UStaticMeshComponent (City Nodes, the Wilderness camp): the goblin camps' tents, banner and totems: an actor with AActor's 18 commands and no property of its own,
//      and its mesh component, whose one property of its own, StaticMesh, is handle 18;
//  plus the invariants the replicator relies on: handle == index + 1, field
//  index == position, sorted lookup tables, RPC <-> field cross references,
//  element ranges in bounds, and the index's native / Blueprint / component
//  names.
// ============================================================================
#include "protocol/schema/generated/AActor.h"
#include "protocol/schema/generated/AAoCPlayerController.h"
#include "protocol/schema/generated/AAutonomousPlayerCharacter.h"
#include "protocol/schema/generated/APawn.h"
#include "protocol/schema/generated/APlayerCharacter.h"
#include "protocol/schema/generated/UAoCAbilityComponent.h"
#include "protocol/schema/generated/UAoCStatsComponent.h"
#include "protocol/schema/generated/ULevelingComponent.h"
#include "protocol/schema/generated/UMountComponent.h"
#include "protocol/schema/generated/UPlayerInfo.h"
#include "protocol/schema/generated/index.h"
#include "protocol/schema/actor_rep_handles.h"
#include "protocol/repl/codecs.h"
#include "protocol/wire/level_visibility.h"
#include "protocol/wire/possession.h"
#include <cstdio>
#include <cstring>
#include <string>

using namespace aoc::protocol::schema;
using namespace aoc::protocol::schema::gen;
namespace wire = aoc::protocol::wire;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

static bool same(const char* a, const char* b) { return a && b && std::strcmp(a, b) == 0; }
// Cyb : C-O-A

/// Handle `h` of `s` is `path` of `type` and `width` bits.
static bool cmd_is(const ClassSchema& s, uint32_t h, const char* path, PropType type, uint16_t width,
                   const char* struct_name = nullptr) {
    const RepCommand* c = s.command(h);
    return c && same(c->path, path) && c->type == type && c->width_bits == width &&
           (!struct_name || same(c->struct_name, struct_name));
}

static bool field_is(const ClassSchema& s, uint32_t index, const char* name, FieldKind kind) {
    const NetField* f = s.field(index);
    return f && same(f->name, name) && f->kind == kind && s.field(name) == f;
}

static void test_actor_and_pawn_handles() {
    std::printf("AActor / APawn handles (actor_rep_handles.h)\n");
    const ClassSchema& s = kAPawn;
    CHECK(kAActor.commands.size() == 18 && s.commands.size() == 22, "AActor has 18 commands, APawn 22");
    CHECK(cmd_is(s, actor_rep::AuthServerIDReplicated, "AuthServerIDReplicated", PropType::UInt32, 32), "1 AuthServerIDReplicated uint32");
    CHECK(cmd_is(s, actor_rep::bReplicateMovement, "bReplicateMovement", PropType::Bool, 1), "2 bReplicateMovement");
    CHECK(cmd_is(s, actor_rep::bHidden, "bHidden", PropType::Bool, 1), "3 bHidden");
    CHECK(cmd_is(s, actor_rep::bTearOff, "bTearOff", PropType::Bool, 1), "4 bTearOff");
    CHECK(cmd_is(s, actor_rep::bCanBeDamaged, "bCanBeDamaged", PropType::Bool, 1), "5 bCanBeDamaged");
    CHECK(cmd_is(s, actor_rep::bReplicates, "bReplicates", PropType::Bool, 1), "6 bReplicates");
    CHECK(cmd_is(s, actor_rep::ReplicatedMovement, "ReplicatedMovement", PropType::NetSerializeStruct, 0, "FRepMovement"),
          "7 ReplicatedMovement FRepMovement (NetSerialize)");
    CHECK(cmd_is(s, actor_rep::RemoteRole, "RemoteRole", PropType::Enum, 3), "8 RemoteRole enum, 3 bits");
    CHECK(cmd_is(s, 9, "AttachmentReplication.AttachParent", PropType::Object, 128), "9 AttachmentReplication.AttachParent");
    CHECK(cmd_is(s, 10, "AttachmentReplication.LocationOffset", PropType::NetSerializeStruct, 0, "FVector_NetQuantize100"),
          "10 AttachmentReplication.LocationOffset");
    CHECK(cmd_is(s, 11, "AttachmentReplication.RelativeScale3D", PropType::NetSerializeStruct, 0, "FVector_NetQuantize100"),
          "11 AttachmentReplication.RelativeScale3D");
    CHECK(cmd_is(s, 12, "AttachmentReplication.RotationOffset", PropType::NetSerializeStruct, 0, "FRotator"),
          "12 AttachmentReplication.RotationOffset");
    CHECK(cmd_is(s, 13, "AttachmentReplication.AttachSocket", PropType::Name, 0), "13 AttachmentReplication.AttachSocket");
    CHECK(cmd_is(s, 14, "AttachmentReplication.AttachComponent", PropType::Object, 128), "14 AttachmentReplication.AttachComponent");
    CHECK(cmd_is(s, actor_rep::Owner, "Owner", PropType::Object, 128), "15 Owner");
    CHECK(cmd_is(s, actor_rep::Role, "Role", PropType::Enum, 3), "16 Role enum, 3 bits");
    CHECK(cmd_is(s, actor_rep::NetDormancy, "NetDormancy", PropType::Enum, 3), "17 NetDormancy");
    CHECK(cmd_is(s, actor_rep::Instigator, "Instigator", PropType::Object, 128), "18 Instigator");
    CHECK(cmd_is(s, pawn_rep::RemoteViewPitch16, "RemoteViewPitch16", PropType::UInt16, 16), "19 RemoteViewPitch16 uint16");
    CHECK(cmd_is(s, pawn_rep::RemoteViewPitch, "RemoteViewPitch", PropType::UInt8, 8), "20 RemoteViewPitch uint8");
    CHECK(cmd_is(s, pawn_rep::PlayerState, "PlayerState", PropType::Object, 128), "21 PlayerState");
    CHECK(cmd_is(s, pawn_rep::Controller, "Controller", PropType::Object, 128), "22 Controller");
    const RepCommand* role = s.command(actor_rep::Role);
    CHECK(role && same(role->enum_name, "ENetRole") && role->width_bits == kNetRoleBits, "ENetRole is 3 bits (kNetRoleBits)");
    CHECK(s.command("AttachmentReplication.AttachSocket") == s.command(13u), "lookup by path finds handle 13");
    CHECK(kAPawn.first_own_handle == 19 && kAPawn.first_own_field == 13, "APawn's own entries start at handle 19 / field 13");
    CHECK(same(kAPawn.super_name, "AActor") && kAPawn.is_actor, "APawn's super is AActor");
}

static void test_player_controller() {
    std::printf("AAoCPlayerController handles and fields (pkt#22, #46, #72, possession.h)\n");
    const ClassSchema& s = kAAoCPlayerController;
    CHECK(cmd_is(s, pc_rep::PlayerState, "PlayerState", PropType::Object, 128), "19 PlayerState");
    CHECK(cmd_is(s, pc_rep::Pawn, "Pawn", PropType::Object, 128), "20 Pawn");
    CHECK(cmd_is(s, pc_rep::TargetViewRotation, "TargetViewRotation", PropType::NetSerializeStruct, 0, "FRotator"),
          "21 TargetViewRotation FRotator (NetSerialize)");
    CHECK(cmd_is(s, pc_rep::SpawnLocation, "SpawnLocation", PropType::NetSerializeStruct, 192, "FVector"),
          "22 SpawnLocation FVector: one NetSerialize command of three doubles (192 bits)");
    CHECK(cmd_is(s, 23, "bRegisteredForDamageMeter", PropType::Bool, 1), "23 bRegisteredForDamageMeter");
    CHECK(cmd_is(s, pc_rep::CaravanLaunchNode, "CaravanLaunchNode", PropType::Int64, 64), "24 CaravanLaunchNode int64");
    CHECK(cmd_is(s, pc_rep::CharacterLoadTracker, "CharacterLoadTracker", PropType::NetSerializeStruct, 0, "FCharacterLoadTracker"),
          "51 CharacterLoadTracker (NetSerialize)");
    CHECK(cmd_is(s, pc_rep::SummonCooldownTimer, "SummonCooldownTimer", PropType::Float, 32), "52 SummonCooldownTimer float");
    CHECK(s.commands.size() == 170 && s.first_own_handle == 23, "170 commands, own from 23");
    // ETabTargetMethod has enumerators 0..3 and no MAX: UEnum::SetEnums adds
    // ETabTargetMethod_MAX = 4, so the enum takes 3 bits (pkt#620's settings
    // block only decodes to its last bit with 3).
    CHECK(cmd_is(s, 102, "CharacterInGameSettings.CombatSettings.Targeting.TabTarget.TabTargetMethod", PropType::Enum, 3),
          "102 TabTargetMethod: 3 bits from the implicit _MAX entry");
    // FVector2D has a NetSerializer (two doubles), so AAoCGameStateBase's
    // AutoFollowDistanceRange is one command; with it flattened the GameState
    // open (pkt#28) stopped decoding at its FText neighbours.
    const ClassSchema* gs = find_class_schema("AAoCGameStateBase");
    CHECK(gs && cmd_is(*gs, 153, "CombatSettings.AutoFollow.AutoFollowDistanceRange", PropType::NetSerializeStruct, 128, "FVector2D") &&
          gs->commands.size() == 179 && gs->num_fields() == 35,
          "GameState 153 AutoFollowDistanceRange FVector2D (128 bits); 179 commands, 35 fields");

    CHECK(field_is(s, wire::kPcFieldIdx_ClientRestart, "ClientRestart", FieldKind::Function), "field 45 ClientRestart");
    CHECK(field_is(s, wire::kPcFieldIdx_ClientRetryClientRestart, "ClientRetryClientRestart", FieldKind::Function),
          "field 46 ClientRetryClientRestart");
    CHECK(field_is(s, wire::kPcFieldIdx_ClientSetHUD, "ClientSetHUD", FieldKind::Function), "field 53 ClientSetHUD");
    CHECK(field_is(s, wire::kPcFieldIdx_ServerAcknowledgePossession, "ServerAcknowledgePossession", FieldKind::Function),
          "field 73 ServerAcknowledgePossession");
    CHECK(field_is(s, wire::kPcFieldIdx_ServerCheckClientPossession, "ServerCheckClientPossession", FieldKind::Function),
          "field 77 ServerCheckClientPossession");
    CHECK(field_is(s, wire::kPcFieldIdx_ServerCheckClientPossessionReliable, "ServerCheckClientPossessionReliable",
                   FieldKind::Function), "field 78 ServerCheckClientPossessionReliable");
    CHECK(field_is(s, wire::kPcFieldIdx_ClientAckUpdateLevelVisibility, "ClientAckUpdateLevelVisibility", FieldKind::Function),
          "field 21 ClientAckUpdateLevelVisibility");
    CHECK(field_is(s, wire::kPcFieldIdx_ServerUpdateLevelVisibility, "ServerUpdateLevelVisibility", FieldKind::Function),
          "field 92 ServerUpdateLevelVisibility");
    CHECK(field_is(s, wire::kPcFieldIdx_ServerUpdateMultipleLevelsVisibility, "ServerUpdateMultipleLevelsVisibility",
                   FieldKind::Function), "field 93 ServerUpdateMultipleLevelsVisibility");
    // AActor 13 properties, AController 2 + 2 RPCs, APlayerController 2: its RPCs start at 19.
    CHECK(field_is(s, 19, "BroadcastRPC", FieldKind::Function) && same(s.field(19u)->owner, "APlayerController"),
          "APlayerController's first RPC is field 19");
    CHECK(field_is(s, 15, "ClientSetLocation", FieldKind::Function) && field_is(s, 16, "ClientSetRotation", FieldKind::Function),
          "AController's RPCs are fields 15 and 16 (after its PlayerState / Pawn at 13, 14)");
    CHECK(field_is(s, 17, "TargetViewRotation", FieldKind::Property) && field_is(s, 18, "SpawnLocation", FieldKind::Property),
          "APlayerController's properties are fields 17 and 18");
    CHECK(field_is(s, 13, "PlayerState", FieldKind::Property) && s.field(13u)->handle == pc_rep::PlayerState,
          "property field 13 PlayerState -> handle 19");
    CHECK(field_is(s, 107, "CharacterLoadTracker", FieldKind::Property) && s.field(107u)->handle == 51,
          "property field 107 CharacterLoadTracker -> handle 51");
// ~ C-O-A - Cyb ~

    // The native class has 1025 fields; AoCPlayerControllerBP_C adds six
    // replicated Blueprint events (cooked package, bp_class_props.py) sorted
    // by name after them: 1031 fields, SerializeInt(field, 1032).
    // possession.h's 1025 gives the same bit count for every field from 8 up,
    // and fields 0..12 are AActor's properties, never in a field loop.
    CHECK(s.num_fields() == 1025 && s.field_max() == 1026, "native: 1025 net fields");
    const ClassSchema* bp = find_class_schema("AoCPlayerControllerBP_C");
    CHECK(bp && same(bp->name, "AoCPlayerControllerBP_C") && same(bp->super_name, "AAoCPlayerController") &&
          bp->num_fields() == 1031 && bp->field_max() == 1032 && bp->first_own_field == 1025 &&
          bp->commands.size() == s.commands.size(),
          "AoCPlayerControllerBP_C: the native tables plus 6 fields, SerializeInt max 1032");
    CHECK(bp && field_is(*bp, 1025, "CLIENT Select Target from SERVER", FieldKind::Function) &&
          field_is(*bp, 1026, "Client_HideAllCharactersInWorld", FieldKind::Function) &&
          field_is(*bp, 1030, "TargetMember", FieldKind::Function) &&
          field_is(*bp, 45, "ClientRestart", FieldKind::Function),
          "Blueprint events are fields 1025..1030 in case-insensitive name order; native fields unchanged");
    // FBitWriter::SerializeInt stops once the bits written so far plus the
    // next mask reach the max, so 1025 and 1032 only part company where the
    // low ten bits of the field are 1..7: fields 1-7 (AActor properties,
    // never in a field loop) and the Blueprint events 1025-1031, which 1025
    // cannot encode at all.  Every native RPC keeps its width; the
    // replicator still has to use field_max() for the Blueprint events.
    bool same_bits = true, bp_differ = true;
    for (uint32_t f = 8; f < 1025; ++f)
        same_bits = same_bits && wire::detail::serialize_int_bits(f, 1032) == wire::detail::serialize_int_bits(f, wire::kPcMaxFieldIdx);
    for (uint32_t f = 1025; f < 1031; ++f)
        bp_differ = bp_differ && wire::detail::serialize_int_bits(f, 1032) != wire::detail::serialize_int_bits(f, wire::kPcMaxFieldIdx);
    CHECK(same_bits, "fields 8..1024 take the same header bits with max 1032 as with kPcMaxFieldIdx 1025");
    CHECK(bp_differ, "the Blueprint event fields 1025..1030 do not");
    const RpcSchema* hide = bp ? bp->rpc("Client_HideAllCharactersInWorld") : nullptr;
    CHECK(hide && hide->params.size() == 2 && hide->params[0].type == PropType::Bool && !hide->params[0].send_bit &&
          hide->params[1].type == PropType::DynamicArray && (hide->function_flags & kFuncNetClient),
          "Client_HideAllCharactersInWorld(bool bHide, TArray<AActor*> IgnoreActors)");

    const RpcSchema* restart = s.rpc("ClientRestart");
    CHECK(restart && restart->field_index == 45 && restart->params.size() == 1 &&
          same(restart->params[0].name, "NewPawn") && restart->params[0].type == PropType::Object &&
          restart->params[0].width_bits == 128 && restart->params[0].send_bit,
          "ClientRestart(APawn* NewPawn): one object parameter with a send bit");
    const RpcSchema* check = s.rpc("ServerCheckClientPossession");
    CHECK(check && check->params.empty() && (check->function_flags & kFuncNetServer) && !(check->function_flags & kFuncNetReliable),
          "ServerCheckClientPossession(): no parameters, Server, unreliable");
    const RpcSchema* hud = s.rpc("ClientSetHUD");
    CHECK(hud && hud->params.size() == 1 && hud->params[0].type == PropType::Object, "ClientSetHUD(TSubclassOf<AHUD>): one object");
}

static void test_pawn() {
    std::printf("player pawn (AAutonomousPlayerCharacter / APlayerCharacter)\n");
    const ClassSchema& s = kAAutonomousPlayerCharacter;
    CHECK(field_is(s, 77, "ServerClientIsReadyToPhaseIn", FieldKind::Function) && same(s.field(77u)->owner, "ABaseCharacter"),
          "field 77 ServerClientIsReadyToPhaseIn (ABaseCharacter)");
    CHECK(field_is(kAPlayerCharacter, 77, "ServerClientIsReadyToPhaseIn", FieldKind::Function),
          "... also under APlayerCharacter");
    CHECK(s.commands.size() == 70 && kAPlayerCharacter.commands.size() == 70, "70 commands (AAutonomousPlayerCharacter adds none)");
    CHECK(s.num_fields() == 193 && kAPlayerCharacter.num_fields() == 193, "193 net fields (SerializeInt max 194)");
    CHECK(field_is(s, 38, "ServerMove", FieldKind::Function) && field_is(s, 42, "ServerMoveNoBase", FieldKind::Function),
          "ACharacter's ServerMove is field 38, ServerMoveNoBase 42");
    CHECK(field_is(s, 28, "ClientAckGoodMove", FieldKind::Function), "ACharacter's first RPC is field 28 (13 + 4 + 11 properties)");
    CHECK(cmd_is(s, 22, "Controller", PropType::Object, 128) && s.command(23u) && same(s.command(23u)->owner, "ACharacter"),
          "ACharacter's commands start at 23");
    // PlayerPawn_C adds four replicated Blueprint events (no variables).
    const ClassSchema* bp = find_class_schema("PlayerPawn_C");
    CHECK(bp && same(bp->name, "PlayerPawn_C") && same(bp->super_name, "AAutonomousPlayerCharacter") &&
          bp->commands.size() == 70 && bp->num_fields() == 197 && bp->field_max() == 198 && bp->first_own_field == 193,
          "PlayerPawn_C: 70 commands, 197 fields (SerializeInt max 198)");
    CHECK(bp && field_is(*bp, 193, "DialogueServerEvent", FieldKind::Function) &&
          field_is(*bp, 194, "Left Click On Hover", FieldKind::Function) &&
          field_is(*bp, 195, "StartCameraLag", FieldKind::Function) &&
          field_is(*bp, 196, "StopCameraLag", FieldKind::Function) &&
          field_is(*bp, 77, "ServerClientIsReadyToPhaseIn", FieldKind::Function),
          "Blueprint events are fields 193..196; ServerClientIsReadyToPhaseIn stays 77");
    const RpcSchema* lag = bp ? bp->rpc("StartCameraLag") : nullptr;
    CHECK(lag && lag->params.size() == 3 && lag->params[0].type == PropType::Double && lag->params[0].send_bit &&
          lag->params[1].type == PropType::Bool && !lag->params[1].send_bit,
          "StartCameraLag(double, bool, bool): send bits on the double only");
}

static void test_components() {
    std::printf("UAoCAbilityComponent / UAoCStatsComponent fields\n");
    const ClassSchema& ab = kUAoCAbilityComponent;
    CHECK(field_is(ab, 28, "ServerTriggerAbility", FieldKind::Function), "ability field 28 ServerTriggerAbility");
    CHECK(field_is(ab, 24, "ServerNotifyHeldAbilityCancelled", FieldKind::Function), "ability field 24 ServerNotifyHeldAbilityCancelled");
    CHECK(ab.num_fields() == 30 && ab.field_max() == 31, "ability: 30 net fields -> SerializeInt max 31");
    CHECK(ab.commands.size() == 6 && field_is(ab, 0, "bReplicates", FieldKind::Property) && field_is(ab, 1, "bIsActive", FieldKind::Property),
          "UActorComponent's bReplicates / bIsActive are fields 0 and 1 (handles 1 and 2)");
    const RpcSchema* trigger = ab.rpc("ServerTriggerAbility");
    CHECK(trigger && trigger->field_index == 28 && !trigger->params.empty() && (trigger->function_flags & kFuncNetServer),
          "ServerTriggerAbility has parameters and Server flags");

    const ClassSchema& st = kUAoCStatsComponent;
    CHECK(field_is(st, 3, "StatRepInt32Owner", FieldKind::Property), "stats field 3 StatRepInt32Owner");
    CHECK(field_is(st, 5, "StatRepInt32OwnerProxy", FieldKind::Property), "stats field 5 StatRepInt32OwnerProxy");
    CHECK(field_is(st, 6, "StatRepInt32EveryoneProxy", FieldKind::Property), "stats field 6 StatRepInt32EveryoneProxy");
    CHECK(field_is(st, 10, "StatRepFloatArrayEveryoneProxy", FieldKind::Property), "stats field 10 StatRepFloatArrayEveryoneProxy");
    CHECK(st.num_fields() == 22 && st.field_max() == 23, "stats: 22 net fields -> SerializeInt max 23");
    const NetField* owner = st.field(3u);
    CHECK(owner && (owner->flags & kRepCustomDelta) && (owner->flags & kRepFastArray), "StatRepInt32Owner is a fast array (custom delta)");
    const RepCommand* items = st.command(owner ? owner->handle : 0u);
    CHECK(items && items->type == PropType::DynamicArray && (items->flags & kRepFastArray) && st.elements(*items).size() > 0,
          "its first command is the Items array with element commands");
    const NetField* cc = st.field("CrowdControlState");
    CHECK(cc && cc->kind == FieldKind::Property && !(cc->flags & kRepCustomDelta) && st.command(cc->handle) &&
          std::string(st.command(cc->handle)->path).rfind("CrowdControlState.", 0) == 0,
          "CrowdControlState is a flattened struct");
}

static void test_leveling_component() {
    std::printf("ULevelingComponent (the PlayerController's XPTracker)\n");
    const ClassSchema& lv = kULevelingComponent;
    CHECK(same(lv.super_name, "UIntrepidRepKeyComponent") && !lv.is_actor && lv.commands.size() == 7 && lv.num_fields() == 10 && lv.field_max() == 11,
          "ULevelingComponent: 7 commands, 10 net fields -> SerializeInt max 11");
    CHECK(field_is(lv, 0, "bReplicates", FieldKind::Property) && field_is(lv, 1, "bIsActive", FieldKind::Property), "UActorComponent's two properties are fields 0 and 1");
    const char* maps[] = {"ExperienceFastMap", "SkillPointFastMap", "ExperienceDebtFastMap", "LevelingCertificationsFastMap", "SkillTreePurchasesFastMap"};
    bool fast = true;
    for (size_t i = 0; i < 5; ++i) {
        const NetField* f = lv.field(static_cast<uint32_t>(2 + i));
        fast = fast && f && same(f->name, maps[i]) && f->kind == FieldKind::Property && (f->flags & kRepCustomDelta) && (f->flags & kRepFastArray);
        const RepCommand* items = f ? lv.command(f->handle) : nullptr;
        fast = fast && items && items->type == PropType::DynamicArray && (items->flags & kRepFastArray) && lv.elements(*items).size() >= 4;
    }
    CHECK(fast, "fields 2 to 6 are the five fast maps (custom delta), each with an Items array whose items start with the key Guid, TypeId and Name");
    const NetField* purchases = lv.field("SkillTreePurchasesFastMap");
    const RepCommand* pitems = purchases ? lv.command(purchases->handle) : nullptr;
    const auto pelems = pitems ? lv.elements(*pitems) : std::span<const RepCommand>{};
    CHECK(pelems.size() == 4 && same(pelems[3].path, "Items.Value.IDs") && pelems[3].type == PropType::DynamicArray && lv.elements(pelems[3]).size() == 3,
          "the purchases' value is a nested array of FDesignDataObjectId (three commands)");
    const NetField* xp = lv.field("ExperienceFastMap");
    const auto xelems = xp ? lv.elements(*lv.command(xp->handle)) : std::span<const RepCommand>{};
    CHECK(xelems.size() == 4 && xelems[3].type == PropType::Int64 && lv.elements(*lv.command(lv.field("SkillPointFastMap")->handle))[3].type == PropType::UInt16,
          "an experience value is an int64 and a skill point balance a uint16");
    const RpcSchema* demote = lv.rpc("ServerDemoteCertification");
    CHECK(demote && demote->field_index == 9 && (demote->function_flags & kFuncNetServer) && demote->params.size() == 3 && same(demote->params[0].name, "InteractActorGuid") && same(demote->params[1].name, "Id") &&
              demote->params[1].type == PropType::Struct && demote->params[2].type == PropType::UInt8,
          "ServerDemoteCertification (field 9): the interact actor's FGuid, an FDesignDataObjectId and a Key byte");
    CHECK(lv.rpc("SendDeltaDataToClient") && lv.rpc("SendDeltaDataToClient")->field_index == 8 && lv.rpc("InterServerAwardXpType") &&
              lv.rpc("InterServerAwardXpType")->field_index == 7,
          "SendDeltaDataToClient is field 8 and InterServerAwardXpType field 7");
    CHECK(find_component_schema("XPTracker") == &kULevelingComponent && find_class_schema("ULevelingComponent") == &kULevelingComponent,
          "the PlayerController's component named XPTracker resolves to it");
    // plan D2, review: the actor of a lingering zone (a Bard dance's visual effect), whose retail open decodes with these handles (the retail capture, packet 302)
    const ClassSchema* le = find_class_schema("AAoCAbilityLingeringEffect");
    CHECK(le && le->is_actor && same(le->super_name, "AActor") && le->commands.size() == 32 && le->num_fields() == 21 && le->command("LingeringEffectId") &&
              le->command("LingeringEffectId")->handle == 24 && le->command("SourceRecordGuid")->handle == 25 && le->command("SourceRecordType")->handle == 26 &&
              le->command("bFadingOut") && le->command("bFadingOut")->handle == 23 && le->command("LingeringZoneInstGuid.A")->handle == 28 &&
              le->command("AttachmentReplication.AttachComponent")->handle == 14,
          "AAoCAbilityLingeringEffect: 32 commands, 21 fields; LingeringEffectGuid 19-22, bFadingOut 23, LingeringEffectId 24, SourceRecordGuid 25, SourceRecordType 26, LingeringZoneInstGuid 28-31");
}
// (C_Y_B : C.O.A)

/// plan E1, stage 1: the other actors of the living area.  The handles are the ones the retail NPC and gatherable opens decode with
/// (the retail capture, ch 21, packet 106: ReplicatedMovement H7, Controller H22, ReplicatedServerLastTransformUpdateTimeStamp H31,
/// ReplicatedMovementMode H33, CurrentMovementInput H67; UNPCInfo CreatureOwnerName H9, Level H13, AssociatedNode H21; UNPCCombatInfo bIsDead H5,
/// EliteRank H23).
static void test_npc_and_gatherable_schemas() {
    std::printf("NPC, gatherable and interactable schemas (plan E1)\n");
    const ClassSchema* npc = find_class_schema("ANPCCharacter");
    CHECK(npc && npc->is_actor && same(npc->super_name, "ABaseCharacter") && npc->commands.size() == 70 && npc->num_fields() == 91,
          "ANPCCharacter: an ABaseCharacter with 70 commands and 91 net fields (it adds none of its own)");
    CHECK(npc && npc->command("ReplicatedMovement") && npc->command("ReplicatedMovement")->handle == 7 && npc->command("Controller")->handle == 22 &&
              npc->command("ReplicatedServerLastTransformUpdateTimeStamp")->handle == 31 && npc->command("ReplicatedMovementMode")->handle == 33 &&
              npc->command("CurrentMovementInput")->handle == 67 && same(npc->command("CurrentMovementInput")->struct_name, "FPlayerMovementInput"),
          "ANPCCharacter: ReplicatedMovement 7, Controller 22, the timestamp 31, ReplicatedMovementMode 33, CurrentMovementInput 67 (FPlayerMovementInput)");
    CHECK(aoc::protocol::repl::is_known_struct("FPlayerMovementInput"), "FPlayerMovementInput has a codec");
    const ClassSchema* info = find_class_schema("UNPCInfo");
    CHECK(info && !info->is_actor && same(info->super_name, "UCharacterInfo") && info->commands.size() == 22 && info->command("CreatureOwnerName")->handle == 9 &&
              info->command("Level")->handle == 13 && info->command("AssociatedNode")->handle == 21 && info->command("NPCDefinitionGuid")->handle == 22 &&
              info->command("CharacterGuid.D")->handle == 6,
          "UNPCInfo: 22 commands; CharacterGuid 3-6, CreatureOwnerName 9, Level 13, AssociatedNode 21, NPCDefinitionGuid 22");
    const ClassSchema* combat = find_class_schema("UNPCCombatInfo");
    CHECK(combat && same(combat->super_name, "UCharacterCombatInfo") && combat->commands.size() == 25 && combat->command("bIsDead")->handle == 5 &&
              combat->command("EliteRank")->handle == 23 && combat->command("StateTreeBehaviorState")->handle == 24 && combat->command("bInCombat")->handle == 16,
          "UNPCCombatInfo: 25 commands; bIsDead 5, bInCombat 16, EliteRank 23, StateTreeBehaviorState 24");
    const ClassSchema* look = find_class_schema("UNPCAppearanceComponent");
    CHECK(look && same(look->super_name, "UCharacterAppearanceComponent") && look->commands.size() == 12 && look->command("CharacterCustomization")->handle == 7 &&
              look->command("NPCAppearanceId.Guid")->handle == 9 && look->command("NPCDefinitionGuid")->handle == 12,
          "UNPCAppearanceComponent: 12 commands; CharacterCustomization 7, NPCAppearanceId 9-11, NPCDefinitionGuid 12");
    const ClassSchema* second = find_class_schema("UNPCSecondaryInfo");
    CHECK(second && same(second->super_name, "UCharacterSecondaryInfo") && second->commands.size() == 35 && second->command("PetSpawnerEffectId")->handle == 11 &&
              second->command("CreatureOwnerGuid.A")->handle == 22 && second->command("PopInstanceId")->handle == 34 && second->command("PopAssetId")->handle == 35,
          "UNPCSecondaryInfo (the subobject every NPC calls InteractInfo): 35 commands; PetSpawnerEffectId 11, CreatureOwnerGuid 22-25, PopInstanceId 34, PopAssetId 35");
    CHECK(find_component_schema("InteractInfo") == second && find_component_schema("NPCAppearanceComponent") == look,
          "InteractInfo and NPCAppearanceComponent resolve by their export names");
    const ClassSchema* inter = find_class_schema("UInteractableComponent");
    CHECK(inter && same(inter->super_name, "UIntrepidRepKeyComponent") && inter->commands.size() == 17 && inter->num_fields() == 19 && inter->command("ComponentDefId.Guid")->handle == 5 &&
              inter->command("InteractVisibleStateMap.Items") && inter->rpc("ServerInteractWithInteractableComponent") == nullptr,
          "UInteractableComponent: 17 commands, 19 net fields; ComponentDefId 5-7 (the vendor, mount and gatherable interaction)");
    CHECK(find_component_schema("InteractableComponent") == inter, "InteractableComponent resolves by its export name");
    const ClassSchema* plot = find_class_schema("UAoCNodePlotComponent");
    CHECK(plot && plot->commands.size() == 9 && plot->command("NodeRecordGuid")->handle == 3 && plot->command("BuildingRecordGuid")->handle == 5 &&
              plot->command("ConstructionProgress.EndProgress")->handle == 9 && find_component_schema("AoCNodePlot") == plot,
          "UAoCNodePlotComponent (a vendor's AoCNodePlot): 9 commands; NodeRecordGuid 3, PlotRecordGuid 4, BuildingRecordGuid 5, ConstructionProgress 6-9");
    const ClassSchema* gather = find_class_schema("AGatherableActor");
    CHECK(gather && gather->is_actor && same(gather->super_name, "AActor") && gather->commands.size() == 28 && gather->command("GatherableActorDef.Guid")->handle == 20 &&
              gather->command("GatherableGuid.A")->handle == 23 && gather->command("bGathered")->handle == 27 && gather->command("bSuppressed")->handle == 28,
          "AGatherableActor: 28 commands; GatherableActorDef 20-22, GatherableGuid 23-26, bGathered 27, bSuppressed 28");
    // Nodes 1, stage 3a: a town's replicator (96 retail opens; the payload is protocol/repl/node_layout.h)
    const ClassSchema* nl = find_class_schema("ANodeLayoutReplicator");
    const NetField* nlf = nl ? nl->field("LayoutAssetSetGuids") : nullptr;
    CHECK(nl && nl->is_actor && same(nl->super_name, "AActor") && nl->commands.size() == 25 && nl->num_fields() == 15 && nl->first_own_handle == 19 && nl->first_own_field == 13 &&
              nl->command("NodeGuid") && nl->command("NodeGuid")->handle == 25 && nl->command("NodeGuid")->type == PropType::Int64 && nl->command("LayoutAssetSetGuids.PlotChangeVersion")->handle == 24,
          "ANodeLayoutReplicator: 25 commands, 15 net fields; LayoutAssetSetGuids from handle 19 (Items, NodeLevel, NodeCulture, NodeSeason, NodeGameplayTags, PlotChangeVersion), NodeGuid 25");
    CHECK(nlf && (nlf->flags & kRepCustomDelta) && (nlf->flags & kRepFastArray) && (nlf->flags & kRepNotify) && nlf->handle == 19 && nl->elements(*nl->command(19)).size() == 7 &&
              same(nl->elements(*nl->command(19))[4].struct_name, "FQuat") && nl->elements(*nl->command(19))[0].width_bits == 64,
          "LayoutAssetSetGuids is a custom-delta fast array with a repnotify; its item is OwnerGuid, OwnerSecondaryId, OwnerArrayIndex, AssetSetRecordGuid and a transform (FQuat, FVector, FVector)");
}

/// Mounts, stage 1: the MountComponent of a summoned mount.  The retail opens of a ground, a flying and an aquatic mount export it
/// as GroundMountComponent, FlyingMountComponent and AquaticMountComponent, all of the Blueprint class MountComponent_C, which adds no replicated variable.
static void test_mount_component() {
    std::printf("UMountComponent (the MountComponent of a summoned mount, mounts stage 1)\n");
    const ClassSchema& m = kUMountComponent;
    CHECK(same(m.super_name, "UIntrepidRepKeyComponent") && !m.is_actor && m.commands.size() == 12 && m.num_fields() == 11 && m.field_max() == 12,
          "UMountComponent: 12 commands, 11 net fields -> SerializeInt max 12");
    CHECK(cmd_is(m, 3, "bIsPerformingSpecialAction", PropType::Bool, 1) && cmd_is(m, 4, "OriginalMountClass", PropType::Object, 128) &&
              cmd_is(m, 5, "ItemInstanceGuid.A", PropType::Int32, 32) && cmd_is(m, 8, "ItemInstanceGuid.D", PropType::Int32, 32) &&
              cmd_is(m, 9, "bIsDesummoning", PropType::Bool, 1) && cmd_is(m, 10, "bIsSummoning", PropType::Bool, 1) &&
              cmd_is(m, 11, "DissolveTimer", PropType::Float, 32) && cmd_is(m, 12, "MuleStorageState", PropType::Enum, 2),
          "handles: bIsPerformingSpecialAction 3, OriginalMountClass 4, ItemInstanceGuid 5-8, bIsDesummoning 9, bIsSummoning 10, DissolveTimer 11, MuleStorageState 12 (2 bits)");
    CHECK(field_is(m, 0, "bReplicates", FieldKind::Property) && field_is(m, 1, "bIsActive", FieldKind::Property) && field_is(m, 4, "ItemInstanceGuid", FieldKind::Property) &&
              field_is(m, 6, "bIsSummoning", FieldKind::Property) && field_is(m, 9, "InterServerDesummon", FieldKind::Function) &&
              field_is(m, 10, "ServerMountSpecialAction", FieldKind::Function),
          "fields: ItemInstanceGuid 4, bIsSummoning 6, then the two RPCs, InterServerDesummon 9 and ServerMountSpecialAction 10");
    const RpcSchema* desummon = m.rpc("InterServerDesummon");
    const RpcSchema* special = m.rpc("ServerMountSpecialAction");
    CHECK(desummon && desummon->field_index == 9 && (desummon->function_flags & kFuncNet) && desummon->params.size() == 1 && same(desummon->params[0].name, "bForced") &&
              desummon->params[0].type == PropType::Bool && special && special->field_index == 10 && (special->function_flags & kFuncNetServer) && special->params.empty(),
          "InterServerDesummon(bForced) and the client's ServerMountSpecialAction()");
    CHECK(find_component_schema("GroundMountComponent") == &m && find_component_schema("FlyingMountComponent") == &m && find_component_schema("AquaticMountComponent") == &m,
          "the three export names of a mount's component resolve to it");
    CHECK(find_class_schema("UMountComponent") == &m && find_class_schema("MountComponent_C") == &m,
          "the Blueprint class MountComponent_C is an alias of the native class (no header of its own)");
    bool listed = false;
    for (const ClassSchema* s : all_class_schemas()) listed = listed || s == &m;
    CHECK(listed, "UMountComponent is among all_class_schemas()");
}
// (C-O-A | C.Y.B)

/// The element command `i` of an array's element span: its handle (restarts at 1 in each array), path, type and width.
static bool elem_is(std::span<const RepCommand> e, size_t i, const char* path, PropType type, uint16_t width) {
    return i < e.size() && e[i].handle == i + 1 && same(e[i].path, path) && e[i].type == type && e[i].width_bits == width;
}

/// Friends: the PlayerController's SocialComponent.  Its two fast arrays carry the friend list and the pending requests; the component's own
/// RPCs are all mail (the friend calls are the PlayerController's).  The retail captures export the component under the name SocialComponent.
static void test_social_component() {
    std::printf("UIntrepidSocialComponent (the PlayerController's SocialComponent, friends)\n");
    const ClassSchema* sc = find_component_schema("SocialComponent");
    CHECK(sc != nullptr, "SocialComponent resolves by its export name");
    if (!sc) return;
    const ClassSchema& s = *sc;
    CHECK(find_class_schema("UIntrepidSocialComponent") == &s && same(s.name, "UIntrepidSocialComponent") && same(s.super_name, "UIntrepidRepKeyComponent") && !s.is_actor,
          "UIntrepidSocialComponent by its class name too: a component class on UIntrepidRepKeyComponent");
    CHECK(s.commands.size() == 6 && s.num_fields() == 17 && s.field_max() == 18 && s.rpcs.size() == 11 && s.element_commands.size() == 35,
          "6 commands, 17 net fields (SerializeInt max 18), 11 RPCs, 35 element commands");
    CHECK(cmd_is(s, 1, "bReplicates", PropType::Bool, 1) && cmd_is(s, 2, "bIsActive", PropType::Bool, 1) &&
              cmd_is(s, 3, "FriendsList.Items", PropType::DynamicArray, 0) && cmd_is(s, 4, "PendingFriendRequests.Items", PropType::DynamicArray, 0) &&
              cmd_is(s, 5, "PlayerStatsReplication.Items", PropType::DynamicArray, 0) && cmd_is(s, 6, "NumUnreadMail", PropType::Int32, 32),
          "handles: 3 FriendsList, 4 PendingFriendRequests, 5 PlayerStatsReplication, 6 NumUnreadMail (a 32-bit integer)");
    CHECK(s.command(3)->flags == (kRepCustomDelta | kRepFastArray) && s.command(4)->flags == (kRepCustomDelta | kRepFastArray) &&
              s.command(5)->flags == (kRepCustomDelta | kRepFastArray | kRepNotify) && s.command(6)->flags == kRepNotify,
          "the two friend arrays are custom-delta fast arrays; PlayerStatsReplication adds a repnotify; NumUnreadMail is a plain repnotify integer");
    CHECK(field_is(s, 2, "FriendsList", FieldKind::Property) && s.field(2)->handle == 3 && field_is(s, 3, "PendingFriendRequests", FieldKind::Property) &&
              s.field(3)->handle == 4 && field_is(s, 4, "PlayerStatsReplication", FieldKind::Property) && field_is(s, 5, "NumUnreadMail", FieldKind::Property) &&
              s.field(5)->handle == 6,
          "fields: FriendsList 2, PendingFriendRequests 3, PlayerStatsReplication 4, NumUnreadMail 5");

    // The friend list's item: 12 element commands (the friend's character guid, name, level, class and subclass, guild, online, last online, still a friend).
    const auto friends = s.elements(*s.command(3));
    CHECK(friends.size() == 12 &&
              elem_is(friends, 0, "Items.FriendData.CharacterGuid.A", PropType::Int32, 32) && elem_is(friends, 3, "Items.FriendData.CharacterGuid.D", PropType::Int32, 32) &&
              elem_is(friends, 4, "Items.FriendData.CharacterName", PropType::Str, 0) && elem_is(friends, 5, "Items.FriendData.CharacterLevel", PropType::Int32, 32) &&
              elem_is(friends, 6, "Items.FriendData.Archetype", PropType::Enum, 5) && elem_is(friends, 7, "Items.FriendData.SubArchetype", PropType::Enum, 5) &&
              elem_is(friends, 8, "Items.FriendData.GuildName", PropType::Str, 0) && elem_is(friends, 9, "Items.FriendData.bIsOnline", PropType::Bool, 1) &&
              elem_is(friends, 10, "Items.FriendData.LastOnlineTimestamp", PropType::Int64, 64) && elem_is(friends, 11, "Items.FriendData.bIsStillFriend", PropType::Bool, 1),
          "FriendsList item: guid 4x32, name (string), level 32, class 5, subclass 5, guild (string), online 1, last online 64, still a friend 1 (12 commands)");
    CHECK(friends.size() == 12 && same(friends[6].enum_name, "ECharacterClass") && same(friends[7].enum_name, "ECharacterClass") &&
              elem_is(friends, 1, "Items.FriendData.CharacterGuid.B", PropType::Int32, 32) && elem_is(friends, 2, "Items.FriendData.CharacterGuid.C", PropType::Int32, 32),
          "both class fields are ECharacterClass (5 bits)");

    // The pending request's item: 10 element commands (the sender's guid and name, the recipient's guid, when the request expires).
    const auto pending = s.elements(*s.command(4));
    CHECK(pending.size() == 10 &&
              elem_is(pending, 0, "Items.FriendRequest.SenderCharacterGuid.A", PropType::Int32, 32) && elem_is(pending, 3, "Items.FriendRequest.SenderCharacterGuid.D", PropType::Int32, 32) &&
              elem_is(pending, 4, "Items.FriendRequest.SenderCharacterName", PropType::Str, 0) &&
              elem_is(pending, 5, "Items.FriendRequest.RecipientCharacterGuid.A", PropType::Int32, 32) && elem_is(pending, 8, "Items.FriendRequest.RecipientCharacterGuid.D", PropType::Int32, 32) &&
              elem_is(pending, 9, "Items.FriendRequest.RequestExpiresTimestamp", PropType::Int64, 64),
          "PendingFriendRequests item: sender guid 4x32, sender name (string), recipient guid 4x32, expiry 64 (10 commands)");
    CHECK(s.elements(*s.command(5)).size() == 13 && friends.size() + pending.size() + s.elements(*s.command(5)).size() == s.element_commands.size(),
          "PlayerStatsReplication's item is the other 13 element commands (the party frame's channel, not friends)");

    // The component's RPCs are the mail ones: fields 6-16, sorted by name.
    CHECK(field_is(s, 6, "ClientClaimMailCurrency", FieldKind::Function) && field_is(s, 8, "ClientGetMailData", FieldKind::Function) &&
              field_is(s, 10, "ServerBulkUpdateMailStatus", FieldKind::Function) && field_is(s, 15, "ServerRefreshMailHeaders", FieldKind::Function) &&
              field_is(s, 16, "ServerUpdateMailStatus", FieldKind::Function),
          "RPC fields 6-16: ClientClaimMailCurrency ... ServerUpdateMailStatus (all mail, no friend call)");
    const RpcSchema* refresh = s.rpc("ServerRefreshMailHeaders");
    const RpcSchema* bulk = s.rpc("ServerBulkUpdateMailStatus");
    const RpcSchema* claim = s.rpc("ServerClaimMailItem");
    CHECK(refresh && refresh->params.size() == 1 && same(refresh->params[0].name, "MailboxGuid") &&
              bulk && bulk->params.size() == 3 && same(bulk->params[1].name, "MailGuids") && bulk->params[1].type == PropType::DynamicArray && same(bulk->params[2].name, "Status") &&
              claim && claim->params.size() == 3 && same(claim->params[2].name, "MailItemIndex") && claim->params[2].type == PropType::Int32,
          "ServerRefreshMailHeaders(MailboxGuid); ServerBulkUpdateMailStatus(MailboxGuid, MailGuids[], Status); ServerClaimMailItem(MailboxGuid, MailGuid, MailItemIndex)");
    bool listed = false;
    for (const ClassSchema* c : all_class_schemas()) listed = listed || c == &s;
    CHECK(listed, "UIntrepidSocialComponent is among all_class_schemas()");
}

// Guilds (social, step 9): the pawn's UIntrepidGuildComponent.  Five of its eight properties are replicated: the pawn's guild name (the nameplate), the roster's
// data (a NetSerialize struct), the member's own row, the wars and the join cooldown.  Every guild call is on this component.
static void test_guild_component() {
    std::printf("UIntrepidGuildComponent (the pawn's GuildComponent, the guild)\n");
    const ClassSchema* gc = find_component_schema("GuildComponent");
    CHECK(gc != nullptr, "GuildComponent resolves by its export name");
    if (!gc) return;
    const ClassSchema& s = *gc;
    CHECK(find_class_schema("UIntrepidGuildComponent") == &s && same(s.name, "UIntrepidGuildComponent") && same(s.super_name, "UIntrepidRepKeyComponent") && !s.is_actor,
          "UIntrepidGuildComponent by its class name too: a component class on UIntrepidRepKeyComponent");
    CHECK(s.commands.size() == 22 && s.num_fields() == 41 && s.field_max() == 42 && s.rpcs.size() == 34 && s.element_commands.size() == 13 && s.first_own_handle == 3 &&
              s.first_own_field == 2,
          "22 commands, 41 net fields (SerializeInt max 42), 34 RPCs, 13 element commands, its own from handle 3 and field 2");
    CHECK(cmd_is(s, 1, "bReplicates", PropType::Bool, 1) && cmd_is(s, 2, "bIsActive", PropType::Bool, 1) &&
              cmd_is(s, 3, "GuildName", PropType::Str, 0) && cmd_is(s, 4, "GuildData", PropType::NetSerializeStruct, 0) &&
              cmd_is(s, 21, "GuildWarData", PropType::DynamicArray, 0) && cmd_is(s, 22, "GuildCooldown", PropType::NetSerializeStruct, 64),
          "handles: 3 GuildName (a string), 4 GuildData (a NetSerialize struct), 21 GuildWarData (an array), 22 GuildCooldown (FDateTime, 64 bits)");
    CHECK(same(s.command(4)->struct_name, "FGuildData") && same(s.command(22)->struct_name, "FDateTime") && s.command(21)->flags == kRepNotify && s.command(4)->flags == kRepNotify,
          "GuildData's codec is FGuildData and the cooldown's FDateTime; GuildData and the war list are repnotified");
    CHECK(cmd_is(s, 5, "GuildMemberData.PersistedGuildMemberData.CharacterName", PropType::Str, 0) &&
              cmd_is(s, 6, "GuildMemberData.PersistedGuildMemberData.CharacterGuid.A", PropType::Int32, 32) &&
              cmd_is(s, 9, "GuildMemberData.PersistedGuildMemberData.CharacterGuid.D", PropType::Int32, 32) &&
              cmd_is(s, 10, "GuildMemberData.PersistedGuildMemberData.RankIndex", PropType::UInt8, 8) &&
              cmd_is(s, 11, "GuildMemberData.PersistedGuildMemberData.CharacterLevel", PropType::UInt8, 8) &&
              cmd_is(s, 12, "GuildMemberData.PersistedGuildMemberData.CharacterClass", PropType::Enum, 5) &&
              cmd_is(s, 13, "GuildMemberData.PersistedGuildMemberData.LastTimeOnlineRealTime", PropType::UInt64, 64) &&
              cmd_is(s, 14, "GuildMemberData.PersistedGuildMemberData.TimeJoinedRealTime", PropType::UInt64, 64) &&
              cmd_is(s, 15, "GuildMemberData.PersistedGuildMemberData.AssignedGroupIndex", PropType::Int8, 8) &&
              cmd_is(s, 16, "GuildMemberData.GuildGuid.A", PropType::Int32, 32) && cmd_is(s, 20, "GuildMemberData.bIsOnline", PropType::Bool, 1),
          "GuildMemberData: the member's row flattened (name, guid, rank, level, class, last online, joined, group, the guild's guid, online)");
    CHECK(same(s.command(12)->enum_name, "ECharacterClass"), "the member's class is ECharacterClass (5 bits)");
    const auto wars = s.elements(*s.command(21));
    CHECK(wars.size() == 13 && elem_is(wars, 0, "GuildWarData.WarRecordID", PropType::Int64, 64) && elem_is(wars, 9, "GuildWarData.WarGuid.A", PropType::Int32, 32) &&
              elem_is(wars, 12, "GuildWarData.WarGuid.D", PropType::Int32, 32),
          "GuildWarData's item: 13 commands (the war's record, phase, dates, names, scores and guid)");
    CHECK(field_is(s, 2, "GuildName", FieldKind::Property) && s.field(2)->handle == 3 && field_is(s, 3, "GuildData", FieldKind::Property) && s.field(3)->handle == 4 &&
              field_is(s, 4, "GuildMemberData", FieldKind::Property) && s.field(4)->handle == 5 && field_is(s, 5, "GuildWarData", FieldKind::Property) &&
              s.field(5)->handle == 21 && field_is(s, 6, "GuildCooldown", FieldKind::Property) && s.field(6)->handle == 22,
          "fields: GuildName 2, GuildData 3, GuildMemberData 4, GuildWarData 5, GuildCooldown 6");
    bool replicated = true;
    for (const char* name : {"GuildName", "GuildData", "GuildMemberData", "GuildWarData", "GuildCooldown"}) replicated = replicated && s.field(name) != nullptr;
    CHECK(replicated, "the five replicated properties are the component's net fields");

    const RpcSchema* ok = s.rpc("ClientGuildRequestSucceeded");
    const RpcSchema* failed = s.rpc("ClientGuildRequestFailed");
    const RpcSchema* timeout = s.rpc("ClientGuildRequestTimeout");
    const RpcSchema* invite = s.rpc("ClientInvitePlayerToGuild");
    CHECK(ok && ok->params.size() == 3 && same(ok->params[0].name, "RequestType") && ok->params[0].width_bits == 5 && same(ok->params[1].name, "Message") &&
              same(ok->params[2].name, "bChatMessageOnly") && ok->params[2].type == PropType::Bool && !ok->params[2].send_bit,
          "ClientGuildRequestSucceeded(RequestType (5 bits), Message, bChatMessageOnly)");
    CHECK(failed && failed->params.size() == 2 && same(failed->params[1].name, "Message") && timeout && timeout->params.empty(),
          "ClientGuildRequestFailed(RequestType, Message); ClientGuildRequestTimeout()");
    CHECK(invite && invite->params.size() == 3 && same(invite->params[2].name, "InGuildName"), "ClientInvitePlayerToGuild(GuildRequestUUID, SourceCharacterName, InGuildName)");
    const RpcSchema* create = s.rpc("ServerCreateGuild");
    const RpcSchema* kick = s.rpc("ServerKickPlayerFromGuild");
    const RpcSchema* ranks = s.rpc("ServerReassignMemberRanks");
    const RpcSchema* chat = s.rpc("ServerSendMessageToGuild");
    CHECK(create && create->params.size() == 1 && same(create->params[0].name, "InGuildName") && (create->function_flags & kFuncNetServer) != 0,
          "ServerCreateGuild(InGuildName), a server call");
    CHECK(kick && kick->params.size() == 1 && same(kick->params[0].name, "MemberGuidToKick") && kick->commands.size() == 4 && ranks && ranks->params.size() == 1 &&
              ranks->element_commands.size() == 5 && elem_is(ranks->element_commands, 4, "MemberRanksToUpdate.NewRankIndex", PropType::UInt8, 8),
          "ServerKickPlayerFromGuild(MemberGuidToKick); ServerReassignMemberRanks(MemberRanksToUpdate[]: guid 4x32, a byte rank)");
    CHECK(chat && chat->params.size() == 3 && same(chat->params[1].name, "Category") && chat->commands.size() == 3 && same(chat->commands[1].enum_name, "EChatCategory") &&
              chat->params[1].width_bits == 8,
          "ServerSendMessageToGuild(Message, Category (EChatCategory, 8 bits), EmblemsToSend)");
    const RpcSchema* hierarchy = s.rpc("ServerUpdateRankHierarchy");
    CHECK(hierarchy && hierarchy->params.size() == 1 && hierarchy->element_commands.size() == 36 &&
              elem_is(hierarchy->element_commands, 1, "UpdatedRankData.Permissions.bInvitePlayer", PropType::Bool, 1) &&
              elem_is(hierarchy->element_commands, 35, "UpdatedRankData.Permissions.bAdjustGuildPoints", PropType::Bool, 1),
          "ServerUpdateRankHierarchy(UpdatedRankData[]: the name and the 35 permissions)");
    bool listed = false;
    for (const ClassSchema* c : all_class_schemas()) listed = listed || c == &s;
    CHECK(listed, "UIntrepidGuildComponent is among all_class_schemas()");
}

static void test_invariants() {
    std::printf("table invariants over every generated schema\n");
    bool handles = true, fields = true, by_path = true, by_name = true, rpcs = true, elems = true, supers = true;
    for (const ClassSchema* s : all_class_schemas()) {
        for (size_t i = 0; i < s->commands.size(); ++i) {
            const RepCommand& c = s->commands[i];
            handles = handles && c.handle == i + 1 && c.path && c.owner;
            if (c.type == PropType::DynamicArray)
                elems = elems && c.elem_begin <= c.elem_end && c.elem_end <= s->element_commands.size();
            else
                elems = elems && c.elem_begin == 0 && c.elem_end == 0;
        }
        for (size_t i = 0; i < s->fields.size(); ++i) {
            const NetField& f = s->fields[i];
            fields = fields && f.index == i && f.name && f.owner;
            if (f.kind == FieldKind::Function) {
                rpcs = rpcs && f.rpc < s->rpcs.size() && same(s->rpcs[f.rpc].name, f.name) && s->rpcs[f.rpc].field_index == i &&
                       (f.function_flags & kFuncNet);
            } else {
                rpcs = rpcs && f.rpc == kNoRpc && f.handle >= 1 && f.handle <= s->commands.size() && f.function_flags == 0;
            }
        }
        by_path = by_path && s->commands_by_path.size() == s->commands.size();
        for (size_t i = 0; i + 1 < s->commands_by_path.size(); ++i)
            by_path = by_path && std::strcmp(s->commands[s->commands_by_path[i] - 1].path,
                                             s->commands[s->commands_by_path[i + 1] - 1].path) <= 0;
        for (const RepCommand& c : s->commands)
            by_path = by_path && s->command(c.path) && same(s->command(c.path)->path, c.path);
        by_name = by_name && s->fields_by_name.size() == s->fields.size();
        for (size_t i = 0; i + 1 < s->fields_by_name.size(); ++i)
            by_name = by_name && std::strcmp(s->fields[s->fields_by_name[i]].name, s->fields[s->fields_by_name[i + 1]].name) < 0;
        for (const NetField& f : s->fields)
            by_name = by_name && s->field(f.name) == &f;
        for (const RpcSchema& r : s->rpcs)
            for (const RpcParam& p : r.params)
                rpcs = rpcs && p.cmd_begin <= p.cmd_end && p.cmd_end <= r.commands.size() && (p.send_bit == (p.type != PropType::Bool));
        supers = supers && (same(s->super_name, "UObject") || find_class_schema(s->super_name) != nullptr);
    }
    CHECK(handles, "commands[i].handle == i + 1 with a path and owner");
    CHECK(fields, "fields[i].index == i with a name and owner");
    CHECK(by_path, "commands_by_path is sorted and finds every command");
    CHECK(by_name, "fields_by_name is sorted (names unique) and finds every field");
    CHECK(rpcs, "function fields <-> RPC schemas agree; property fields point at their handles");
    CHECK(elems, "element command ranges are in bounds");
    CHECK(supers, "every super class has a schema (UObject excepted)");
}

static void test_index() {
    std::printf("index: native, Blueprint and component names\n");
    CHECK(find_class_schema("AAoCPlayerController") == &kAAoCPlayerController, "AAoCPlayerController by native name");
    CHECK(find_class_schema("AoCPlayerControllerBP_C") && same(find_class_schema("AoCPlayerControllerBP_C")->super_name, "AAoCPlayerController"),
          "AoCPlayerControllerBP_C derives from AAoCPlayerController");
    const ClassSchema* gs = find_class_schema("AoCGameStateBP_C");
    CHECK(gs && same(gs->name, "AoCGameStateBP_C") && same(gs->super_name, "AAoCGameStateBase") &&
          gs->num_fields() == find_class_schema("AAoCGameStateBase")->num_fields() &&
          gs->commands.size() == find_class_schema("AAoCGameStateBase")->commands.size(),
          "AoCGameStateBP_C adds nothing to AAoCGameStateBase");
    const ClassSchema* ps = find_class_schema("AoCPlayerStateBP_C");
    CHECK(ps && same(ps->super_name, "AAoCPlayerState") && ps->num_fields() == find_class_schema("AAoCPlayerState")->num_fields(),
          "AoCPlayerStateBP_C adds nothing to AAoCPlayerState");
    CHECK(find_class_schema("NoSuchClass") == nullptr, "unknown name -> nullptr");
    CHECK(find_component_schema("BaseCharacterInfo") == &kUPlayerInfo, "BaseCharacterInfo -> UPlayerInfo");
    CHECK(find_component_schema("StatsComponent") == &kUAoCStatsComponent, "StatsComponent -> UAoCStatsComponent");
    CHECK(find_component_schema("AbilityComponent") == &kUAoCAbilityComponent, "AbilityComponent -> UAoCAbilityComponent");
    CHECK(find_component_schema("Character Appearance") && find_component_schema("OwnerInfo") &&
          find_component_schema("AlignmentComponent") && find_component_schema("CombatInfo"),
          "the other pawn components resolve");
    CHECK(find_component_schema("BackpackComponent") == find_component_schema("EquipmentComponent") &&
          find_component_schema("QuestStorageComponent") == find_component_schema("BackpackComponent") &&
          find_component_schema("RewardStorageComponent") &&
          same(find_component_schema("RewardStorageComponent")->super_name, "UItemStorageComponent"),
          "storage components are UItemStorageComponent (RewardStorage its subclass)");
    bool sorted = true;
    auto all = all_class_schemas();
    for (size_t i = 0; i + 1 < all.size(); ++i) sorted = sorted && std::strcmp(all[i]->name, all[i + 1]->name) < 0;
    CHECK(all.size() == 73 && sorted, "73 schemas (69 native, 4 Blueprint), sorted by name (an alias is not one of them); AAoCStaticMeshActor, AStaticMeshActor, UMeshComponent, UPrimitiveComponent, USceneComponent and UStaticMeshComponent joined with the goblin camps' props of City Nodes; AIntrepidStateIFA and UIntrepidFoliageStateComponent joined with Gathering stage 3, the crafting stations' four classes with the crafting milestone, the PlayerController's tutorial component with missing systems, step 0, its quest component with the quests, the pawn's two warehouse container classes with storage clerks, step 0, the two Emberspring classes (AAoCPlayerSpawner, AAoCAttunablePlayerSpawner) with the Embersprings, the quest objects' actor class (AInteractableStateMachineBase) with the quest objects, the PlayerController's social component (UIntrepidSocialComponent) with the friends list, the duel's banner (ADuelCenter) with PvP's duels, the pawn's guild component (UIntrepidGuildComponent) with the guilds, and the ground cargo crate actor (AAoCCargoActor) with ground crates");   // #23 (MrJambix)
    const ClassSchema* cargo = find_class_schema("AAoCCargoActor");
    CHECK(cargo && cargo->is_actor && same(cargo->super_name, "AAoCActor") && cargo->commands.size() == 29 &&
              cmd_is(*cargo, 19, "CargoRecord", PropType::Int64, 64) && cmd_is(*cargo, 20, "bCracked", PropType::Bool, 1) &&
              cmd_is(*cargo, 21, "CrateItem", PropType::NetSerializeStruct, 0),
          "AAoCCargoActor: 29 commands, own properties CargoRecord, bCracked, CrateItem");
    const ClassSchema* res = find_class_schema("UResourceStorageComponent");   // the pawn's dynamic subobject (pkt#107)
    CHECK(res && !res->is_actor && same(res->super_name, "UItemStorageComponent") && res->command("ItemLocationType") &&
              res->command("ItemLocationType")->type == PropType::Enum && res->command("ItemLocationType")->width_bits == 5,
          "UResourceStorageComponent: a UItemStorageComponent with ItemLocationType, a 5-bit enum");
    CHECK(!kUAoCStatsComponent.is_actor && kAAoCPlayerController.is_actor, "is_actor distinguishes components from actors");
}

// PvP: contributed by MrJambix in #23.
static void test_duel_center() {
    std::printf("ADuelCenter (the duel's banner, BP_DuelCenter_C)\n");
    const ClassSchema* dc = find_class_schema("ADuelCenter");
    CHECK(dc != nullptr && dc->is_actor && same(dc->super_name, "AActor"), "ADuelCenter: an actor class on AActor");
    if (!dc) return;
    const ClassSchema& s = *dc;
    CHECK(s.commands.size() == 25 && s.num_fields() == 19 && s.field_max() == 20 && s.rpcs.size() == 5 && s.element_commands.size() == 6 && s.first_own_handle == 19 &&
              s.first_own_field == 13,
          "25 commands, 19 net fields (SerializeInt max 20: its five InterServer RPCs are fields too), 6 element commands, its own from handle 19 and field 13");
    CHECK(cmd_is(s, 19, "Duel.InstanceGuid.A", PropType::Int32, 32) && cmd_is(s, 22, "Duel.InstanceGuid.D", PropType::Int32, 32) &&
              cmd_is(s, 23, "Duel.Participants", PropType::DynamicArray, 0) && cmd_is(s, 24, "Duel.SyncBeginTime", PropType::Double, 64) &&
              cmd_is(s, 25, "Duel.bIsActive", PropType::Bool, 1),
          "handles: 19-22 Duel.InstanceGuid, 23 Participants, 24 SyncBeginTime, 25 bIsActive");
    const auto parts = s.elements(*s.command(23));
    CHECK(parts.size() == 6 && same(parts[0].path, "Participants.Role") && parts[0].width_bits == 2 && same(parts[1].path, "Participants.CharacterGuid.A") &&
              same(parts[5].path, "Participants.ExitRadiusTimestamp") && parts[5].type == PropType::Double,
          "a participant: Role (2 bits), CharacterGuid A-D, ExitRadiusTimestamp (a double)");
    CHECK(field_is(s, 13, "Duel", FieldKind::Property) && s.field(13)->handle == 19 && field_is(s, 14, "InterServerAcceptDuel", FieldKind::Function) &&
              field_is(s, 18, "InterserverWinDuel", FieldKind::Function),
          "fields: Duel 13, then the InterServer RPCs 14-18 by name");
}

/// City Nodes, the Wilderness camp: the class the goblin camps' tents, banner, totems and tower top are on the client, and the mesh component that carries the mesh each shows.  Generated from the client's class
/// layout like every other: the actor adds no replicated property to AActor's (it has no function either), and UStaticMeshComponent adds exactly one to USceneComponent's, StaticMesh, an object reference.
static void test_static_mesh_classes() {
    std::printf("AAoCStaticMeshActor and UStaticMeshComponent (the goblin camps' props)\n");
    const ClassSchema* actor = find_class_schema("AAoCStaticMeshActor");
    const ClassSchema* base = find_class_schema("AActor");
    CHECK(actor && actor->is_actor && same(actor->super_name, "AStaticMeshActor") && find_class_schema("AStaticMeshActor") && same(find_class_schema("AStaticMeshActor")->super_name, "AActor"),
          "AAoCStaticMeshActor is an actor class on AStaticMeshActor, which is on AActor");
    if (!actor || !base) return;
    CHECK(actor->commands.size() == base->commands.size() && actor->commands.size() == 18 && actor->num_fields() == base->num_fields() && actor->rpcs.empty() && actor->first_own_handle == 19,
          "its layout is AActor's: 18 commands, the same net fields, no RPC, nothing of its own (its own would start at handle 19)");
    bool same_commands = true;
    for (size_t i = 0; i < base->commands.size(); ++i) same_commands = same_commands && same(actor->commands[i].path, base->commands[i].path) && actor->commands[i].type == base->commands[i].type;
    CHECK(same_commands, "every command of it is AActor's, in AActor's order");
    CHECK(cmd_is(*actor, 1, "AuthServerIDReplicated", PropType::UInt32, 32) && cmd_is(*actor, 8, "RemoteRole", PropType::Enum, 3) && cmd_is(*actor, 16, "Role", PropType::Enum, 3),
          "handles 1 AuthServerIDReplicated, 8 RemoteRole and 16 Role, the three a plain actor's open sets");

    const ClassSchema* mesh = find_class_schema("UStaticMeshComponent");
    CHECK(mesh && !mesh->is_actor && same(mesh->super_name, "UMeshComponent") && find_class_schema("UMeshComponent") && same(find_class_schema("UMeshComponent")->super_name, "UPrimitiveComponent") &&
              find_class_schema("UPrimitiveComponent") && same(find_class_schema("UPrimitiveComponent")->super_name, "USceneComponent") && find_class_schema("USceneComponent") &&
              same(find_class_schema("USceneComponent")->super_name, "UActorComponent"),
          "UStaticMeshComponent is a component class: UMeshComponent, UPrimitiveComponent, USceneComponent, UActorComponent");
    if (!mesh) return;
    CHECK(mesh->commands.size() == 18 && mesh->num_fields() == 18 && mesh->field_max() == 19 && mesh->rpcs.empty() && mesh->first_own_handle == 18 && mesh->first_own_field == 17,
          "18 commands and 18 net fields (SerializeInt max 19), no RPC; its own property starts at handle 18");
    CHECK(cmd_is(*mesh, 18, "StaticMesh", PropType::Object, 128) && same(mesh->command(18)->owner, "UStaticMeshComponent"), "handle 18 is StaticMesh, an object reference (128 bits), the class's own");
    CHECK(cmd_is(*mesh, 1, "bReplicates", PropType::Bool, 1) && cmd_is(*mesh, 6, "RelativeLocation", PropType::NetSerializeStruct, 192, "FVector") &&
              cmd_is(*mesh, 8, "RelativeScale3D", PropType::NetSerializeStruct, 192, "FVector"),
          "before it: UActorComponent's bReplicates and USceneComponent's RelativeLocation and RelativeScale3D (three doubles each)");
    CHECK(find_component_schema("StaticMeshComponent0") == mesh && field_is(*mesh, 17, "StaticMesh", FieldKind::Property),
          "the actor's default component is found by its engine name, StaticMeshComponent0; StaticMesh is net field 17");
}

int main() {
    test_actor_and_pawn_handles();
    test_player_controller();
    test_pawn();
    test_components();
    test_leveling_component();
    test_npc_and_gatherable_schemas();
    test_mount_component();
    test_social_component();
    test_guild_component();
    test_static_mesh_classes();
    test_invariants();
    test_index();
    test_duel_center();   // #23 (MrJambix)
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
