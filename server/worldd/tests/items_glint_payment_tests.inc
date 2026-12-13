// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_glint_payment_tests.inc: paying a price with the kinds of Glint, and the change (items/glint_payment.h)
//  (registered with AOC_REGISTER_TEST: test_worldd_items.cpp runs it through aoc_tests::run; it is included from items_registered.inc)
//
//  The plan is pure arithmetic over a tier and the counts held, so these checks run on a tier made here (six kinds, ten of one to one of the next, made-up item records) and, with
//  AOC_CONTENT_DB, on the real Glint tier of the data:
//    the rule    from the biggest kind down, as many of each as fit what is owed; if something is still owed ONE item of the smallest kind still held is broken and the change comes back in
//                the biggest kinds possible, a kind taken and given back netted out: at 80 owed, 80 Dull with a Radiant takes 80 Dull, 9 Dim with 30 Dull takes 8 Dim, a Glowing with 5 Dull
//                takes the Glowing and gives back 2 Dim
//    afford      the total value of all the kinds decides; a price worth more than everything held is refused and nothing is planned; a price of 0 takes and gives nothing
//    the change  the fewest items, the biggest kind first: 88 is 8 Dim and 8 Dull, 950 is 9 Glowing and 5 Dim
//    one kind    a bag that holds one kind only: the items that cover the price (rounded up) are taken, the rest comes back as change
//    the cap     the price the tier can hold is paid, one more is refused
//    invariants  20,000 random bags and prices against the rule written out again: what is taken less the change is the price, no kind is in both lists
// ============================================================================
#include "items/currency.h"
#include "items/glint_payment.h"
#include "items/wallet.h"

namespace gp {

/// The made-up item of kind `ord` (the tier below has six kinds): 1001 is the smallest.
constexpr int64_t item_of(int ord) { return 1001 + ord; }
constexpr int64_t kValue[6] = {1, 10, 100, 1'000, 10'000, 100'000};

/// A Glint tier of six made-up item kinds, every rate 10 and the largest quantity `cap`.
inline items::CurrencyTier tier(int64_t cap = items::kGlintCap) {
    content::CurrencyData data;
    content::CurrencyTierRow t;
    t.guid = items::kGlintTier;
    t.name = "Certificate_Glint_CurrencyTier";
    t.max_base_quantity = cap;
    data.tiers.push_back(t);
    for (int k = 0; k < 6; ++k) {
        content::CurrencyDefRow d;
        d.guid = 5000 + k;
        d.name = "Kind" + std::to_string(k);
        d.tier = items::kGlintTier;
        d.ord = k;
        d.item = item_of(k);
        d.rate = 10;
        data.defs.push_back(d);
    }
    std::string error;
    auto table = items::CurrencyTable::from(data, error);
    if (!table) {
        std::printf("  [FAIL] the test tier does not build: %s\n", error.c_str());
        std::exit(2);
    }
    return table->tiers()[0];
}

/// `lines` are exactly the (kind, count) pairs of `want`, in that order.
inline bool is(const std::vector<items::CurrencyLine>& lines, std::initializer_list<std::pair<int, int64_t>> want) {
    if (lines.size() != want.size()) return false;
    size_t i = 0;
    for (const auto& [ord, n] : want) {
        if (lines[i].item != item_of(ord) || lines[i].quantity != n) return false;
        ++i;
    }
    return true;
}

/// `lines` are exactly the (kind, count) pairs of `want`, in any order (what a payment takes, whatever the order it takes in).
inline bool same_set(std::vector<items::CurrencyLine> lines, std::vector<std::pair<int, int64_t>> want) {
    if (lines.size() != want.size()) return false;
    std::sort(lines.begin(), lines.end(), [](const items::CurrencyLine& a, const items::CurrencyLine& b) { return a.item < b.item; });
    std::sort(want.begin(), want.end());
    for (size_t i = 0; i < want.size(); ++i) {
        if (lines[i].item != item_of(want[i].first) || lines[i].quantity != want[i].second) return false;
    }
    return true;
}

inline std::string show(const std::vector<items::CurrencyLine>& lines) {
    std::string out;
    for (const items::CurrencyLine& l : lines) out += (out.empty() ? "" : ", ") + std::to_string(l.quantity) + " x kind " + std::to_string(l.item - 1001);
    return out.empty() ? "nothing" : out;
}

inline int64_t value_of(const std::vector<items::CurrencyLine>& lines) {
    int64_t v = 0;
    for (const items::CurrencyLine& l : lines) v += l.quantity * kValue[l.item - 1001];
    return v;
}

}  // namespace gp

namespace gp {

/// The payment rule written out again, kind by kind, for the random checks: (items taken, items given back) of each kind, after the netting.
struct Reference {
    std::vector<int64_t> take, give;
    bool                 ok = false;
};
inline Reference reference(const std::vector<int64_t>& held, int64_t price) {
    Reference r;
    r.take.assign(6, 0);
    r.give.assign(6, 0);
    int64_t total = 0;
    for (size_t k = 0; k < 6; ++k) total += held[k] * kValue[k];
    if (price > total) return r;
    r.ok = true;
    int64_t owed = price;
    for (int k = 5; k >= 0; --k) {
        const int64_t fit = owed / kValue[k];
        r.take[static_cast<size_t>(k)] = fit < held[static_cast<size_t>(k)] ? fit : held[static_cast<size_t>(k)];
        owed -= r.take[static_cast<size_t>(k)] * kValue[k];
    }
    if (owed > 0) {
        int broken = 0;
        while (held[static_cast<size_t>(broken)] - r.take[static_cast<size_t>(broken)] == 0) ++broken;   // the smallest kind still held
        r.take[static_cast<size_t>(broken)] += 1;
        int64_t change = kValue[broken] - owed;
        for (int k = 5; k >= 0; --k) {
            r.give[static_cast<size_t>(k)] = change / kValue[k];
            change -= r.give[static_cast<size_t>(k)] * kValue[k];
        }
    }
    for (size_t k = 0; k < 6; ++k) {
        const int64_t same = r.take[k] < r.give[k] ? r.take[k] : r.give[k];
        r.take[k] -= same;
        r.give[k] -= same;
    }
    return r;
}

}  // namespace gp

// ---- the rule ---------------------------------------------------------------------------------------------------------------------

void test_glint_payment_the_rule() {
    std::printf("glint payment: from the biggest kind down as many as fit what is owed, then one item of the smallest kind still held is broken\n");
    const items::CurrencyTier tier = gp::tier();
    items::GlintPayment p = items::plan_glint_payment(tier, {80, 0, 0, 0, 0, 1}, 80);
    CHECK(p.ok && gp::is(p.take, {{0, 80}}) && p.change.empty(), "80 owed with 80 Dull and a Radiant: takes the 80 Dull, the Radiant is left alone");
    p = items::plan_glint_payment(tier, {30, 9, 0, 0, 0, 0}, 80);
    CHECK(p.ok && gp::is(p.take, {{1, 8}}) && p.change.empty(), "80 owed with 9 Dim and 30 Dull: takes 8 Dim, the Dull are left alone");
    p = items::plan_glint_payment(tier, {5, 0, 1, 0, 0, 0}, 80);
    CHECK(p.ok && gp::is(p.take, {{2, 1}}) && gp::is(p.change, {{1, 2}}) && p.taken == 100 && p.returned == 20,
          "80 owed with a Glowing and 5 Dull: takes the Glowing and gives back 2 Dim (the 5 Dull taken and the 5 Dull of the change cancel, so the Dull are not touched)");
    p = items::plan_glint_payment(tier, {4, 5, 9, 1, 0, 0}, 1'234);
    CHECK(p.ok && gp::is(p.take, {{3, 1}, {2, 2}, {1, 3}, {0, 4}}) && p.change.empty(), "1,234 owed with 4 Dull, 5 Dim, 9 Glowing and a Bright: 1 Bright, 2 Glowing, 3 Dim and 4 Dull, exact, nothing broken");
    p = items::plan_glint_payment(tier, {0, 9, 0, 0, 0, 0}, 85);
    CHECK(p.ok && gp::is(p.take, {{1, 9}}) && gp::is(p.change, {{0, 5}}), "85 owed with 9 Dim: 8 Dim fit, then the last Dim is broken for the 5 owed and 5 Dull come back");
    p = items::plan_glint_payment(tier, {3, 0, 1, 0, 0, 0}, 95);
    CHECK(p.ok && gp::is(p.take, {{2, 1}}) && gp::is(p.change, {{0, 5}}) && p.taken - p.returned == 95, "95 owed with 3 Dull and a Glowing: the 3 Dull go first, the Glowing is broken, and 5 Dull come back net (8 given, 3 taken)");
    p = items::plan_glint_payment(tier, {5, 1, 0, 0, 0, 0}, 12);
    CHECK(p.ok && gp::is(p.take, {{1, 1}, {0, 2}}) && p.change.empty(), "12 owed with a Dim and 5 Dull: the Dim, then 2 Dull, exact");
    p = items::plan_glint_payment(tier, {0, 5, 1, 0, 0, 0}, 100);
    CHECK(p.ok && gp::is(p.take, {{2, 1}}) && p.change.empty(), "100 owed with 5 Dim and a Glowing: the Glowing pays exactly, the Dim are left alone");
    p = items::plan_glint_payment(tier, {0, 14, 0, 0, 0, 0}, 100);
    CHECK(p.ok && gp::is(p.take, {{1, 10}}) && p.change.empty(), "100 owed with 14 Dim and no Dull: 10 Dim");
    p = items::plan_glint_payment(tier, {0, 0, 3, 0, 0, 1}, 250);
    CHECK(p.ok && gp::is(p.take, {{2, 3}}) && gp::is(p.change, {{1, 5}}), "250 owed with 3 Glowing and a Radiant: 2 Glowing fit, the third is broken (the Radiant is bigger and is not touched), 5 Dim come back");
}

// ---- the change ---------------------------------------------------------------------------------------------------------------------

void test_glint_payment_change_is_the_fewest_items() {
    std::printf("glint payment: change comes back in the fewest items, the biggest kind first\n");
    const items::CurrencyTier tier = gp::tier();
    CHECK(gp::is(items::glint_change(tier, 88), {{1, 8}, {0, 8}}), "88 is 8 Dim and 8 Dull");
    CHECK(gp::is(items::glint_change(tier, 950), {{2, 9}, {1, 5}}), "950 is 9 Glowing and 5 Dim (no Dull: the kind is left out)");
    CHECK(gp::is(items::glint_change(tier, 99'993), {{4, 9}, {3, 9}, {2, 9}, {1, 9}, {0, 3}}), "99,993 is 9 Illustrious, 9 Bright, 9 Glowing, 9 Dim and 3 Dull");
    CHECK(gp::is(items::glint_change(tier, 31'580), {{4, 3}, {3, 1}, {2, 5}, {1, 8}}), "31,580 is 3 Illustrious, 1 Bright, 5 Glowing and 8 Dim");
    CHECK(gp::is(items::glint_change(tier, 1), {{0, 1}}) && gp::is(items::glint_change(tier, 10), {{1, 1}}) && gp::is(items::glint_change(tier, 100'000), {{5, 1}}), "1 is a Dull, 10 a Dim, 100,000 a Radiant");
    CHECK(items::glint_change(tier, 0).empty(), "no change is no items");
    CHECK(gp::value_of(items::glint_change(tier, 123'456)) == 123'456, "whatever the amount, the items are worth it");
}

// ---- a bag of one kind ------------------------------------------------------------------------------------------------------------------

void test_glint_payment_one_kind_held() {
    std::printf("glint payment: a bag that holds one kind pays with the items that cover the price, and gets the rest back\n");
    const items::CurrencyTier tier = gp::tier();
    items::GlintPayment p = items::plan_glint_payment(tier, {25, 0, 0, 0, 0, 0}, 7);
    CHECK(p.ok && gp::is(p.take, {{0, 7}}) && p.change.empty() && p.taken == 7 && p.returned == 0 && p.held == 25, "7 of 25 Dull: 7 Dull taken, no change");
    p = items::plan_glint_payment(tier, {25, 0, 0, 0, 0, 0}, 25);
    CHECK(p.ok && gp::is(p.take, {{0, 25}}) && p.change.empty(), "25 of 25 Dull: all 25 taken, no change");
    p = items::plan_glint_payment(tier, {0, 14, 0, 0, 0, 0}, 100);
    CHECK(p.ok && gp::is(p.take, {{1, 10}}) && p.change.empty() && p.taken == 100 && p.returned == 0, "100 with no Dull and 14 Dim: 10 Dim taken, no change");
    p = items::plan_glint_payment(tier, {0, 1, 0, 0, 0, 0}, 6);
    CHECK(p.ok && gp::is(p.take, {{1, 1}}) && gp::is(p.change, {{0, 4}}), "6 with one Dim: the Dim is taken and 4 Dull come back");
    p = items::plan_glint_payment(tier, {0, 0, 1, 0, 0, 0}, 100);
    CHECK(p.ok && gp::is(p.take, {{2, 1}}) && p.change.empty(), "100 with one Glowing: exact, no change");
    p = items::plan_glint_payment(tier, {0, 0, 1, 0, 0, 0}, 12);
    CHECK(p.ok && gp::is(p.take, {{2, 1}}) && gp::is(p.change, {{1, 8}, {0, 8}}) && p.taken == 100 && p.returned == 88, "12 paid with one Glowing: the change of 88 is 8 Dim and 8 Dull");
    p = items::plan_glint_payment(tier, {0, 0, 0, 1, 0, 0}, 50);
    CHECK(p.ok && gp::is(p.take, {{3, 1}}) && gp::is(p.change, {{2, 9}, {1, 5}}) && p.returned == 950, "50 paid with one Bright: the change of 950 is 9 Glowing and 5 Dim");
    p = items::plan_glint_payment(tier, {0, 0, 0, 0, 0, 2}, 7);
    CHECK(p.ok && gp::is(p.take, {{5, 1}}) && gp::is(p.change, {{4, 9}, {3, 9}, {2, 9}, {1, 9}, {0, 3}}) && p.returned == 99'993,
          "7 with only Radiant held (2): one Radiant taken, the change of 99,993 is 9 Illustrious, 9 Bright, 9 Glowing, 9 Dim and 3 Dull");
    p = items::plan_glint_payment(tier, {0, 0, 0, 0, 3, 0}, 25'000);
    CHECK(p.ok && gp::is(p.take, {{4, 3}}) && gp::is(p.change, {{3, 5}}), "25,000 with 3 Illustrious: 3 taken, 5 Bright back");
    p = items::plan_glint_payment(tier, {0, 0, 0, 0, 0, 1}, 100'000);
    CHECK(p.ok && gp::is(p.take, {{5, 1}}) && p.change.empty(), "100,000 with one Radiant: exact");
}

// ---- afford, zero, bad input ---------------------------------------------------------------------------------------------------------

void test_glint_payment_afford_zero_and_bad_input() {
    std::printf("glint payment: the value of all the kinds decides, 0 takes nothing, and bad input is refused\n");
    const items::CurrencyTier tier = gp::tier();
    items::GlintPayment p = items::plan_glint_payment(tier, {25, 0, 0, 0, 0, 0}, 26);
    CHECK(!p.ok && p.take.empty() && p.change.empty() && p.refusal.find("not enough Glint") != std::string::npos, "26 of 25 Dull: refused, nothing planned, and the reason says not enough Glint");
    p = items::plan_glint_payment(tier, {0, 1, 0, 0, 0, 0}, 11);
    CHECK(!p.ok && p.take.empty() && p.change.empty() && p.held == 10, "11 with one Dim (worth 10): refused, nothing planned");
    p = items::plan_glint_payment(tier, {2, 0, 0, 3, 0, 0}, 3'500);
    CHECK(!p.ok && p.take.empty() && p.held == 3'002, "3,500 with 2 Dull and 3 Bright (worth 3,002): refused");
    p = items::plan_glint_payment(tier, {2, 0, 0, 3, 0, 0}, 3'002);
    CHECK(p.ok && gp::same_set(p.take, {{0, 2}, {3, 3}}) && p.change.empty() && p.taken == 3'002, "3,002 with 2 Dull and 3 Bright: all of both, kinds not held are skipped, no change");
    p = items::plan_glint_payment(tier, {0, 5, 0, 0, 0, 1}, 100'000);
    CHECK(p.ok && p.taken >= 100'000 && p.held == 100'050, "100,000 with a Radiant and 5 Dim: affordable (the total value counts, whatever the kind of the price)");
    p = items::plan_glint_payment(tier, {9, 9, 9, 9, 9, 9}, 999'999 + 1);
    CHECK(!p.ok, "a price one over everything held (999,999 held): refused");
    p = items::plan_glint_payment(tier, {9, 9, 9, 9, 9, 9}, 999'999);
    CHECK(p.ok && p.taken == 999'999 && p.returned == 0 && p.take.size() == 6, "999,999 with 9 of every kind: all of everything, no change");
    p = items::plan_glint_payment(tier, {5, 0, 0, 0, 0, 0}, 0);
    CHECK(p.ok && p.take.empty() && p.change.empty() && p.taken == 0, "a price of 0 with Dull held: a plan that takes and gives nothing");
    p = items::plan_glint_payment(tier, {0, 0, 0, 0, 0, 0}, 0);
    CHECK(p.ok && p.take.empty() && p.change.empty(), "a price of 0 with nothing held: the same");
    CHECK(!items::plan_glint_payment(tier, {5, 0, 0, 0, 0, 0}, -1).ok, "a negative price is refused");
    CHECK(!items::plan_glint_payment(tier, {5, -1, 0, 0, 0, 0}, 1).ok, "a negative count is refused");
    CHECK(!items::plan_glint_payment(tier, {5, 0, 0}, 1).ok, "counts for 3 of the 6 kinds are refused");
    items::CurrencyTier coins = tier;
    coins.carried = false;
    CHECK(!items::plan_glint_payment(coins, {5, 0, 0, 0, 0, 0}, 1).ok, "a tier that is not made of items is refused");
    items::CurrencyTier odd = tier;
    odd.kinds[0].value = 10;
    CHECK(!items::plan_glint_payment(odd, {5, 0, 0, 0, 0, 0}, 1).ok, "a tier whose smallest kind is not worth 1 is refused");
    odd = tier;
    odd.kinds[3].value = 0;
    CHECK(!items::plan_glint_payment(odd, {5, 0, 0, 0, 0, 0}, 1).ok, "a tier with a kind worth 0 is refused");
    const items::GlintPayment a = items::plan_glint_payment(tier, {4, 5, 9, 1, 0, 0}, 1'234), b = items::plan_glint_payment(tier, {4, 5, 9, 1, 0, 0}, 1'234);
    CHECK(a.ok && b.ok && gp::show(a.take) == gp::show(b.take) && gp::show(a.change) == gp::show(b.change), "the same bags and price plan the same payment twice");
}

// ---- the cap -----------------------------------------------------------------------------------------------------------------------------

void test_glint_payment_cap() {
    std::printf("glint payment: the price the tier can hold (3,368,420) is paid, one more is refused\n");
    const items::CurrencyTier tier = gp::tier();
    CHECK(tier.max_base_quantity == items::kGlintCap && items::kGlintCap == 3'368'420, "(the tier's largest quantity is kGlintCap, 3,368,420)");
    items::GlintPayment p = items::plan_glint_payment(tier, {0, 0, 0, 0, 0, 40}, items::kGlintCap);
    CHECK(p.ok && gp::is(p.take, {{5, 34}}) && gp::is(p.change, {{4, 3}, {3, 1}, {2, 5}, {1, 8}}) && p.taken == 3'400'000 && p.returned == 31'580 && p.taken - p.returned == items::kGlintCap,
          "the cap paid with 40 Radiant: 34 taken, the change of 31,580 is 3 Illustrious, 1 Bright, 5 Glowing and 8 Dim");
    p = items::plan_glint_payment(tier, {0, 2, 4, 8, 6, 33}, items::kGlintCap);
    CHECK(p.ok && gp::same_set(p.take, {{1, 2}, {2, 4}, {3, 8}, {4, 6}, {5, 33}}) && p.change.empty() && p.taken == items::kGlintCap && p.held == items::kGlintCap,
          "the cap paid with exactly its value in 5 kinds (2 Dim, 4 Glowing, 8 Bright, 6 Illustrious, 33 Radiant): every one in full, no change");
    p = items::plan_glint_payment(tier, {0, 0, 0, 0, 0, 40}, items::kGlintCap + 1);
    CHECK(!p.ok && p.take.empty() && p.refusal.find("more than the tier can hold") != std::string::npos, "one over the cap is refused, whatever is held");
}

// ---- the real Glint tier ------------------------------------------------------------------------------------------------------------------

void test_glint_payment_real_tier() {
    std::printf("glint payment: the Glint tier of the data has six item kinds, and the plan runs on it\n");
    const char* real = std::getenv("AOC_CONTENT_DB");
    if (!real || !*real) {
        std::printf("  [skip] no real content.db (AOC_CONTENT_DB is not set): the real tier is not read\n");
        return;
    }
    std::string error;
    auto db = content::ContentDb::open(real, error);
    CHECK(db.has_value(), "(the real content.db opens)");
    if (!db) return;
    const auto data = db->currency_data(error);
    CHECK(data.has_value(), "(it has the currency tables)");
    if (!data) return;
    auto table = items::CurrencyTable::from(*data, error);
    CHECK(table.has_value(), "(the tiers build)");
    if (!table) return;
    const items::CurrencyTier tier = items::glint_tier(&*table);
    constexpr int64_t kItems[6] = {6064628753953390592ll, 6064629147780775936ll, 6064629149383393280ll, 6064629856782712835ll, 6064630320951263377ll, 6064630320955654291ll};
    bool six = tier.guid == items::kGlintTier && tier.kinds.size() == 6 && tier.carried && tier.max_base_quantity == items::kGlintCap;
    for (size_t k = 0; six && k < 6; ++k) six = tier.kinds[k].item == kItems[k] && tier.kinds[k].value == gp::kValue[k] && tier.kinds[k].rate == 10;
    CHECK(six, "the Glint tier is Dull, Dim, Glowing, Bright, Illustrious and Radiant: six item kinds worth 1, 10, 100, 1,000, 10,000 and 100,000, every rate 10, the largest quantity kGlintCap");
    CHECK(tier.kinds[0].item == items::kGlintT1Item, "the smallest kind's item is kGlintT1Item");
    items::GlintPayment p = items::plan_glint_payment(tier, {0, 14, 0, 0, 0, 0}, 100);
    CHECK(p.ok && p.take.size() == 1 && p.take[0].item == kItems[1] && p.take[0].quantity == 10 && p.change.empty(), "on the real kinds: 100 with 14 Dim takes 10 Dim of the Dim item, no change");
    p = items::plan_glint_payment(tier, {0, 0, 1, 0, 0, 0}, 12);
    CHECK(p.ok && p.change.size() == 2 && p.change[0].item == kItems[1] && p.change[0].quantity == 8 && p.change[1].item == kItems[0] && p.change[1].quantity == 8,
          "... and 12 with one Glowing gives 8 Dim and 8 Dull of the real items back");
    // a content.db with no Glint tier (an older file): Dull alone, as the shops took before
    const items::CurrencyTier dull = items::glint_tier(nullptr);
    CHECK(dull.guid == items::kGlintTier && dull.kinds.size() == 1 && dull.kinds[0].item == items::kGlintT1Item && dull.carried && dull.max_base_quantity == items::kGlintCap,
          "with no currency table the tier is Dull alone");
    p = items::plan_glint_payment(dull, {10}, 7);
    CHECK(p.ok && p.take.size() == 1 && p.take[0].quantity == 7 && p.change.empty(), "... and it pays 7 of 10 Dull");
    p = items::plan_glint_payment(dull, {5}, 7);
    CHECK(!p.ok, "... and refuses 7 of 5 Dull");
}

// ---- the invariants over random bags ------------------------------------------------------------------------------------------------------

void test_glint_payment_invariants() {
    std::printf("glint payment: 20,000 random bags and prices keep the invariants and match the rule written out again\n");
    const items::CurrencyTier tier = gp::tier();
    uint64_t state = 0x9E3779B97F4A7C15ull;
    const auto next = [&state](uint64_t bound) {
        state = state * 6364136223846793005ull + 1442695040888963407ull;
        return (state >> 33) % bound;
    };
    size_t paid = 0, refused = 0, with_change = 0, bad = 0;
    std::string first_bad;
    for (int round = 0; round < 20'000; ++round) {
        std::vector<int64_t> held(6, 0);
        for (size_t k = 0; k < 6; ++k) held[k] = next(3) == 0 ? 0 : static_cast<int64_t>(next(25));
        int64_t total = 0;
        for (size_t k = 0; k < 6; ++k) total += held[k] * gp::kValue[k];
        const int64_t price = static_cast<int64_t>(next(static_cast<uint64_t>(total) + 60));
        const items::GlintPayment p = items::plan_glint_payment(tier, held, price);
        bool good = true;
        std::string why;
        if (price > total) {
            good = !p.ok && p.take.empty() && p.change.empty();
            why = "a price over the value held must be refused";
        } else {
            good = p.ok && p.held == total;
            why = "a price within the value held must be planned";
            if (good) {
                good = gp::value_of(p.take) - gp::value_of(p.change) == price && p.taken == gp::value_of(p.take) && p.returned == gp::value_of(p.change);
                why = "the value taken less the change must be the price";
            }
            // what is left in the bags: never below 0, and worth what was held less the price
            std::vector<int64_t> after = held;
            for (const items::CurrencyLine& l : p.take) after[static_cast<size_t>(l.item - 1001)] -= l.quantity;
            for (const items::CurrencyLine& l : p.change) after[static_cast<size_t>(l.item - 1001)] += l.quantity;
            int64_t after_value = 0;
            bool never_negative = true;
            for (size_t k = 0; k < 6; ++k) {
                never_negative = never_negative && after[k] >= 0;
                after_value += after[k] * gp::kValue[k];
            }
            if (good) {
                good = never_negative && after_value == total - price;
                why = "the bags must keep what is left: no kind below 0, worth the held value less the price";
            }
            // a kind is in one list only, each once, the biggest first
            if (good) {
                std::set<int64_t> in_take;
                int previous = 6;
                for (const items::CurrencyLine& l : p.take) {
                    const int ord = static_cast<int>(l.item - 1001);
                    good = good && l.quantity >= 1 && ord < previous && in_take.insert(l.item).second;
                    previous = ord;
                }
                previous = 6;
                for (const items::CurrencyLine& l : p.change) {
                    const int ord = static_cast<int>(l.item - 1001);
                    good = good && l.quantity >= 1 && ord < previous && in_take.count(l.item) == 0;
                    previous = ord;
                }
                why = "a kind must be in one list only, once, the biggest first";
            }
            if (good) {
                const gp::Reference ref = gp::reference(held, price);
                std::vector<int64_t> take(6, 0), give(6, 0);
                for (const items::CurrencyLine& l : p.take) take[static_cast<size_t>(l.item - 1001)] = l.quantity;
                for (const items::CurrencyLine& l : p.change) give[static_cast<size_t>(l.item - 1001)] = l.quantity;
                good = ref.ok && take == ref.take && give == ref.give;
                why = "the plan must be the rule written out again";
            }
            if (good && price == 0) {
                good = p.take.empty() && p.change.empty();
                why = "a price of 0 takes nothing";
            }
        }
        paid += p.ok ? 1 : 0;
        refused += p.ok ? 0 : 1;
        with_change += p.ok && !p.change.empty() ? 1 : 0;
        if (!good) {
            ++bad;
            if (first_bad.empty()) first_bad = why + " (price " + std::to_string(price) + ", take " + gp::show(p.take) + ", change " + gp::show(p.change) + ")";
        }
    }
    CHECK(bad == 0, ("20,000 random bags: every plan keeps the invariants" + (first_bad.empty() ? std::string() : " [" + first_bad + "]")).c_str());
    CHECK(paid > 5'000 && refused > 100 && with_change > 2'000, ("(the rounds cover the cases: " + std::to_string(paid) + " paid, " + std::to_string(with_change) + " of them with change, " + std::to_string(refused) + " refused)").c_str());
}

void test_currency_def_index_and_wallet() {
    std::printf("currency index & wallet: def_kind_of/def_tier_of, overflow-safe to_base_units, and currency_room/give_currency\n");

    // 1. Wallet room/grant/unsupported rejection
    items::Wallet w;
    CHECK(items::Wallet::supports_currency(items::kCopperCurrency) &&
              items::Wallet::supports_currency(items::kNodeCurrency) &&
              !items::Wallet::supports_currency(6064629087537987586ll) &&
              !items::Wallet::supports_currency(0),
          "Wallet supports only Copper and Node Currency base defs");
    CHECK(items::kNodeCurrencyCap == 15'000ll,
          "kNodeCurrencyCap matches the 15,000 node currency purse cap");
    CHECK(w.currency_room(items::kCopperCurrency) == items::kMoneyCap &&
              w.currency_room(items::kNodeCurrency) == items::kNodeCurrencyCap &&
              w.currency_room(6064629087537987586ll) == 0 &&
              w.currency_room(6064629801116499968ll) == 0,
          "Wallet::currency_room returns tier headroom for supported defs and 0 for Favor/NodeRep");
    CHECK(w.give_currency(items::kCopperCurrency, 12'000'000) == items::kMoneyCap && w.copper() == items::kMoneyCap,
          "Wallet::give_currency clamps Copper cleanly at kMoneyCap");
    CHECK(w.give_currency(items::kCopperCurrency, 50) == 0 && w.currency_room(items::kCopperCurrency) == 0,
          "... and subsequent Copper grants at cap add 0");
    CHECK(w.give_currency(items::kNodeCurrency, 50) == 50 && w.balance(items::kNodeCurrency) == 50,
          "Wallet::give_currency adds Node Currency");
    CHECK(w.give_currency(items::kNodeCurrency, items::kNodeCurrencyCap) == items::kNodeCurrencyCap - 50 &&
              w.balance(items::kNodeCurrency) == items::kNodeCurrencyCap,
          "... and clamps Node Currency cleanly at kNodeCurrencyCap");
    CHECK(w.give_currency(6064629087537987586ll, 500) == 0 &&
              w.give_currency(6064629801116499968ll, 500) == 0 &&
              w.give_currency(items::kCopperCurrency, -10) == 0,
          "unsupported currency defs and negative amounts return 0");
    CHECK(w.entries().size() == 2 &&
              w.entries()[0].currency_guid == items::kCopperCurrency &&
              w.entries()[1].currency_guid == items::kNodeCurrency,
          "rejected unsupported currencies never pollute Wallet::entries()");

    // 2. CurrencyTable::def_kind_of / def_tier_of / to_base_units on synthetic data
    {
        content::CurrencyData syn;
        content::CurrencyTierRow money;
        money.guid = items::kMoneyTier;
        money.name = "Money";
        syn.tiers.push_back(money);
        syn.defs.push_back({items::kCopperCurrency, "Copper", items::kMoneyTier, 0, 0, 100});
        syn.defs.push_back({6064629127877558273ll, "Silver", items::kMoneyTier, 1, 0, 100});
        syn.defs.push_back({6064628901272551424ll, "Gold", items::kMoneyTier, 2, 0, 99999});
        std::string syn_err;
        auto tbl = items::CurrencyTable::from(syn, syn_err);
        CHECK(tbl.has_value(), "(synthetic Money CurrencyTable builds)");
        if (tbl) {
            const items::CurrencyKind* gold = tbl->def_kind_of(6064628901272551424ll);
            const items::CurrencyTier* mt = tbl->def_tier_of(6064628901272551424ll);
            CHECK(gold && gold->value == 10000 && mt && mt->guid == items::kMoneyTier && !mt->carried,
                  "def_kind_of and def_tier_of resolve Gold (value 10,000, non-carried)");
            CHECK(tbl->def_kind_of(999999ll) == nullptr && tbl->def_tier_of(999999ll) == nullptr,
                  "absent currency def returns nullptr");
            CHECK(items::CurrencyTable::to_base_units(*gold, 250'000) == 2'500'000'000ll,
                  "to_base_units converts 250,000 Gold -> 2,500,000,000 copper without truncation");
            CHECK(items::CurrencyTable::to_base_units(*gold, std::numeric_limits<int64_t>::max()) ==
                      std::numeric_limits<int64_t>::max() &&
                      items::CurrencyTable::to_base_units(*gold, -1) == 0,
                  "to_base_units clamps signed overflow at INT64_MAX and returns 0 for non-positive");
        }
    }

    // 3. Real content.db currency_def & currency_tier check
    const char* real = std::getenv("AOC_CONTENT_DB");
    if (!real || !*real) {
        std::printf("  [skip] no real content.db (AOC_CONTENT_DB is not set): real def index check skipped\n");
        return;
    }
    std::string err;
    auto db = content::ContentDb::open(real, err);
    CHECK(db.has_value(), "(real content.db opens for currency_def check)");
    if (!db) return;
    const auto data = db->currency_data(err);
    CHECK(data.has_value(), "(currency_data loads)");
    if (!data) return;
    auto tbl = items::CurrencyTable::from(*data, err);
    CHECK(tbl.has_value(), "(real CurrencyTable builds)");
    if (!tbl) return;

    constexpr int64_t kGoldDef = 6064628901272551424ll;
    constexpr int64_t kSilverDef = 6064629127877558273ll;
    constexpr int64_t kGlintT2Def = 6064629147838840835ll;
    const items::CurrencyKind* k_copper = tbl->def_kind_of(items::kCopperCurrency);
    const items::CurrencyKind* k_silver = tbl->def_kind_of(kSilverDef);
    const items::CurrencyKind* k_gold = tbl->def_kind_of(kGoldDef);
    const items::CurrencyTier* t_money = tbl->def_tier_of(kGoldDef);
    const items::CurrencyKind* k_node = tbl->def_kind_of(items::kNodeCurrency);
    const items::CurrencyTier* t_node = tbl->def_tier_of(items::kNodeCurrency);
    const items::CurrencyKind* k_glint2 = tbl->def_kind_of(kGlintT2Def);
    const items::CurrencyTier* t_glint = tbl->def_tier_of(kGlintT2Def);

    CHECK(k_copper && k_copper->value == 1 && k_silver && k_silver->value == 100 && k_gold && k_gold->value == 10000 &&
              t_money && t_money->guid == items::kMoneyTier && !t_money->carried &&
              t_money->kinds.front().def == items::kCopperCurrency,
          "real Money tier resolves Copper=1, Silver=100, Gold=10000 with Copper as base def");
    CHECK(k_node && k_node->value == 1 && t_node && t_node->guid == items::kNodeCurrencyTier && !t_node->carried,
          "real Node Currency resolves Node_Currency_Def -> kNodeCurrencyTier (non-carried)");
    CHECK(k_glint2 && k_glint2->value == 10 && k_glint2->item == 6064629147780775936ll &&
              t_glint && t_glint->guid == items::kGlintTier && t_glint->carried,
          "real Glint T2 def resolves to value 10, item Certificate_T2_Glint, and carried tier kGlintTier");
}

AOC_REGISTER_TEST(test_glint_payment_the_rule);
AOC_REGISTER_TEST(test_glint_payment_change_is_the_fewest_items);
AOC_REGISTER_TEST(test_glint_payment_one_kind_held);
AOC_REGISTER_TEST(test_glint_payment_afford_zero_and_bad_input);
AOC_REGISTER_TEST(test_glint_payment_cap);
AOC_REGISTER_TEST(test_glint_payment_real_tier);
AOC_REGISTER_TEST(test_glint_payment_invariants);
AOC_REGISTER_TEST(test_currency_def_index_and_wallet);
