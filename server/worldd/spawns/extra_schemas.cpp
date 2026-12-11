// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  spawns/extra_schemas.cpp: see extra_schemas.h.
// ============================================================================
#include "spawns/extra_schemas.h"

#include "protocol/schema/generated/AActor.h"
#include "protocol/schema/generated/ANPCCharacter.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace aoc::worldd::spawns {

namespace {

using schema::ClassSchema;
using schema::FieldKind;
using schema::NetField;
using schema::PropType;
using schema::RepCommand;
using schema::kRepNotify;

/// A class schema made from its parent's tables and some commands and fields of its own.
struct Built {
    std::vector<RepCommand> commands;
    std::vector<NetField>   fields;
    std::vector<uint16_t>   by_path, by_name;
    ClassSchema             cls{};

    Built(const ClassSchema& parent, const char* name, const char* super_name, const std::vector<RepCommand>& own_commands, const std::vector<NetField>& own_fields) {
        commands.assign(parent.commands.begin(), parent.commands.end());
        commands.insert(commands.end(), own_commands.begin(), own_commands.end());
        fields.assign(parent.fields.begin(), parent.fields.end());
        fields.insert(fields.end(), own_fields.begin(), own_fields.end());
        for (size_t i = 0; i < commands.size(); ++i) by_path.push_back(static_cast<uint16_t>(i + 1));
        std::sort(by_path.begin(), by_path.end(), [&](uint16_t a, uint16_t b) { return std::strcmp(commands[a - 1].path, commands[b - 1].path) < 0; });
        for (size_t i = 0; i < fields.size(); ++i) by_name.push_back(static_cast<uint16_t>(i));
        std::sort(by_name.begin(), by_name.end(), [&](uint16_t a, uint16_t b) { return std::strcmp(fields[a].name, fields[b].name) < 0; });
        cls.name = name;
        cls.super_name = super_name;
        cls.is_actor = true;
        cls.first_own_handle = static_cast<uint16_t>(parent.commands.size() + 1);
        cls.first_own_field = static_cast<uint16_t>(parent.fields.size());
        cls.commands = commands;
        cls.element_commands = {};
        cls.fields = fields;
        cls.rpcs = parent.rpcs;   // the parent's functions keep their indices
        cls.commands_by_path = by_path;
        cls.fields_by_name = by_name;
    }
};

RepCommand cmd(uint16_t handle, uint16_t parent, const char* path, const char* owner, PropType type, uint8_t flags, uint16_t bits, const char* enum_name = nullptr) {
    return RepCommand{handle, parent, path, owner, type, flags, bits, nullptr, enum_name, 0, 0};
}

Built build_sport_fish() {
    const ClassSchema& npc = schema::gen::kANPCCharacter;
    const uint16_t h = static_cast<uint16_t>(npc.commands.size());                      // 70
    const uint16_t parent = static_cast<uint16_t>(npc.commands.back().parent + 1);      // 36
    std::vector<RepCommand> own = {
        cmd(h + 1, parent, "SportFishInfo.Size", "ASportFish", PropType::Enum, kRepNotify, 3, "ESportFishSize"),
        cmd(h + 2, parent, "SportFishInfo.FishWeight", "ASportFish", PropType::Float, kRepNotify, 32),
        cmd(h + 3, parent, "SportFishInfo.FishLength", "ASportFish", PropType::Float, kRepNotify, 32),
        cmd(h + 4, parent + 1, "ActiveFisher", "ASportFish", PropType::Object, kRepNotify, 128),
    };
    const uint16_t f = static_cast<uint16_t>(npc.fields.size());
    std::vector<NetField> fields = {
        {f, "SportFishInfo", "ASportFish", FieldKind::Property, kRepNotify, 0, static_cast<uint16_t>(h + 1), schema::kNoRpc},
        {static_cast<uint16_t>(f + 1), "ActiveFisher", "ASportFish", FieldKind::Property, kRepNotify, 0, static_cast<uint16_t>(h + 4), schema::kNoRpc},
    };
    return Built(npc, "ASportFish", "ANPCCharacter", own, fields);
}

Built build_fishing_ground() {
    const ClassSchema& actor = schema::gen::kAActor;
    const uint16_t h = static_cast<uint16_t>(actor.commands.size());                    // 18
    const uint16_t parent = 13;   // AActor's registered properties end at 12 (Instigator); the class's own begin at 13
    std::vector<RepCommand> own = {
        cmd(h + 1, parent, "TrackingGuid.A", "AFishingGround", PropType::Int32, kRepNotify, 32),
        cmd(h + 2, parent, "TrackingGuid.B", "AFishingGround", PropType::Int32, kRepNotify, 32),
        cmd(h + 3, parent, "TrackingGuid.C", "AFishingGround", PropType::Int32, kRepNotify, 32),
        cmd(h + 4, parent, "TrackingGuid.D", "AFishingGround", PropType::Int32, kRepNotify, 32),
        cmd(h + 5, parent + 1, "bIsChummed", "AFishingGround", PropType::Bool, kRepNotify, 1),
    };
    const uint16_t f = static_cast<uint16_t>(actor.fields.size());
    std::vector<NetField> fields = {
        {f, "TrackingGuid", "AFishingGround", FieldKind::Property, kRepNotify, 0, static_cast<uint16_t>(h + 1), schema::kNoRpc},
        {static_cast<uint16_t>(f + 1), "bIsChummed", "AFishingGround", FieldKind::Property, kRepNotify, 0, static_cast<uint16_t>(h + 5), schema::kNoRpc},
    };
    return Built(actor, "AFishingGround", "AActor", own, fields);
}

}  // namespace

const ClassSchema& sport_fish_schema() {
    static const Built b = build_sport_fish();
    return b.cls;
}

const ClassSchema& fishing_ground_schema() {
    static const Built b = build_fishing_ground();
    return b.cls;
}

const ClassSchema* find_class_schema(std::string_view name) {
    if (name == "ASportFish" || name == "SportFish_C") return &sport_fish_schema();
    if (name == "AFishingGround" || name == "BP_FishingGroundFreshwaterMed_C") return &fishing_ground_schema();
    return schema::gen::find_class_schema(name);
}

}  // namespace aoc::worldd::spawns
