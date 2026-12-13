// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/commission_pay_tests.inc: what a hand-in pays, as pure logic (quest/commission_pay.h; the quests lane, milestone "commission boards")
//  (registered with AOC_REGISTER_TEST: test_worldd_area_session.cpp runs them through aoc_tests::run; built into its own translation unit, area_session_registered_commission_pay.cpp)
//
//    the Glint   the Glint of a roll, in any kind, is summed in the smallest kind and paid in the biggest kinds: 10 is 1 Dim, 18 is 1 Dim and 8 Dull, 20 is 2 Dim, 12,345 is 1 Illustrious,
//                2 Bright, 3 Glowing, 4 Dim and 5 Dull, 100,000 is 1 Radiant; the lines of two kinds make one total; the other items keep their place and their quality
//    the seed    the same quest rolls the same dice (its own guid, or its card's when a board gave it), another guid or another record rolls other dice
//    the pay     the experience of each kind adds up, the node experience is what the NodeActivity lines give above 0, a currency line is counted
// ============================================================================
#include "items/currency.h"
#include "items/reward_currency.h"
#include "quest/commission_pay.h"

namespace commission_pay_test {



constexpr int64_t kDull = 6064628753953390592ll, kDim = 6064629147780775936ll, kGlowing = 6064629149383393280ll, kBright = 6064629856782712835ll, kIllustrious = 6064630320951263377ll,
                  kRadiant = 6064630320955654291ll;   // the six Glint certificates of the data, the smallest first
constexpr int64_t kKinds[6] = {kDull, kDim, kGlowing, kBright, kIllustrious, kRadiant};
constexpr int64_t kGear = 6064631131688402948ll, kBox = 6064633939123634176ll;

/// The Glint currency as the data has it: one tier of six kinds, each worth ten of the one below.
inline aoc::worldd::items::CurrencyTable glint_table() {
    content::CurrencyData data;
    content::CurrencyTierRow tier;
    tier.guid = 6064629147812364289ll;
    tier.name = "Glint";
    data.tiers.push_back(tier);
    for (int k = 0; k < 6; ++k) {
        content::CurrencyDefRow d;
        d.guid = 6064629000000000000ll + k;
        d.name = "Certificate_Glint_T" + std::to_string(k + 1) + "_Currency";
        d.tier = tier.guid;
        d.ord = k;
        d.item = kKinds[k];
        d.rate = 10;
        data.defs.push_back(d);
    }
    std::string error;
    auto table = aoc::worldd::items::CurrencyTable::from(data, error);
    if (!table) {
        std::printf("  [FAIL] the Glint table does not build: %s\n", error.c_str());
        std::exit(2);
    }
    return *table;
}

inline combat::RolledItem line(int64_t item, int64_t quantity, int quality = 0) { return combat::RolledItem{item, 0, quantity, quality}; }

/// The lines of `got` are exactly the (item, quantity) pairs of `want`, in that order.
inline bool lines_are(const std::vector<combat::RolledItem>& got, std::initializer_list<std::pair<int64_t, int64_t>> want) {
    if (got.size() != want.size()) return false;
    size_t i = 0;
    for (const auto& [item, quantity] : want) {
        if (got[i].item != item || got[i].quantity != quantity) return false;
        ++i;
    }
    return true;
}

inline std::string text_of(const std::vector<combat::RolledItem>& got) {
    std::string out;
    for (const combat::RolledItem& r : got) out += "[" + std::to_string(r.item % 1000) + " x" + std::to_string(r.quantity) + "]";
    return out;
}

}  // namespace commission_pay_test

static void test_commission_pay_glint_in_kinds() {
    std::printf("commission pay: the Glint of a roll is paid in the biggest kinds\n");
    namespace cpt = commission_pay_test;
    const auto table = cpt::glint_table();
    const auto pay = [&](std::vector<combat::RolledItem> rolled) { return qs::pay_in_kinds(&table, rolled); };
    const auto show = [&](const std::vector<combat::RolledItem>& g) { return cpt::text_of(g); };
    // the examples of the owner's words: not 20 Dull, 2 Dim
    auto got = pay({cpt::line(cpt::kDull, 10)});
    CHECK(cpt::lines_are(got, {{cpt::kDim, 1}}), ("10 Dull Glint are 1 Dim Glint: " + show(got)).c_str());
    got = pay({cpt::line(cpt::kDull, 18)});
    CHECK(cpt::lines_are(got, {{cpt::kDim, 1}, {cpt::kDull, 8}}), ("18 Dull Glint are 1 Dim and 8 Dull, not 18 Dull: " + show(got)).c_str());
    got = pay({cpt::line(cpt::kDull, 20)});
    CHECK(cpt::lines_are(got, {{cpt::kDim, 2}}), ("20 Dull Glint are 2 Dim Glint: " + show(got)).c_str());
    got = pay({cpt::line(cpt::kDull, 12345)});
    CHECK(cpt::lines_are(got, {{cpt::kIllustrious, 1}, {cpt::kBright, 2}, {cpt::kGlowing, 3}, {cpt::kDim, 4}, {cpt::kDull, 5}}), ("12,345 Dull Glint are 1 Illustrious, 2 Bright, 3 Glowing, 4 Dim and 5 Dull: " + show(got)).c_str());
    got = pay({cpt::line(cpt::kDull, 100000)});
    CHECK(cpt::lines_are(got, {{cpt::kRadiant, 1}}), ("100,000 Dull Glint are 1 Radiant: " + show(got)).c_str());
    got = pay({cpt::line(cpt::kDull, 9)});
    CHECK(cpt::lines_are(got, {{cpt::kDull, 9}}), ("9 Dull Glint stay 9 Dull: " + show(got)).c_str());
    // two kinds and two lines of the same kind make one total (a table that gives Dull in two places, and a Dim of a Cache's table)
    got = pay({cpt::line(cpt::kDull, 7), cpt::line(cpt::kDim, 1), cpt::line(cpt::kDull, 5)});
    CHECK(cpt::lines_are(got, {{cpt::kDim, 2}, {cpt::kDull, 2}}), ("7 Dull + 1 Dim + 5 Dull is 22: 2 Dim and 2 Dull: " + show(got)).c_str());
    // the other items keep their place and their quality, the Glint takes the place of its first line
    got = pay({cpt::line(cpt::kBox, 3), cpt::line(cpt::kDull, 18), cpt::line(cpt::kGear, 1, 7), cpt::line(cpt::kDull, 2)});
    CHECK(cpt::lines_are(got, {{cpt::kBox, 3}, {cpt::kDim, 2}, {cpt::kGear, 1}}) && got[2].quality == 7, ("a box, 18 + 2 Dull, a gear piece of quality 7: the box first, 2 Dim where the Glint was, the gear after: " + show(got)).c_str());
    CHECK(got[1].quality == 0 && got[0].quality == 0, "... a line the split makes has the record's own quality (none rolled)");
    // nothing to split: unchanged
    got = pay({cpt::line(cpt::kBox, 2), cpt::line(cpt::kGear, 1)});
    CHECK(cpt::lines_are(got, {{cpt::kBox, 2}, {cpt::kGear, 1}}), "a roll with no Glint is unchanged");
    got = qs::pay_in_kinds(nullptr, {cpt::line(cpt::kDull, 18)});
    CHECK(cpt::lines_are(got, {{cpt::kDull, 18}}), "with no currency table (a Destiny claim) the Glint stays as rolled");
    CHECK(qs::pay_in_kinds(&table, {}).empty(), "an empty roll is empty");
}
AOC_REGISTER_TEST(test_commission_pay_glint_in_kinds);

static void test_commission_pay_seed_and_sums() {
    std::printf("commission pay: the reward's dice come from the quest, the experience adds up by kind\n");
    namespace cpt = commission_pay_test;
    const qs::Guid128 a{1, 2, 3, 4}, b{1, 2, 3, 5}, card{9, 8, 7, 6};
    CHECK(qs::reward_seed(a, 100) == qs::reward_seed(a, 100) && qs::reward_seed(a, 100) != 0, "the same guid and record give the same seed, and it is not 0");
    CHECK(qs::reward_seed(a, 100) != qs::reward_seed(b, 100) && qs::reward_seed(a, 100) != qs::reward_seed(a, 101), "another guid, or another record, gives another seed");
    qs::QuestInstance q;
    q.guid = a;
    q.record = 100;
    CHECK(qs::reward_seed(q) == qs::reward_seed(a, 100), "a quest of no card is seeded from its own guid");
    q.preview = card;
    CHECK(qs::reward_seed(q) == qs::reward_seed(card, 100) && qs::reward_seed(q) != qs::reward_seed(a, 100), "a commission taken from a board is seeded from its card's guid (what the card's own preview is seeded from)");
    // the same seed draws the same numbers
    stats::SplitMix one{qs::reward_seed(a, 100)}, two{qs::reward_seed(a, 100)};
    CHECK(one.next() == two.next() && one.next() == two.next(), "the dice of the same seed come out the same");

    combat::Rolled r;
    r.loot = {cpt::line(cpt::kBox, 2)};
    r.direct = {cpt::line(cpt::kDull, 18)};
    r.xp = {{"Adventuring", 2053}, {"NodeActivity", 40}, {"Profession", 500}, {"Weapon", 12}};
    r.tables = 3;
    r.gated = 1;
    r.currency = 2;
    combat::Rolled more;
    more.loot = {cpt::line(cpt::kBox, 1)};
    more.xp = {{"Adventuring", 7}};
    more.tables = 1;
    qs::merge_roll(r, more);
    CHECK(r.loot.size() == 2 && r.tables == 4 && r.gated == 1 && r.currency == 2, "two rolls merge: the lists, the tables and the counts");
    const auto table = cpt::glint_table();
    const qs::QuestPay pay = qs::make_pay(r, &table);
    CHECK(cpt::lines_are(pay.items, {{cpt::kBox, 3}, {cpt::kDim, 1}, {cpt::kDull, 8}}) && pay.adventuring_xp == 2060 && pay.profession_xp == 500 && pay.weapon_xp == 12,
          "the pay: the loot then the direct items, the same item in two places one line, the Glint in kinds, and the experience of each kind added up");
    CHECK(pay.node_xp == 40 && qs::commission_node_xp(r) == 40, "the node experience is what the NodeActivity lines give above 0 (a table whose line reads 0 or less adds nothing)");
    CHECK(pay.tables == 4 && pay.gated == 1 && pay.currency_lines == 2, "... and the roll's counts go with it");
    combat::Rolled none;
    none.xp = {{"NodeActivity", 0}, {"NodeActivity", -2}};
    CHECK(qs::commission_node_xp(none) == 0, "a table whose NodeActivity lines read 0 or less pays the node nothing (nearly every commission table of the data)");

    // Rolled currency merging, QuestPay propagation, and classify_rolled_currencies (including partial CurrencyTable fallback)
    combat::Rolled c1, c2;
    c1.currencies = {{items::kNodeCurrency, 15}, {world::kNodeReputationCurrency, 100}};
    c1.currency = 2;
    c2.currencies = {{items::kNodeCurrency, 25}, {items::kCopperCurrency, 50}};
    c2.currency = 2;
    qs::merge_roll(c1, c2);
    const qs::QuestPay cpay = qs::make_pay(c1, &table);
    CHECK(cpay.currency_lines == 4 && cpay.currencies.size() == 3, "merge_roll and make_pay preserve and merge rolled currencies by def");
    const items::CurrencyPayout classified = items::classify_rolled_currencies(cpay.currencies, &table);
    CHECK(classified.reputation == 100 && classified.unsupported == 0 &&
              classified.wallet.count(items::kNodeCurrency) == 1 && classified.wallet.at(items::kNodeCurrency).amount == 40 &&
              classified.wallet.at(items::kNodeCurrency).tier_guid == items::kNodeCurrencyTier &&
              classified.wallet.count(items::kCopperCurrency) == 1 && classified.wallet.at(items::kCopperCurrency).amount == 50 &&
              classified.wallet.at(items::kCopperCurrency).tier_guid == items::kMoneyTier,
          "classify_rolled_currencies falls back cleanly to built-in Copper/NodeCurrency when a partial CurrencyTable only holds Glint");
    const items::Wallet w_over({{items::kNodeCurrency, items::kNodeCurrencyCap - 39}});
    int64_t overflow_def = 0;
    CHECK(!items::wallet_grants_fit(w_over, classified.wallet, &overflow_def) && overflow_def == items::kNodeCurrency,
          "wallet_grants_fit rejects grants that would exceed kNodeCurrencyCap and reports overflowing currency");
    const items::Wallet w_exact({{items::kNodeCurrency, items::kNodeCurrencyCap - 40}});
    CHECK(items::wallet_grants_fit(w_exact, classified.wallet, &overflow_def),
          "wallet_grants_fit accepts grants that land exactly at kNodeCurrencyCap");
}
AOC_REGISTER_TEST(test_commission_pay_seed_and_sums);
