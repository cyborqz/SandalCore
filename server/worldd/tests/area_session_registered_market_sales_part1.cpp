// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_market_sales_part1.cpp: registered
//  Marketplace sales tests (part 1: tax, recorded RPCs, goal, refusals, in-flight)
// ============================================================================
#include "area_session_market_sales_helpers.h"
#include "market/market.h"
#include "market/market_tax.h"
#include "protocol/repl/market_rpc.h"

#include <chrono>
#include <set>
#include <thread>

#if defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#endif

// ---- the tax ----------------------------------------------------------------------------------------------------------------------------

/// The client's RoundToInt on the machine's own instruction: cvtss2si(F + F + 0.5) >> 1.
static int64_t client_round_to_int(int64_t sum, float percent, int32_t flat) {
#if defined(_M_X64) || defined(__SSE__)
    const float f = static_cast<float>(sum) * percent + static_cast<float>(flat);
    return static_cast<int64_t>(_mm_cvt_ss2si(_mm_set_ss(f + f + 0.5f)) >> 1);
#else
    (void)sum;
    (void)percent;
    (void)flat;
    return -1;
#endif
}

static void test_market_tax_is_the_clients_float_formula() {
    std::printf("the Marketplace: the sales tax is the client's float formula\n");
    namespace mk = ::aoc::worldd::market;
    // the retail buys: 100 was paid as 110, 10,000 as 11,000 and 1 as 1 (at the rate 0.1)
    const mk::TaxRow tenth{0.1f, 0, true}, half{0.5f, 0, true}, whole{1.0f, 0, true};
    const auto c100 = mk::charge_for(100, 1, tenth), c10000 = mk::charge_for(10000, 1, tenth), c1 = mk::charge_for(1, 1, tenth);
    CHECK(c100 && c100->tax == 10 && c100->total == 110, "100 is paid as 110 at 10 percent");
    CHECK(c10000 && c10000->tax == 1000 && c10000->total == 11000, "10,000 is paid as 11,000 at 10 percent");
    CHECK(c1 && c1->tax == 0 && c1->total == 1, "1 is paid as 1 at 10 percent");
    const int64_t sums[] = {1, 100, 10000, int64_t{1} << 24, (int64_t{1} << 24) + 1, (int64_t{1} << 31) - 1};
    const float rates[] = {0.1f, 0.5f, 1.0f};
    bool all = true;
    for (const int64_t sum : sums) {
        for (const float rate : rates) {
            const std::optional<int64_t> mine = mk::cart_tax(sum, rate, 0);
            const float f = static_cast<float>(sum) * rate;
            const bool fits = f + f + 0.5f < 2147483648.0f;
            if (!fits) {
                all = all && !mine;   // a value the 32-bit arithmetic cannot hold has no tax
                continue;
            }
            const int64_t theirs = client_round_to_int(sum, rate, 0);
            const bool same = mine && theirs >= 0 && *mine == theirs;
            if (!same) {
                std::printf("  sum %lld rate %g: server %lld, instruction %lld\n", static_cast<long long>(sum), static_cast<double>(rate), mine ? static_cast<long long>(*mine) : -1LL,
                            static_cast<long long>(theirs));
            }
            all = all && same;
        }
    }
    CHECK(all, "the server's tax is the instruction's for 1, 100, 10,000, 2^24, 2^24 + 1 and 2^31 - 1 at 0.1, 0.5 and 1");
    const auto exact = mk::cart_tax((int64_t{1} << 24) + 1, 0.5f, 0);
    CHECK(exact && *exact == (int64_t{1} << 23), "2^24 + 1 is not a single-precision number: the client sees 2^24");
    CHECK(!mk::charge_for(int64_t{1} << 31, 1, tenth) && !mk::charge_for((int64_t{1} << 31) - 1, 1, tenth), "a sum of 2^31, and a taxed sum of 2^31 or more, is no sale");
    CHECK(!mk::charge_for(INT64_MAX, 2, half) && !mk::charge_for(1, 0, half) && !mk::charge_for(0, 5, half) && !mk::charge_for(5, -1, half), "an overflow, no units and no price are no sale");
    CHECK(mk::charge_for(1'000'000'000, 1, whole).has_value() && !mk::charge_for(1'100'000'000, 1, whole), "a billion at the whole rate is 2 billion with its tax, a sale; 1.1 billion is 2.2 billion: no sale");
    const auto edge = mk::charge_for(1'000'000'000, 1, tenth);
    CHECK(edge && edge->total == 1'100'000'000, "a billion at 10 percent is a sale");
    CHECK(!mk::cart_tax(-1, 0.5f, 0), "a negative sum has no tax");

    // the rate: one function over the table the open sends
    for (const float rate : rates) {
        const repl::NodeTaxDetails table = mk::market_tax_table(kNode, rate);
        CHECK(mk::sale_rate(table) == rate, "the window's rate is the node's rate");
        const mk::TaxRow row = mk::sale_row(table);
        CHECK(row.found && row.percent == rate && row.flat == 0, "the sale charges the row the window shows");
        bool shops_untouched = true;
        const repl::NodeTaxDetails plain = vendor::default_table(kNode);
        for (size_t i = 0; i < table.entries.size() && i < plain.entries.size(); ++i) {
            if (table.entries[i].tag == mk::kMarketTaxTag) continue;
            shops_untouched = shops_untouched && table.entries[i] == plain.entries[i];
        }
        CHECK(shops_untouched && table.entries.size() == plain.entries.size(), "no other row of the table changes: the shops' tables stay as they are");
    }
    CHECK(mk::sale_rate(vendor::default_table(kNode)) == 0.5f, "the default table climbs to the root row at 0.5 (the unset MarketplaceTax row is skipped)");
}

// ---- the recorded requests and answers --------------------------------------------------------------------------------------------

static void test_market_recorded_requests_and_answers() {
    std::printf("the Marketplace: the recorded purchases and removal are the requests and answers the tests build\n");
    struct Pair {
        const Recorded* request;
        const Recorded* answer;
        int32_t         quantity;
        uint64_t        response;
    };
    const Pair purchases[] = {{&kBuy1Request, &kBuy1Answer, 1, 0}, {&kBuy2Request, &kBuy2Answer, 1, 0}, {&kBuy3Request, &kBuy3Answer, 1, 0}, {&kFullRequest, &kFullAnswer, 12, 12}};
    for (const Pair& p : purchases) {
        const std::optional<repl::RpcCall> req = recorded_call(*p.request, /*server_form=*/false);
        CHECK(req && req->decoded && req->rpc && std::string(req->rpc->name) == "ServerRequestMarketplaceItemPurchase", "the recorded purchase request reads");
        if (!req || !req->decoded) continue;
        const std::optional<repl::MarketPurchase> parsed = repl::parse_market_purchase(*req);
        CHECK(parsed && parsed->quantity == p.quantity, "it names the units the recording bought");
        if (!parsed) continue;
        CHECK(same_bits(purchase_request(parsed->market, parsed->listing, parsed->quantity), recorded_writer(*p.request)),
              "the request the tests build from its guids and units is the recorded one, bit for bit");
        const std::optional<repl::RpcCall> ans = recorded_call(*p.answer, /*server_form=*/true);
        CHECK(ans && ans->decoded && ans->rpc && std::string(ans->rpc->name) == "ClientMarketplaceItemPurchaseResponse", "the recorded answer reads");
        if (!ans || !ans->decoded) continue;
        CHECK(answer_listing(*ans) == parsed->listing, "the answer names the listing the request named");
        CHECK(number_of(*ans, "Quantity").value_or(-1) == p.quantity, "the answer carries the units the request asked for (a refusal too)");
        CHECK(enum_of(*ans, "Response").value_or(0) == p.response, "the answer's response is the recorded one");
        const std::optional<repl::RpcParams> built = repl::market_purchase_params(*ans->rpc, answer_listing(*ans), p.quantity, static_cast<uint8_t>(p.response));
        CHECK(built.has_value(), "the answer builds from the recorded values");
        if (!built) continue;
        CHECK(params_write_same_bits(*ans->rpc, *built, ans->params), "the built answer is the recorded one bit for bit (a response of 0 is not sent, in retail's or ours)");
        BunchWriter whole;
        bool failed = false;
        repl::write_rpc_params(*ans->rpc, *built, whole, {}, &failed);
        CHECK(!failed && whole.bit_pos() == ans->param_bits, "and it is as long as the recorded answer's parameters");
        const bool nonzero = p.response != 0;
        CHECK(!nonzero || *built == ans->params, "a response that is sent is held at the recorded place");
    }
    const std::optional<repl::RpcCall> req = recorded_call(kRemovalRequest, false);
    CHECK(req && req->decoded && std::string(req->rpc->name) == "ServerRequestMarketplaceItemRemoval", "the recorded removal request reads");
    if (!req || !req->decoded) return;
    const std::optional<repl::MarketRemoval> parsed = repl::parse_market_removal(*req);
    CHECK(parsed.has_value(), "it names a market and a listing");
    if (!parsed) return;
    CHECK(same_bits(removal_request(parsed->market, parsed->listing), recorded_writer(kRemovalRequest)), "the request the tests build is the recorded one, bit for bit");
    const std::optional<repl::RpcCall> ans = recorded_call(kRemovalAnswer, true);
    CHECK(ans && ans->decoded && std::string(ans->rpc->name) == "ClientMarketplaceItemRemovalResponse" && answer_listing(*ans) == parsed->listing, "the recorded answer names the listing");
    if (!ans || !ans->decoded) return;
    const std::optional<repl::RpcParams> built = repl::market_removal_params(*ans->rpc, answer_listing(*ans), 0);
    CHECK(built && params_write_same_bits(*ans->rpc, *built, ans->params), "the removal answer built from the recorded values is the recorded one, bit for bit");
}

// ---- the goal: buying all or part of a stack ----------------------------------------------------------------------------------------

/// The window's cart total for `sum` at the node's table: the price and the tax the client adds up from the table the open sent.
static int64_t cart_total(const repl::NodeTaxDetails& table, int64_t sum) {
    const ::aoc::worldd::market::TaxRow row = ::aoc::worldd::market::sale_row(table);
    return sum + ::aoc::worldd::market::cart_tax(sum, row.percent, row.flat).value_or(-1000000);
}

/// The three recorded buys, replayed with our guids: the buyer pays the price and the node's tax, the units arrive, the listing shrinks or leaves, the seller is mailed the full price and
/// the node's total grows by exactly the tax.  Then a relog and a restart.
static void test_market_goal_buy_all_or_part_of_a_stack() {
    std::printf("the Marketplace: the goal: a buyer buys all or part of a stack, the seller is paid by mail\n");
    MarketDb db;
    db.store_character(buyer_record());
    // the recorded buys are of one unit each: the first and the last listing hold more (a part of the stack), the middle one holds one (the whole stack)
    const std::string l1 = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 5, kUnitPrice), l2 = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 1, kUnitPrice),
                      l3 = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 3, kUnitPrice);
    MarketHarness h(buyer_record(), &db);
    size_t from = h.got.size();
    ready_to_trade(h);
    const std::vector<repl::RpcCall> opened = pc_calls_since(h, from);
    const repl::RpcCall* open = call_named(opened, "ClientOpenMarketplaceUI");
    CHECK(open != nullptr, "the open sent the tax table");
    if (!open) return;
    const auto* table = repl::rpcf::as<repl::NodeTaxDetails>(repl::rpcf::value_of(*open->rpc, open->params, "NodeTaxDetails"));
    CHECK(table && ::aoc::worldd::market::sale_rate(*table) == 0.5f, "the window shows the node's rate, the game's default 0.5 until a mayor sets one");
    if (!table) return;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    CHECK(purse == kStartPurse, "the buyer starts with the 21 gold start purse");
    const int64_t potions = potion_units(h.s->inventory());
    int64_t paid = 0;
    struct Step {
        const std::string* id;
        const Recorded*    request;
        const Recorded*    answer;
        int32_t            quantity;
    };
    const Step steps[] = {{&l1, &kBuy1Request, &kBuy1Answer, 1}, {&l2, &kBuy2Request, &kBuy2Answer, 1}, {&l3, &kBuy3Request, &kBuy3Answer, 1}};
    for (const Step& s : steps) {
        const std::optional<repl::RpcCall> rr = recorded_call(*s.request, false);
        const std::optional<repl::RpcCall> ra = recorded_call(*s.answer, true);
        CHECK(rr && ra && rr->decoded && ra->decoded, "the recorded request and answer read");
        if (!rr || !ra || !rr->decoded || !ra->decoded) return;
        const std::optional<repl::MarketPurchase> recorded = repl::parse_market_purchase(*rr);
        CHECK(recorded && recorded->quantity == s.quantity, "the recorded purchase buys the units of the step");
        const repl::GuidValue listing = guid_of_hex(*s.id);
        const int64_t total = cart_total(*table, kUnitPrice * s.quantity);
        const int64_t before = h.s->wallet().copper();
        from = h.got.size();
        h.client_request(purchase_request(market, listing, s.quantity), h.pc_ch);
        const std::vector<repl::RpcCall> calls = pc_calls_since(h, from);
        const repl::RpcCall* answer = purchase_answer(calls);
        CHECK(answer != nullptr, "the purchase is answered");
        if (!answer) return;
        CHECK(answer_listing(*answer) == listing, "the answer names the listing that was asked for");
        CHECK(number_of(*answer, "Quantity") == number_of(*ra, "Quantity") && enum_of(*answer, "Response").value_or(0) == enum_of(*ra, "Response").value_or(0),
              "the answer's fields are the recorded answer's: the units asked for, and the response 0");
        const std::optional<repl::RpcParams> mine = repl::market_purchase_params(*answer->rpc, listing, s.quantity, 0);
        CHECK(mine && params_write_same_bits(*answer->rpc, *mine, answer->params), "the answer is exactly the listing, the units and the response (nothing more, nothing less)");
        CHECK(h.s->wallet().copper() == before - total, "the buyer's purse lost the price plus the tax: the total the cart showed");
        paid += total;
        const repl::RpcCall* callout = currency_callout(calls);
        CHECK(callout != nullptr, "the money popup follows the purchase");
        CHECK(count_calls(calls, "ClientRecieveBatchedStorageEvents") == 1 && count_calls(calls, "ClientReceiveStorageEvent") == 0, "one batched bag event brings the units: retail's call");
    }
    CHECK(h.s->wallet().copper() == purse - paid && paid == 3 * 150, "the three buys cost 150 copper each: the price 100 and the tax of 50 percent");
    CHECK(potion_units(h.s->inventory()) == potions + 3, "the bags gained the 3 units");
    CHECK(cached_quantity(h, l1) == 4 && cached_quantity(h, l2) == -1 && cached_quantity(h, l3) == 2, "the first and third listings shrank to 4 and 2 units and the middle one, sold whole, left the window");
    CHECK(db.quantity_of(l1) == 4 && db.status_of(l1) == market_db::kListed && db.status_of(l2) == market_db::kSold && db.quantity_of(l3) == 2 && db.status_of(l3) == market_db::kListed,
          "the database agrees: the part sales left 4 and 2 units, the whole sale is SOLD");
    const std::vector<svc::Mail> sales = db.sale_mails(kSeller);
    CHECK(sales.size() == 3 && sales[0].money == 100 && sales[1].money == 100 && sales[2].money == 100 && sales[0].sender == "Marketplace",
          "the seller has one mail for each listing, with the full price attached (not the tax)");
    CHECK(db.collected_of(kNode) == 3 * 50, "the node's total grew by exactly the tax of each sale");
    CHECK(db.copper_of(kSeller) == 0, "the seller's purse did not change: the money comes by mail");
    CHECK(db.copper_of(buyer_record().id) == purse - paid, "the database holds the buyer's purse");
    // the seller's storefront as the window shows it now
    from = h.got.size();
    h.client_request(data_request(market, guid_of_hex(kSeller), true), h.pc_ch);
    const std::vector<repl::RpcCall> data_calls = pc_calls_since(h, from);
    const repl::RpcCall* data = call_named(data_calls, "ClientReceiveMarketplaceData");
    CHECK(data != nullptr, "the seller's storefront is answered");
    if (data) {
        const repl::ArrayValue* list = array_of(*data, "MarketplaceItemData");
        CHECK(list && list->elements.size() == 2, "it holds the two listings that are left");
        if (list && list->elements.size() == 2) {
            const auto* a = repl::rpcf::as<repl::ItemInstance>(member_of(*data, "MarketplaceItemData", list->elements[0], "MarketplaceItemData.Item"));
            const auto* b = repl::rpcf::as<repl::ItemInstance>(member_of(*data, "MarketplaceItemData", list->elements[1], "MarketplaceItemData.Item"));
            CHECK(a && b && a->quantity + b->quantity == 6 && a->record_id == static_cast<uint64_t>(fi::kPotion), "their stacks show the 4 and 2 units that are left");
        }
    }
    // the player logs out and in again, and the world restarts: nothing is lost and nothing is doubled
    const std::string id = buyer_record().id;
    h.s->finish("the client left");
    h.s.reset();
    CHECK(!h.fx.world->character_writes_pending(id), "nothing of the buyer's is waiting to be written");
    {
        MarketPeer peer(h, db.stored_character(buyer_record()));
        peer.play();
        CHECK(potion_units(peer.s->inventory()) == potions + 3 && peer.s->wallet().copper() == purse - paid, "after the relog the bags and the purse are what the purchases left");
        peer.s->finish("the client left");
        peer.s.reset();
    }
    MarketHarness restarted(db.stored_character(buyer_record()), &db);
    restarted.play();
    CHECK(restarted.fx.world->market_listings()->size() == 2 && cached_quantity(restarted, l1) == 4 && cached_quantity(restarted, l3) == 2, "the restarted world reads the two listings, with their 4 and 2 units");
    CHECK(potion_units(restarted.s->inventory()) == potions + 3 && restarted.s->wallet().copper() == purse - paid, "after the restart the bags and the purse are the same");
    CHECK(db.sale_mails(kSeller).size() == 3 && db.collected_of(kNode) == 150, "the seller's mails and the node's total are the same: nothing was paid twice");
    CHECK(restarted.fx.world->market_listings()->node_rate(kNode) == 0.5f, "the node's rate is read at the start: 0.5");
}

/// The recorded buy with full bags: the bags are full and the answer is 12, with the units the request asked for; no popup, no bag event, and nothing changes on either side.
static void test_market_goal_full_bags_refuse_the_buy() {
    std::printf("the Marketplace: the goal: with full bags the buy is refused with 12\n");
    MarketDb db;
    std::vector<svc::InventoryItem> full = kit();
    for (int slot = 2; slot < 70; ++slot) full.push_back(make_item(Bag, slot, fi::kSword2H, 5000 + static_cast<uint32_t>(slot)));
    for (svc::InventoryItem& it : full) {
        if (it.container == Bag && it.slot == 1) it.quantity = 20;   // a full stack: nothing joins it
    }
    const svc::Character record = with_start_purse(cyb_record(full));
    db.store_character(record);
    const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 60, kUnitPrice);
    MarketHarness h(record, &db);
    ready_to_trade(h);
    const BuyerState before = state_of(h);
    CHECK(h.s->inventory().first_free(Bag) < 0, "the item bag is full");
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const std::optional<repl::RpcCall> ra = recorded_call(kFullAnswer, true);
    CHECK(ra && ra->decoded, "the recorded answer reads");
    if (!ra || !ra->decoded) return;
    const size_t from = h.got.size();
    h.client_request(purchase_request(market, guid_of_hex(listing), 12), h.pc_ch);
    const std::vector<repl::RpcCall> calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = purchase_answer(calls);
    CHECK(answer != nullptr, "the purchase is answered");
    if (!answer) return;
    CHECK(enum_of(*answer, "Response").value_or(0) == 12 && enum_of(*ra, "Response").value_or(0) == 12, "the answer is 12, INVENTORY_FULL, as the recorded one is");
    CHECK(number_of(*answer, "Quantity").value_or(-1) == 12 && number_of(*ra, "Quantity").value_or(-2) == 12, "the answer carries the 12 units that were asked for, as the recorded one carries its request's");
    const std::optional<repl::RpcParams> built = repl::market_purchase_params(*answer->rpc, guid_of_hex(listing), 12, 12);
    CHECK(built && params_write_same_bits(*answer->rpc, *built, answer->params), "the answer holds the listing, the 12 units and the response 12");
    CHECK(currency_callout(calls) == nullptr && count_calls(calls, "ClientReceiveStorageEvent") == 0 && count_calls(calls, "ClientRecieveBatchedStorageEvents") == 0, "no money popup and no bag event follow a refusal");
    CHECK(state_of(h) == before, "the buyer's bags and purse are the same");
    CHECK(cached_quantity(h, listing) == 60 && db.quantity_of(listing) == 60 && db.status_of(listing) == market_db::kListed, "the listing is the same on both sides");
    CHECK(db.sale_mails(kSeller).empty() && db.collected_of(kNode) == 0 && db.buy_calls == 0, "nothing was stored: no mail, no tax, not even a call");
}

/// The recorded removal: the stack comes back in one batched bag event, no money moves, and the fee is not refunded.
static void test_market_goal_removal_gives_the_stack_back() {
    std::printf("the Marketplace: the goal: a seller removes a listing, the stack comes back and the fee is not refunded\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string listing = db.seed_listing(record.id, "cyb", kNode, fi::kPotion, 8, kUnitPrice);
    const std::string other = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 2, kUnitPrice);
    MarketHarness h(record, &db);
    ready_to_trade(h);
    const int64_t purse = h.s->wallet().copper();
    const int64_t potions = potion_units(h.s->inventory());
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const std::optional<repl::RpcCall> ra = recorded_call(kRemovalAnswer, true);
    CHECK(ra && ra->decoded, "the recorded answer reads");
    if (!ra || !ra->decoded) return;
    const size_t from = h.got.size();
    h.client_request(removal_request(market, guid_of_hex(listing)), h.pc_ch);
    const std::vector<repl::RpcCall> calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = removal_answer(calls);
    CHECK(answer != nullptr, "the removal is answered");
    if (!answer) return;
    CHECK(answer_listing(*answer) == guid_of_hex(listing) && enum_of(*answer, "Response").value_or(0) == enum_of(*ra, "Response").value_or(0), "the answer names the listing, with the recorded response 0");
    const std::optional<repl::RpcParams> built = repl::market_removal_params(*answer->rpc, guid_of_hex(listing), 0);
    CHECK(built && params_write_same_bits(*answer->rpc, *built, answer->params), "the answer holds exactly the listing and the response (as the recorded one does)");
    CHECK(count_calls(calls, "ClientRecieveBatchedStorageEvents") == 1 && count_calls(calls, "ClientReceiveStorageEvent") == 0 && currency_callout(calls) == nullptr, "one batched bag event and no money popup");
    CHECK(potion_units(h.s->inventory()) == potions + 8 && h.s->wallet().copper() == purse, "the 8 units are back in the bags and the purse is the same: nothing is refunded");
    CHECK(cached_quantity(h, listing) == -1 && db.status_of(listing) == market_db::kRemoved, "the listing is gone from the window and REMOVED in the database");
    CHECK(db.units_of(record.id, fi::kPotion) == potions + 8 && db.copper_of(record.id) == purse, "the database holds the bags with the stack in them, and the same purse");
    CHECK(db.sale_mails(record.id).empty() && db.collected_of(kNode) == 0, "no mail and no tax: a removal is no sale");
    // the same removal again, and another player's listing, are answered 5 and change nothing
    const BuyerState before = state_of(h);
    size_t at = h.got.size();
    h.client_request(removal_request(market, guid_of_hex(listing)), h.pc_ch);
    const std::vector<repl::RpcCall> again_calls = pc_calls_since(h, at);
    const repl::RpcCall* again = removal_answer(again_calls);
    CHECK(again && enum_of(*again, "Response").value_or(0) == 5, "a removal of a listing that is gone is answered 5");
    at = h.got.size();
    h.client_request(removal_request(market, guid_of_hex(other)), h.pc_ch);
    const std::vector<repl::RpcCall> theirs_calls = pc_calls_since(h, at);
    const repl::RpcCall* theirs = removal_answer(theirs_calls);
    CHECK(theirs && enum_of(*theirs, "Response").value_or(0) == 5, "a removal of another player's listing is answered 5, like a missing one");
    CHECK(state_of(h) == before && db.status_of(other) == market_db::kListed && cached_quantity(h, other) == 2 && db.remove_calls == 1, "nothing changed, and the database was asked once");
}

// ---- the refusals ------------------------------------------------------------------------------------------------------------------------

static void test_market_refusals_change_nothing() {
    std::printf("the Marketplace: the refusals 5, 8, 9, 13 change nothing on either side\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string ok = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    const std::string mine = db.seed_listing(record.id, "cyb", kNode, fi::kPotion, 3, kUnitPrice);
    const std::string dear = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 100, 5'000'000);      // 500,000,000 copper: more than the purse holds
    const std::string huge = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 1000, 3'000'000);     // a sum of 3 billion: the client cannot show it
    const std::string elsewhere = db.seed_listing(kSeller, "Brannoc", kNode + 1, fi::kPotion, 5, kUnitPrice);
    MarketHarness h(record, &db);
    ready_to_trade(h);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const BuyerState before = state_of(h);
    const auto buy = [&](const std::string& id, int32_t quantity, uint64_t want, const char* what) {
        const size_t from = h.got.size();
        h.client_request(purchase_request(market, guid_of_hex(id), quantity), h.pc_ch);
        const std::vector<repl::RpcCall> calls = pc_calls_since(h, from);
        const repl::RpcCall* answer = purchase_answer(calls);
        CHECK(answer != nullptr && enum_of(*answer, "Response").value_or(99) == want, what);
        CHECK(answer && number_of(*answer, "Quantity").value_or(-1) == quantity, "... and it carries the units that were asked for");
        CHECK(currency_callout(calls) == nullptr && count_calls(calls, "ClientReceiveStorageEvent") == 0 && count_calls(calls, "ClientRecieveBatchedStorageEvents") == 0, "... with no money popup and no bag event");
        CHECK(state_of(h) == before, "... and the buyer's bags and purse are the same");
    };
    buy(std::string(32, 'e'), 1, 5, "a listing that is not there is answered 5");
    buy(elsewhere, 1, 5, "a listing of another market is answered 5");
    buy(ok, 0, 8, "no units are answered 8");
    buy(ok, 11, 8, "more units than the listing holds are answered 8");
    buy(ok, -3, 8, "negative units are answered 8");
    buy(mine, 1, 9, "the buyer's own listing is answered 9");
    buy(dear, 1, 13, "a price the purse cannot pay is answered 13");
    buy(huge, 1000, 13, "a sum the client's arithmetic cannot show is answered 13");
    CHECK(cached_quantity(h, ok) == 10 && cached_quantity(h, dear) == 100 && cached_quantity(h, mine) == 3 && db.buy_calls == 0, "the listings are the same and the database was not asked");
    // another market's guid is ignored: no answer at all; so is a purchase with no window open
    const repl::GuidValue other_market = ::aoc::worldd::market::marketplace_guid(kNode + 7);
    size_t from = h.got.size();
    h.client_request(purchase_request(other_market, guid_of_hex(ok), 1), h.pc_ch);
    CHECK(purchase_answer(pc_calls_since(h, from)) == nullptr && state_of(h) == before, "a purchase naming another market is ignored");
    MarketHarness closed(buyer_record(), &db);
    closed.play();
    closed.run(milliseconds(1500));
    from = closed.got.size();
    closed.client_request(purchase_request(market, guid_of_hex(ok), 1), closed.pc_ch);
    CHECK(purchase_answer(pc_calls_since(closed, from)) == nullptr && closed.s->wallet().copper() == kStartPurse && db.buy_calls == 0, "a purchase with no window open is ignored");
}

// ---- the world keeps one step in flight ------------------------------------------------------------------------------------------------

static void test_market_one_step_in_flight() {
    std::printf("the Marketplace: one step in flight for a listing and for a character\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string l1 = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    const std::string l2 = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    db.hold_buy = true;
    MarketHarness h(record, &db);
    ready_to_trade(h);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(l1), 4), true)});
    CHECK(db.wait_started(3000), "the purchase reached the database");
    for (int i = 0; i < 3; ++i) h.step();
    CHECK(purchase_answer(pc_calls_since(h, from)) == nullptr, "the client is told nothing before the database answers");
    CHECK(h.s->market_pending() == 1 && h.s->market_save_in_flight(), "the step is in flight");
    // the same purchase twice (a double submit) is answered 3 and never reaches the database; a purchase of another listing waits its turn behind the first (a cart's second line)
    from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(l1), 4), true)});
    h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(l2), 1), true)});
    for (int i = 0; i < 4; ++i) h.step();
    size_t threes = 0;
    for (const repl::RpcCall& c : pc_calls_since(h, from)) {
        if (c.rpc && std::string(c.rpc->name) == "ClientMarketplaceItemPurchaseResponse" && enum_of(c, "Response").value_or(0) == 3) ++threes;
    }
    CHECK(threes == 1, "the same purchase again is answered 3");
    {
        std::lock_guard<std::mutex> lock(db.mu);
        CHECK(db.buy_calls == 1, "the database was asked once: the purchase of the other listing waits for the first one's answer");
    }
    CHECK(h.s->market_pending() == 1 && h.s->market_queued() == 1, "one step in flight and one waiting");
    db.release_all();
    h.settle();
    CHECK(h.s->market_pending() == 0 && h.s->market_queued() == 0 && !h.s->market_save_in_flight(), "both steps landed");
    CHECK(h.s->wallet().copper() == purse - 600 - 150 && potion_units(h.s->inventory()) == 5 + 4 + 1,
          "the first purchase is made once (400 and 200 tax paid, 4 units in the bags) and then the second one's unit (100 and 50 tax)");
    CHECK(db.buy_calls == 2 && cached_quantity(h, l1) == 6 && cached_quantity(h, l2) == 9, "two calls, and the listings show their 6 and 9 units");
}

/// A second buyer's purchase of the listing a first buyer's purchase is in flight for is answered 3; once the first lands the second is served from what is left.
static void test_market_two_buyers_of_one_listing() {
    std::printf("the Marketplace: two buyers of one listing: the second waits for the first\n");
    MarketDb db;
    db.store_character(buyer_record());
    db.store_character(second_record());
    const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    db.hold_buy = true;
    MarketHarness h(buyer_record(), &db);
    ready_to_trade(h);
    MarketPeer peer(h, second_record());
    peer.play();
    peer.request(interact(market_component(h.fx.world->registry(), h.manager)), peer.pawn_ch);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(listing), 10), true)});
    CHECK(db.wait_started(3000), "the first buyer's purchase reached the database");
    size_t from = peer.got.size();
    peer.request(purchase_request(market, guid_of_hex(listing), 5), peer.pc_ch);
    const std::vector<repl::RpcCall> answer_calls = market_calls_since(peer.got, peer.pc_ch, from);
    const repl::RpcCall* answer = purchase_answer(answer_calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 3, "the second buyer is answered 3 while the first's step is in flight");
    CHECK(peer.s->wallet().copper() == kStartPurse && db.buy_calls == 1, "nothing was taken from him and the database was asked once");
    db.release_all();
    h.settle();
    from = peer.got.size();
    peer.request(purchase_request(market, guid_of_hex(listing), 5), peer.pc_ch);
    const std::vector<repl::RpcCall> later_calls = market_calls_since(peer.got, peer.pc_ch, from);
    const repl::RpcCall* later = purchase_answer(later_calls);
    CHECK(later && enum_of(*later, "Response").value_or(0) == 5, "once the first buyer has all 10 units the second is answered 5: no longer available");
    CHECK(peer.s->wallet().copper() == kStartPurse && potion_units(peer.s->inventory()) == 5, "the second buyer paid nothing and holds what he held");
    CHECK(h.s->wallet().copper() == kStartPurse - 1500 && db.sale_mails(kSeller).size() == 1 && db.collected_of(kNode) == 500, "the first buyer paid 1000 and 500 tax, once");
}

/// The seller is online: a removal while a purchase of the same listing is in flight is answered 3; the seller is told of the sale's mail at once; a removal after it takes the
/// units that are left.
static void test_market_removal_while_a_purchase_is_in_flight() {
    std::printf("the Marketplace: a seller's removal while a part buy is unanswered\n");
    MarketDb db;
    const svc::Character seller = buyer_record();
    db.store_character(seller);
    db.store_character(second_record());
    const std::string listing = db.seed_listing(seller.id, "cyb", kNode, fi::kPotion, 10, kUnitPrice);
    db.hold_buy = true;
    MarketHarness h(seller, &db);
    ready_to_trade(h);
    MarketPeer buyer(h, second_record());
    buyer.play();
    buyer.request(interact(market_component(h.fx.world->registry(), h.manager)), buyer.pawn_ch);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    buyer.client_sends({buyer.client.actor(buyer.pc_ch, purchase_request(market, guid_of_hex(listing), 4), true)});
    CHECK(db.wait_started(3000), "the buyer's part buy reached the database");
    const int64_t potions = potion_units(h.s->inventory());
    size_t from = h.got.size();
    h.client_request(removal_request(market, guid_of_hex(listing)), h.pc_ch);
    const std::vector<repl::RpcCall> refused_calls = pc_calls_since(h, from);
    const repl::RpcCall* refused = removal_answer(refused_calls);
    CHECK(refused && enum_of(*refused, "Response").value_or(0) == 3, "the seller's removal is answered 3 while the part buy is unanswered");
    CHECK(potion_units(h.s->inventory()) == potions && db.remove_calls == 0, "nothing came back to the bags and the database was not asked");
    db.release_all();
    buyer.settle();
    for (int i = 0; i < 400 && h.s->mails().empty(); ++i) h.step();
    CHECK(cached_quantity(h, listing) == 6, "the window shows the 6 units that are left");
    CHECK(h.s->mails().size() == 1 && h.s->mails()[0].money == 400 && h.s->unread_mail_count() == 1, "the seller is told of the sale mail at once: one unread mail, with the 400 copper attached");
    from = h.got.size();
    h.client_request(removal_request(market, guid_of_hex(listing)), h.pc_ch);
    const std::vector<repl::RpcCall> done_calls = pc_calls_since(h, from);
    const repl::RpcCall* done = removal_answer(done_calls);
    CHECK(done && enum_of(*done, "Response").value_or(9) == 0, "a removal after the sale takes the units that are left");
    CHECK(potion_units(h.s->inventory()) == potions + 6 && db.status_of(listing) == market_db::kRemoved, "the 6 units are back in the bags, the listing is REMOVED");
    CHECK(db.sale_mails(seller.id).size() == 1 && db.sale_mails(seller.id)[0].money == 400, "the 400 copper of the 4 units that were sold stay in the seller's mail");
}


AOC_REGISTER_TEST(test_market_tax_is_the_clients_float_formula);
AOC_REGISTER_TEST(test_market_recorded_requests_and_answers);
AOC_REGISTER_TEST(test_market_goal_buy_all_or_part_of_a_stack);
AOC_REGISTER_TEST(test_market_goal_full_bags_refuse_the_buy);
AOC_REGISTER_TEST(test_market_goal_removal_gives_the_stack_back);
AOC_REGISTER_TEST(test_market_refusals_change_nothing);
AOC_REGISTER_TEST(test_market_one_step_in_flight);
AOC_REGISTER_TEST(test_market_two_buyers_of_one_listing);
AOC_REGISTER_TEST(test_market_removal_while_a_purchase_is_in_flight);
