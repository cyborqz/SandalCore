// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_cultists_open.cpp: compiled OpenTemplate ability-kit builder for cultist tests
// ============================================================================
#include "combat_fixture.h"

namespace combat_tests {
namespace cultists {

std::shared_ptr<spawns::OpenTemplate> make_open_with_kit(Fixture& f, const combat::NpcAbilityData& tables, const std::string& base_path, const std::vector<int64_t>& kit, BanditOpen& made) {
    if (!make_bandit_open(f, tables, base_path, made) || !made.open) return nullptr;
    auto out = std::make_shared<spawns::OpenTemplate>(*made.open);
    const int at = out->find("UAoCAbilityComponent");
    if (at <= 0) return nullptr;
    spawns::ParsedBlock& block = out->blocks[static_cast<size_t>(at)];
    if (!block.schema) return nullptr;
    const repl::Value* v = block.state.state.get(*block.schema, "ReplicatedRecordsToLoad");
    const auto* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!list || list->elements.empty()) return nullptr;
    repl::ArrayValue records;
    for (const int64_t guid : kit) {
        repl::ElementState e = list->elements.front();
        e.values[1] = repl::Value::i64(guid);
        records.elements.push_back(std::move(e));
    }
    if (!block.state.state.set(*block.schema, "ReplicatedRecordsToLoad", repl::Value(std::move(records)))) return nullptr;
    return out;
}

}  // namespace cultists
}  // namespace combat_tests
