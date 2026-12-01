// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_glint_helpers.h: Glint-change test helpers shared with node-path tests
// ============================================================================
#pragma once

#include "items_session_reg1_helpers.h"
#include "crafting/rules.h"
#include "items/glint_payment.h"

namespace gc {
inline constexpr int64_t kTownHall = 6064632048405643268ll;
inline constexpr int64_t kTaxVoucher = 6064631941172822016ll;
inline constexpr int64_t kAsset = 6064630656500000001ll;
inline constexpr int64_t kKinds[6] = {6064628753953390592ll, 6064629147780775936ll, 6064629149383393280ll, 6064629856782712835ll, 6064630320951263377ll, 6064630320955654291ll};
inline constexpr int64_t kValue[6] = {1, 10, 100, 1'000, 10'000, 100'000};
inline constexpr const char* kNames[6] = {"Dull", "Dim", "Glowing", "Bright", "Illustrious", "Radiant"};

inline constexpr int64_t kMarketTable = 6064633968300064770ll;
inline constexpr const char* kGoodsTax = "NodeTax.GoodsTax";
inline constexpr int64_t kCrateRecipe = 6064633974886105152ll;
inline constexpr int64_t kCrate = 6064631958674472962ll;
inline constexpr int64_t kCertificate = 6064633974228647950ll;
inline constexpr int64_t kCoal = 109162169652923ll;
inline constexpr int64_t kPross = 109234000713341ll;
inline constexpr int64_t kRaven = 6064630406124011534ll;
inline constexpr int64_t kGrem = 6064630406144655379ll;

struct Stack {
    int64_t record;
    int     quantity;
    int     slot = -1;
};
}  // namespace gc

struct GcShop {
    std::unique_ptr<Harness> h;
    bool                     open = false;
};

struct GcStep {
    int                      at_ms = 0;
    std::string              trace;
    std::vector<std::string> chains;
};

using GcfModel = std::map<std::pair<int, int>, repl::ItemInstance>;

std::vector<svc::InventoryItem> gc_bags(const std::vector<gc::Stack>& stacks);
int64_t gc_value(const PlayerSession& s);
int64_t gc_held(const PlayerSession& s, size_t kind);
void gc_link_shop(Harness& h);
std::vector<GcStep> gcs_play(Harness& h, int ms);
std::string gcs_steps_text(const std::vector<GcStep>& steps);
std::string gcs_split_problems(const std::vector<GcStep>& steps);
void gcs_check_views(Harness& h, GcfModel model, size_t from, int64_t value, int64_t dim, const char* what);
