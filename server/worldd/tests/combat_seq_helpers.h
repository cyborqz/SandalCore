// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_seq_helpers.h: sequence table builder shared across combat test TUs
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace sequences {

struct RowEdit {
    int64_t                                     ability = 0;
    std::string                                 next;
    std::vector<std::pair<size_t, std::string>> fields;
};

enum class NextColumn { Empty, Keep, None };

std::string table_with_next(const std::string& dir, const std::string& archetype, const std::vector<RowEdit>& edits, std::string& error,
                            NextColumn mode = NextColumn::Empty);

}  // namespace sequences
}  // namespace combat_tests
