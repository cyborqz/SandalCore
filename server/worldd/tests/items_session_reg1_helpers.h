// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_reg1_helpers.h: helpers from consumables, remaps, outposts and destiny tasks shared by later TUs
// ============================================================================
#pragma once

#include "items_session_craft_helpers.h"

inline constexpr int64_t kSelfTargetingGuid = 6064628968549646338ll;

namespace gc {
inline constexpr int64_t kFreshSalad = 6064630417660641280ll, kFreshSaladAbility = 6064632310090891469ll, kFreshSaladHit = 6064632310090891470ll,
                         kFreshSaladEffect = 6064632310090891471ll;
inline constexpr int64_t kFreshSaladNourishment = 6064630689631830077ll, kRestingEffect = 109394092054139ll;
inline constexpr int64_t kBread = 6064630417660837910ll, kBreadAbility = 6064632320234029296ll, kBreadHit = 6064632320234029297ll,
                         kBreadEffect = 6064632320234029298ll;
inline constexpr int64_t kAlchemicalAmber = 6064632586725298067ll, kAlchemicalAmberAbility = 6064632587121328239ll, kAlchemicalAmberHit = 6064632587121328240ll,
                         kAlchemicalAmberEffect = 6064632587121328241ll;
inline constexpr int64_t kHealthPotion = 6064629336879989989ll, kHealthPotionAbility = 6064629336911381734ll, kHealthPotionHit = 6064629336937923816ll;
inline constexpr int64_t kHealthPotionT3 = 6064632105597730816ll, kHealthPotionT3Ability = 6064632316163064133ll, kHealthPotionT3Hit = 6064632316163064134ll;
inline constexpr int64_t kAnglersSmokedDelight = 6064631986998804533ll, kAnglersSmokedDelightAbility = 6064632320297009632ll,
                         kAnglersSmokedDelightHit = 6064632320297009633ll, kAnglersSmokedDelightEffect = 6064632320297009634ll;
inline constexpr int64_t kMightPotion = 6064634675081576599ll, kMightAbility = 6064632316175778136ll;
inline constexpr int64_t kMightEffect = 6064632316175778138ll;
inline constexpr int64_t kHealthSalve = 6064632105621258242ll, kHealthSalveAbility = 6064632316126953734ll, kHealthSalveHit = 6064632316126953735ll,
                         kHealthSalveEffect = 6064632316126953736ll;
inline constexpr int64_t kRations = 6064632586725298082ll, kRationsAbility = 6064632587347886421ll, kRationsEffect = 6064632587347886424ll;
inline constexpr int64_t kPhysicalPowerRating = 109183603267200ll, kMagicalCriticalPowerRating = 109342909421182ll,
                         kAlchemyRarityRating = 6064629302956786184ll;
inline constexpr int64_t kHealthStat = 108986352686712ll, kManaStat = 109183576135288ll, kMaxHealthStat = 108986356618873ll;
}  // namespace gc

BunchWriter end_ability(const bs::PlayerSetup& setup, int64_t server_instance);

namespace rso {
inline constexpr int64_t kLaboratory = 6064630643947798564ll, kStoneworks = 6064630643962216486ll;
inline constexpr int64_t kLaboratoryAsset = 6064630656484376606ll, kStoneworksAsset = 6064630656400883736ll;
inline constexpr int64_t kLaboratoryInstance = 6064630656486277151ll, kStoneworksInstance = 6064630656403308569ll;
inline constexpr int64_t kScribe = 108752746993279ll, kJeweler = 108752746993278ll;
inline constexpr int64_t kNovice = 108906339653240ll;
inline constexpr int64_t kIntelligenceItem = 6064630446995210598ll, kIntelligenceRecipe = 6064630418886428338ll;
inline constexpr int64_t kStrengthItem = 6064630446995210596ll, kStrengthRecipe = 6064630418886362800ll;
inline constexpr int64_t kRingItem = 6064632224513916933ll, kRingRecipe = 6064630418265278066ll;
inline constexpr int64_t kCrudePaper = 6064630417666605424ll;
inline constexpr int64_t kEnchantingEssence = 6064633385240035328ll;
inline constexpr int64_t kWater = 6064630417665753417ll;
inline constexpr int64_t kRecipeItemCost = 65, kReagentCost = 12, kCrudePaperCost = 51;
}  // namespace rso

struct RsoState {
    size_t  purchases = 0, refused = 0, items = 0;
    int64_t copper = 0;
};

BunchWriter rso_tax_request(int64_t node);
std::vector<repl::RpcCall> rso_calls_since(const Harness& h, size_t from);
size_t rso_count(const std::vector<repl::RpcCall>& calls, const char* name);
bool rso_opens(const std::vector<repl::RpcCall>& calls, int64_t shop, const emit::FIntrepidNetworkGUID& guid);
RsoState rso_state(const Harness& h);
bool rso_open_window(Harness& h, const TlsVendor& v, int64_t shop);

namespace dtasks {
inline bool finished(const PlayerSession& s, int64_t guid) {
    const auto* q = s.quest_log().find(guid);
    return (q && q->status == aoc::worldd::quest::Status::Completed) || s.quest_log().completions(guid) > 0;
}
}  // namespace dtasks
