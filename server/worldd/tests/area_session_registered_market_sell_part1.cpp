// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_market_sell_part1.cpp: registered Marketplace listing, fee, header and cap tests
// ============================================================================
#include "area_session_market_helpers.h"

static void test_marketplace_sell_takes_the_units() {
    std::printf("the Marketplace: a listing takes its units from the stack\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->item_record_id == fi::kPotion && held->quantity == 5, "the bag holds a stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);

    size_t from = h.got.size();
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);
    auto calls = pc_calls_since(h, from);
    CHECK(count_calls(calls, "ClientMarketplaceItemRegistrationResponse") == 1, "the listing is answered once");
    const svc::InventoryItem* after = h.s->inventory().at(Bag, 1);
    CHECK(after && after->quantity == 3, "two of the five leave the bag, three stay");
    CHECK(check_remove(calls, stack, 1, 2), "the client is told of the two units leaving by one Remove event of the stack");

    // the same stack again: a second listing comes from it and leaves one
    from = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*after), 2, kPrice), h.pc_ch);
    const svc::InventoryItem* rest = h.s->inventory().at(Bag, 1);
    CHECK(count_calls(pc_calls_since(h, from), "ClientMarketplaceItemRegistrationResponse") == 1 && rest && rest->quantity == 1, "a second listing from the same stack leaves one");

    // the whole rest: the slot is empty
    const repl::ItemInstance last = items::to_instance(*rest);
    from = h.got.size();
    h.client_request(sell_request(market, last, 1, kPrice), h.pc_ch);
    calls = pc_calls_since(h, from);
    CHECK(count_calls(calls, "ClientMarketplaceItemRegistrationResponse") == 1, "the whole rest is answered once");
    CHECK(h.s->inventory().at(Bag, 1) == nullptr && h.s->inventory().find_guid(items::guid_hex(stack.guid)) == nullptr, "a whole stack listed leaves its slot empty");
    CHECK(check_remove(calls, last, 1, 1), "the last unit leaves by one Remove event of the stack as it was");
}

static void test_marketplace_listing_fee() {
    std::printf("the Marketplace: the listing fee\n");
    const items::ItemRarityFacts bands = items::default_rarity_facts();
    // every recorded listing: the quality is the stack's, the level the item record's
    CHECK(market::listing_fee(bands, 6, 1, 1, 100) == 10, "Ruby (quality 6, Uncommon, level 1), 1 x 100 copper: 10");
    CHECK(market::listing_fee(bands, 1, 1, 1, 50) == 5, "Rough Ruby (quality 1, Common, level 1), 1 x 50 copper: 5");
    CHECK(market::listing_fee(bands, 16, 1, 1, 105) == 15, "Rough Ruby (quality 16, Rare, level 1), 1 x 105 copper: 15");
    CHECK(market::listing_fee(bands, 1, 10, 1, 200) == 50, "Rough Halcyonite (quality 1, Common, level 10), 1 x 200 copper: 50");
    CHECK(market::listing_fee(bands, 8, 1, 1, 1) == 10, "Enchanted River Rune (quality 8, Uncommon, level 1), 1 x 1 copper: the 10 item minimum");
    CHECK(market::listing_fee(bands, 8, 1, 1, 10000) == 500, "the same rune, 1 x 10,000 copper: 500");
    CHECK(market::listing_fee(bands, 8, 1, 1, 100) == 10, "the same rune, 1 x 100 copper: the 10 item minimum");
    CHECK(market::listing_fee(bands, 8, 1, 2, 1) == 10, "the same rune, 2 x 1 copper: the 10 item minimum");
    CHECK(market::listing_fee(bands, 51, 13, 1, 2000) == 325, "Dustbound Ring (quality 51, Epic, level 13), 1 x 2,000 copper: 325");
    // the rounding of the price part; a level of 0 takes the item minimum out, so the fee is the price part alone
    CHECK(market::listing_fee(bands, 1, 0, 1, 100) == 5, "5% of 100 copper, rounded up: 5");
    CHECK(market::listing_fee(bands, 1, 0, 1, 105) == 6, "5% of 105 copper, rounded up: 6");
    CHECK(market::listing_fee(bands, 1, 0, 1, 50) == 3, "5% of 50 copper, rounded up: 3");
    CHECK(market::listing_fee(bands, 1, 0, 1, 200) == 10, "5% of 200 copper, rounded up: 10");
    CHECK(market::listing_fee(bands, 1, 0, 1, 10000) == 500, "5% of 10,000 copper, rounded up: 500");
    CHECK(market::listing_fee(bands, 1, 0, 1, 1) == 1, "5% of 1 copper, rounded up: 1");
    CHECK(market::listing_fee(bands, 1, 0, 2, 1) == 1, "5% of 2 copper, rounded up: 1");
    CHECK(market::listing_fee(bands, 1, 0, 21, 1) == 2, "5% of 21 copper, rounded up: 2");
    CHECK(market::listing_fee(bands, 1, 0, 30, 1000000) == 1000000, "5% of 30 x 1,000,000 copper is held at 1,000,000");
    // RarityMin/RarityMax hold the rarity the record shows, not the quality's own band
    items::ItemRarityFacts at_least_epic = bands;
    at_least_epic.rarity_min = 4;
    CHECK(market::listing_fee(at_least_epic, 1, 1, 1, 100) == 25, "a record whose RarityMin is above the quality's band reads Epic: (4 + 1) x 1 x 5 = 25");
    items::ItemRarityFacts at_most_common = bands;
    at_most_common.rarity_max = 0;
    CHECK(market::listing_fee(at_most_common, 51, 1, 1, 100) == 5, "a record whose RarityMax is below the quality's band reads Common: 5, not the Epic 25");
}

static void test_marketplace_sell_answer() {
    std::printf("the Marketplace: the registration answer\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const double issue = h.s->sync_now(h.t);
    size_t from = h.got.size();
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(answer != nullptr, "one ClientMarketplaceItemRegistrationResponse is sent");
    if (!answer) return;
    CHECK(enum_of(*answer, "Response").value_or(99) == 0, "Response 0: the listing was made");
    check_listing(*answer, character_guid(h), "cyb", fi::kPotion, 2, kPrice);
    CHECK(std::fabs(double_of(*answer, "Item.IssueDate").value_or(-1) - issue) < 1e-9, "the issue date is now on the client's clock");
    const double expiry = double_of(*answer, "Item.ExpirationDate").value_or(-1);
    CHECK(std::fabs(expiry - (issue + kLifeSeconds)) < 1e-9, "the listing expires three days after it is listed");
    CHECK(!(word_of(*answer, "Item.MarketplaceItemGuid.A") == stack.guid.a && word_of(*answer, "Item.MarketplaceItemGuid.B") == stack.guid.b &&
            word_of(*answer, "Item.MarketplaceItemGuid.C") == stack.guid.c && word_of(*answer, "Item.MarketplaceItemGuid.D") == stack.guid.d),
          "the listing's guid is not the stack's instance guid");
}

static void test_marketplace_sell_charges_the_fee() {
    std::printf("the Marketplace: a listing takes its fee from the seller's money\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->item_record_id == fi::kPotion && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    // the potion is Common at quality 1 and level 1: its minimum is (0 + 1) x 1 x 5 = 5; 5% of 2 x 10,000 is 1,000
    const int64_t fee = 1000;
    const int64_t before = h.s->wallet().copper();
    CHECK(before == kStartPurse, "the seller starts with the 21 gold start purse");
    const size_t from = h.got.size();
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(1) == 0, "the listing is made");
    CHECK(h.s->wallet().copper() == before - fee, "the fee leaves the seller's money");
    const repl::RpcCall* callout = currency_callout(calls);
    CHECK(callout != nullptr, "one money popup is sent");
    if (callout) {
        CHECK(number_of(*callout, "CurrencyTierDefGuid").value_or(0) == items::kMoneyTier, "the popup is in the Money tier");
        CHECK(number_of(*callout, "Delta").value_or(0) == -fee, "the popup shows the fee as a loss");
    }
    const svc::InventoryItem* after = h.s->inventory().at(Bag, 1);
    CHECK(after && after->quantity == 3, "the listed two units leave the bag");
    CHECK(h.s->inventory_dirty() && h.s->inventory_changed(), "the bag is marked for saving");
}

static void test_marketplace_sell_refused_without_the_fee() {
    std::printf("the Marketplace: a seller who cannot pay the fee is refused\n");
    svc::Character poor = cyb_record();
    poor.wallet.push_back({items::kCopperCurrency, 0});
    MarketHarness h(poor);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    CHECK(h.s->wallet().copper() == 0, "the seller has no money");
    const size_t listings = h.fx.world->market_listings()->size();
    const size_t from = h.got.size();
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 13, "the listing is refused with CURRENCY_NOT_FOUND (13)");
    CHECK(h.s->wallet().copper() == 0, "the refusal takes no money");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->quantity == 5 && still->instance_guid == items::guid_hex(stack.guid), "the refusal keeps the stack");
    CHECK(h.fx.world->market_listings()->size() == listings, "the refusal makes no listing");
    CHECK(currency_callout(calls) == nullptr, "the refusal sends no money popup");
    CHECK(!h.s->failed(), "the session lives");
}

static void test_marketplace_delist_refunds_nothing() {
    std::printf("the Marketplace: a removal refunds nothing\n");
    MarketDb db;
    db.store_character(with_start_purse(cyb_record()));
    MarketHarness h(with_start_purse(cyb_record()), &db);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t fee = 1000;   // the same potion rule as above
    const int64_t before = h.s->wallet().copper();
    const size_t from = h.got.size();
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(answer != nullptr, "the listing is answered");
    if (!answer) return;
    CHECK(h.s->wallet().copper() == before - fee, "the listing takes its fee");
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    CHECK(pc.rpc("ServerRequestMarketplaceItemRemoval") != nullptr, "the client's removal call is in the schema");
    const repl::GuidValue listing = listing_guid(*answer);
    const size_t removal_from = h.got.size();
    h.client_request(removal_request(market, listing), h.pc_ch);
    const auto removal_calls = pc_calls_since(h, removal_from);
    const repl::RpcCall* removed = call_named(removal_calls, "ClientMarketplaceItemRemovalResponse");
    CHECK(removed && enum_of(*removed, "Response").value_or(9) == 0, "the removal is answered 0");
    CHECK(count_calls(removal_calls, "ClientShowCurrencyCallout") == 0, "a removal sends no money popup");
    CHECK(h.s->wallet().copper() == before - fee, "a removal refunds nothing");
    CHECK(h.s->inventory().count_of(fi::kPotion) == 5, "the units are back in the bags");
    CHECK(!h.s->failed(), "the removal keeps the session");
}

static void test_marketplace_recorded_registration() {
    std::printf("the Marketplace: a recorded registration answer reads to its last bit\n");
    static const char* kHex =
        "f3acec4aa0c5000092aa0c8b969536dd7bb17f0a9d87870a1c000000a2d2f2c2dcc2a6eae0e0dee4e80080eca0cbff9cf2234c277f247f3ca7da0300b028699ea75009983100000000000000c00601000000446ac554482611e6429939954e05fda302c880e9643579230000000000000000000000000000000088d48aa9904c22cc8532732a9d0afa47059001d3c96af246000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000001e00000088eae6e8c4deeadcc840a4d2dcce00020000000000caba1ec853a8027267505f56aa0ca00f000000000000a0e267262e94d482a0e267264e91d58200";
    const std::vector<uint8_t> bits = recorded_bytes(kHex);
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ClientMarketplaceItemRegistrationResponse");
    CHECK(rpc != nullptr, "the client's registration answer is in the schema");
    if (!rpc) return;
    size_t pos = 0;
    const auto params = repl::read_rpc_params(*rpc, bits.data(), 2069, pos);
    CHECK(params && pos == 2069, "the recorded parameters read to their last bit (2069/2069)");
    if (!params) return;
    repl::RpcCall c;
    c.rpc = rpc;
    c.params = *params;
    c.decoded = true;
    c.param_bits = 2069;
    CHECK(number_of(c, "Item.NodeGuid").value_or(0) == 108646121231993ll, "the recorded listing names its node");
    CHECK(text_of(c, "Item.PlayerName") == "QiyanaSupport", "the recorded listing names its seller");
    const auto* item = repl::rpcf::as<repl::ItemInstance>(repl::rpcf::value_of(*c.rpc, c.params, "Item.Item"));
    CHECK(item && item->has_item && item->record_id == 6064633023086460928ull && item->quantity == 1 && item->quality == 51 && item->enchantment_level == 6,
          "the recorded item is the Dustbound Ring stack (quantity 1, quality 51, enchantment 6)");
    CHECK(text_of(c, "Item.ItemName") == "Dustbound Ring", "the recorded listing carries the item's name");
    const repl::CurrencyContainer* price = price_of(c, "Item.PricePerUnit");
    CHECK(price && price->entries.size() == 1 && price->entries[0].tier == items::kMoneyTier && price->entries[0].type_id == kMoneyTierType && price->entries[0].amount == 2000,
          "the recorded price is 2000 copper keyed by the Money tier");
    CHECK(std::fabs(double_of(c, "Item.IssueDate").value_or(-1) - 13783224.600090653) < 1e-6, "the recorded issue date is on the client's clock");
    CHECK(std::fabs(double_of(c, "Item.ExpirationDate").value_or(-1) - 14042424.600090653) < 1e-6, "the recorded listing expires three days later");
    CHECK(enum_of(c, "Item.Status").value_or(99) == 0, "the recorded listing is LISTED");
    CHECK(enum_of(c, "Response").value_or(0) == 0, "the recorded answer's Response is the default 0");
}

static void test_marketplace_sell_refusals() {
    std::printf("the Marketplace: a refused listing keeps the items\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    repl::ItemInstance ghost = stack;
    ghost.guid = repl::GuidValue{1, 2, 3, 4};
    repl::GuidValue foreign = market;
    foreign.c = 0;

    const auto refuse = [&](const BunchWriter& request, uint64_t expected, const char* what) {
        const size_t from = h.got.size();
        h.client_request(request, h.pc_ch);
        const auto calls = pc_calls_since(h, from);
        const repl::RpcCall* answer = registration_answer(calls);
        CHECK(answer != nullptr, what);
        if (answer) CHECK(enum_of(*answer, "Response").value_or(0) == expected, what);
        const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
        CHECK(still && still->quantity == 5 && still->instance_guid == items::guid_hex(stack.guid), what);
        CHECK(!h.s->failed(), what);
        bool closed = false;
        for (size_t i = from; i < h.got.size(); ++i) closed = closed || h.got[i].close;
        CHECK(!closed, what);
    };
    refuse(sell_request(market, stack, 0, kPrice), 8, "a quantity of zero is refused with INVALID_QUANTITY (8) and takes nothing");
    refuse(sell_request(market, stack, 6, kPrice), 8, "a quantity above the stack is refused with INVALID_QUANTITY (8) and takes nothing");
    refuse(sell_request(market, stack, 2, 0), 13, "a price of zero is refused with CURRENCY_NOT_FOUND (13) and takes nothing");
    refuse(sell_request(market, ghost, 2, kPrice), 5, "an item the seller does not have is refused with ITEM_NOT_FOUND (5) and takes nothing");
    // a guid that is not the opened Manager's market is ignored, as the game's access check does
    const size_t from = h.got.size();
    h.client_request(sell_request(foreign, stack, 2, kPrice), h.pc_ch);
    CHECK(registration_answer(pc_calls_since(h, from)) == nullptr, "a foreign market guid is ignored");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->quantity == 5 && still->instance_guid == items::guid_hex(stack.guid), "the ignored foreign market takes nothing");
    CHECK(!h.s->failed(), "the ignored foreign market keeps the connection");
}

static void test_marketplace_buy_tab_headers() {
    std::printf("the Marketplace: the Buy tab's storefronts\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);

    // a market with no listing answers with no header, complete
    size_t from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    auto calls = pc_calls_since(h, from);
    const repl::RpcCall* headers = call_named(calls, "ClientReceiveMarketplaceHeaders");
    CHECK(headers != nullptr && array_of(*headers, "Headers") == nullptr, "a market with no listing answers with no storefront header");
    if (headers) {
        const auto* complete = repl::rpcf::as<bool>(repl::rpcf::value_of(*headers->rpc, headers->params, "bComplete"));
        CHECK(complete && *complete, "the empty storefront list says it is complete");
    }

    const double issue = h.s->sync_now(h.t);
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);

    from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    calls = pc_calls_since(h, from);
    headers = call_named(calls, "ClientReceiveMarketplaceHeaders");
    CHECK(headers != nullptr, "the window's storefront request is answered with ClientReceiveMarketplaceHeaders");
    if (headers) {
        CHECK(headers->decoded, "the headers packet reads with the client's schema");
        CHECK(number_of(*headers, "NodeId").value_or(0) == kNode, "the headers name the market's node");
        const repl::ArrayValue* list = array_of(*headers, "Headers");
        CHECK(list && list->elements.size() == 1, "one storefront header for the one seller with a listing");
        if (list && list->elements.size() == 1) {
            const repl::ElementState& e = list->elements[0];
            const repl::GuidValue seller = character_guid(h);
            CHECK(member_number(*headers, "Headers", e, "Headers.NodeGuid").value_or(0) == kNode, "the storefront is at the market's node");
            CHECK(member_word(*headers, "Headers", e, "Headers.PlayerGuid.A") == seller.a && member_word(*headers, "Headers", e, "Headers.PlayerGuid.B") == seller.b &&
                      member_word(*headers, "Headers", e, "Headers.PlayerGuid.C") == seller.c && member_word(*headers, "Headers", e, "Headers.PlayerGuid.D") == seller.d,
                  "the storefront is the seller's");
            CHECK(member_text(*headers, "Headers", e, "Headers.PlayerName") == "cyb", "the storefront carries his name");
            CHECK(member_text(*headers, "Headers", e, "Headers.Description") == "cyb's Storefront", "the storefront is described as his");
            const auto* date = repl::rpcf::as<double>(member_of(*headers, "Headers", e, "Headers.IssueDate"));
            CHECK(date && std::fabs(*date - issue) < 1e-9, "the storefront's issue date is its first listing's");
            const auto* city = repl::rpcf::as<bool>(member_of(*headers, "Headers", e, "Headers.bIsCityNodeHeader"));
            CHECK(city && !*city, "the storefront is no city node's header");
        }
        CHECK(enum_of(*headers, "HeaderVersion").value_or(0) == 1843, "the headers carry the storefront version the client knows (1843)");
        CHECK(repl::rpcf::value_of(*headers->rpc, headers->params, "SearchItemString") == nullptr, "no text search filtered the list");
        CHECK(enum_of(*headers, "ItemRarity").value_or(0) == 7, "the rarity filter is the client's own unfiltered value (7)");
        const auto* complete = repl::rpcf::as<bool>(repl::rpcf::value_of(*headers->rpc, headers->params, "bComplete"));
        CHECK(complete && *complete, "the last page says it is complete");
    }
    CHECK(count_calls(calls, "ClientReceiveMarketplaceData") == 0, "the storefront request answers headers only");
}

static void test_marketplace_recorded_headers() {
    std::printf("the Marketplace: a recorded storefront row and the page tail read to their last bits\n");
    static const char* kHeader =
        "79567625d0620000263d7d64f64afaf462d7c7bb272e6af006000000616c7573690013000000616c75736927732053746f726566726f6e7400a2066dce0f376a4100";
    static const char* kTail = "670e000000000000bc";
    const std::vector<uint8_t> header = recorded_bytes(kHeader);
    const std::vector<uint8_t> tail = recorded_bytes(kTail);
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ClientReceiveMarketplaceHeaders");
    CHECK(rpc != nullptr, "the client's headers call is in the schema");
    if (!rpc) return;
    BunchWriter payload;
    payload.write_bit(0);          // NodeId left at its default
    payload.write_bit(1);          // the headers array is present
    payload.write_bits(1, 16);     // one header
    payload.write_bit_range(header.data(), 0, 521);
    payload.write_bit_range(tail.data(), 0, 72);
    size_t pos = 0;
    const auto params = repl::read_rpc_params(*rpc, payload.data(), payload.bit_pos(), pos);
    CHECK(params && pos == payload.bit_pos(), "the recorded row and tail read with the client's schema to the last bit");
    if (!params) return;
    const repl::ArrayValue* list = repl::rpcf::as<repl::ArrayValue>(repl::rpcf::value_of(*rpc, *params, "Headers"));
    CHECK(list && list->elements.size() == 1, "the recorded page holds its one header");
    if (list && list->elements.size() == 1) {
        repl::RpcCall c;
        c.rpc = rpc;
        c.params = *params;
        const repl::ElementState& e = list->elements[0];
        CHECK(member_number(c, "Headers", e, "Headers.NodeGuid").value_or(0) == 108646121231993ll, "the recorded header names its node");
        CHECK(member_text(c, "Headers", e, "Headers.PlayerName") == "alusi", "the recorded header names its seller");
        CHECK(member_text(c, "Headers", e, "Headers.Description") == "alusi's Storefront", "the recorded storefront is described as the seller's");
        const auto* date = repl::rpcf::as<double>(member_of(c, "Headers", e, "Headers.IssueDate"));
        CHECK(date && std::fabs(*date - 13744254.450808827) < 1e-6, "the recorded storefront's issue date reads");
        const auto* city = repl::rpcf::as<bool>(member_of(c, "Headers", e, "Headers.bIsCityNodeHeader"));
        CHECK(city && !*city, "the recorded storefront is no city node's header");
    }
    CHECK(enum_of((repl::RpcCall{rpc, *params, true, 0, payload.bit_pos()}), "HeaderVersion").value_or(0) == 1843, "the recorded page tail carries version 1843");
    CHECK(enum_of((repl::RpcCall{rpc, *params, true, 0, payload.bit_pos()}), "ItemRarity").value_or(0) == 7, "the recorded page tail carries the unfiltered rarity 7");
    const auto* complete = repl::rpcf::as<bool>(repl::rpcf::value_of(*rpc, *params, "bComplete"));
    CHECK(complete && *complete, "the recorded page tail says it is complete");
}

static void test_marketplace_data_layout();

static void test_marketplace_sell_tab_data() {
    std::printf("the Marketplace: the seller's own storefront data\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const repl::GuidValue seller = character_guid(h);
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);

    const size_t from = h.got.size();
    h.client_request(data_request(market, seller, true), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* data = call_named(calls, "ClientReceiveMarketplaceData");
    CHECK(data != nullptr, "the data request with his own guid is answered with ClientReceiveMarketplaceData");
    if (!data) return;
    CHECK(data->decoded, "the data packet reads with the client's schema");
    CHECK(word_of(*data, "PlayerGuid.A") == seller.a && word_of(*data, "PlayerGuid.B") == seller.b && word_of(*data, "PlayerGuid.C") == seller.c && word_of(*data, "PlayerGuid.D") == seller.d,
          "the data is the seller's");
    const repl::ArrayValue* list = array_of(*data, "MarketplaceItemData");
    CHECK(list && list->elements.size() == 1, "the seller has one listing");
    if (list && list->elements.size() == 1) {
        const repl::ElementState& e = list->elements[0];
        CHECK(member_number(*data, "MarketplaceItemData", e, "MarketplaceItemData.NodeGuid").value_or(0) == kNode, "his listing is at this market");
        const auto* item = repl::rpcf::as<repl::ItemInstance>(member_of(*data, "MarketplaceItemData", e, "MarketplaceItemData.Item"));
        CHECK(item && item->record_id == static_cast<uint64_t>(fi::kPotion) && item->quantity == 2, "his listing carries his two units");
        const auto* price = repl::rpcf::as<repl::CurrencyContainer>(member_of(*data, "MarketplaceItemData", e, "MarketplaceItemData.PricePerUnit"));
        CHECK(price && price->entries.size() == 1 && price->entries[0].amount == kPrice, "his listing is at his price");
    }
    test_marketplace_data_layout();
}

static void test_marketplace_two_sellers() {
    std::printf("the Marketplace: two players list at one market\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the first seller's bag holds the stack of five");
    if (!held) return;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_request(sell_request(market, items::to_instance(*held), 1, kPrice), h.pc_ch);

    svc::Character second = with_start_purse(cyb_record());
    second.id = "0000000000000000000000000000c0b0";
    second.name = "bob";
    MarketPeer peer(h, second);
    peer.play();
    peer.request(interact(market_component(h.fx.world->registry(), h.manager)), peer.pawn_ch);
    const svc::InventoryItem* peer_held = peer.s->inventory().at(Bag, 1);
    CHECK(peer_held && peer_held->quantity == 5, "the second seller's bag holds its stack of five");
    if (peer_held) peer.request(sell_request(market, items::to_instance(*peer_held), 1, kPrice + 1), peer.pc_ch);

    size_t from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* headers = call_named(calls, "ClientReceiveMarketplaceHeaders");
    CHECK(headers != nullptr, "the storefront list is answered");
    if (headers) {
        const repl::ArrayValue* list = array_of(*headers, "Headers");
        CHECK(list && list->elements.size() == 2, "one storefront header for each of the two sellers");
        if (list && list->elements.size() == 2) {
            CHECK(member_text(*headers, "Headers", list->elements[0], "Headers.PlayerName") == "cyb" &&
                      member_text(*headers, "Headers", list->elements[1], "Headers.PlayerName") == "bob",
                  "both storefronts carry their sellers' names");
        }
    }

    from = peer.got.size();
    peer.request(data_request(market, character_guid(h), true), peer.pc_ch);
    const auto peer_calls = market_calls_since(peer.got, peer.pc_ch, from);
    const repl::RpcCall* data = call_named(peer_calls, "ClientReceiveMarketplaceData");
    CHECK(data != nullptr, "the second seller sees the first seller's storefront data");
    if (data) {
        const repl::ArrayValue* list = array_of(*data, "MarketplaceItemData");
        CHECK(list && list->elements.size() == 1 && member_word(*data, "MarketplaceItemData", list->elements[0], "MarketplaceItemData.PlayerGuid.B") == character_guid(h).b,
              "the first seller's listing is in it");
    }
}

static void test_marketplace_other_market() {
    std::printf("the Marketplace: a listing at another node's market\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue here = ::aoc::worldd::market::marketplace_guid(kNode);
    const repl::GuidValue elsewhere = ::aoc::worldd::market::marketplace_guid(kOtherNode);
    h.client_request(sell_request(here, stack, 1, kPrice), h.pc_ch);
    const size_t from = h.got.size();
    h.client_request(sell_request(elsewhere, stack, 1, kPrice + 1), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    CHECK(registration_answer(calls) == nullptr, "a listing at another node's market is ignored: the window is not open there");
    const svc::InventoryItem* after = h.s->inventory().at(Bag, 1);
    CHECK(after && after->quantity == 4, "the refused listing at another market takes nothing");

    const size_t at = h.got.size();
    h.client_request(market_headers_request(elsewhere, 1843), h.pc_ch);
    CHECK(count_calls(pc_calls_since(h, at), "ClientReceiveMarketplaceHeaders") == 0, "the other market's storefront is not answered either");
}

/// A kit with one quest item (the storage the client shows in its quest tab).
static svc::Character quest_record() {
    std::vector<svc::InventoryItem> items = kit();
    items.push_back(make_item(svc::ItemContainer::Quest, 0, fi::kPotion, 777, 1));
    return cyb_record(std::move(items));
}

/// A kit whose potion stack holds eleven units: ten listings fit, the eleventh must be refused.
static svc::Character eleven_record() {
    std::vector<svc::InventoryItem> items = kit();
    for (svc::InventoryItem& it : items) {
        if (it.container == Bag && it.slot == 1) it.quantity = 11;
    }
    return cyb_record(std::move(items));
}

/// A listing's answer as the emulator's reader reads it back: every FMarketplaceItemData member is present and reads.
static void test_marketplace_data_layout() {
    std::printf("the Marketplace: the data answer's layout\n");
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ClientReceiveMarketplaceData");
    CHECK(rpc != nullptr, "the client's data call is in the schema");
    if (!rpc) return;
    repl::MarketListing l;
    l.node = 108646121231993ll;
    l.seller = repl::GuidValue{0u, 0x11223344u, 0x55667788u, 0x99aabbccu};
    l.seller_name = "QiyanaSupport";
    l.guid = repl::GuidValue{0x0a000001u, 0x0b000002u, 0x0c000003u, 0x0d000004u};
    l.item.has_item = true;
    l.item.record_id = 6064633023086460928ull;
    l.item.quantity = 1;
    l.item.quality = 51;
    l.item.enchantment_level = 6;
    l.item_name = "Dustbound Ring";
    l.price.entries.push_back({items::kMoneyTier, kMoneyTierType, 2000});
    l.issue_date = 13783224.600090653;
    l.expiration_date = 14042424.600090653;
    l.status = 0;
    const repl::MarketListing one[1] = {l};
    const std::optional<repl::RpcParams> params = repl::market_data_params(*rpc, l.seller, one);
    CHECK(params.has_value(), "the data answer for a recorded listing builds");
    if (!params) return;
    BunchWriter w;
    bool failed = false;
    repl::write_rpc_params(*rpc, *params, w, {}, &failed);
    CHECK(!failed, "the data answer writes");
    size_t pos = 0;
    const std::optional<repl::RpcParams> back = repl::read_rpc_params(*rpc, w.data(), w.bit_pos(), pos);
    CHECK(back && pos == w.bit_pos(), "the emulator's own data answer reads back to its last bit");
    if (!back) return;
    const repl::RpcCall c{rpc, *back, true, 0, w.bit_pos()};
    CHECK(word_of(c, "PlayerGuid.A") == l.seller.a && word_of(c, "PlayerGuid.B") == l.seller.b && word_of(c, "PlayerGuid.C") == l.seller.c && word_of(c, "PlayerGuid.D") == l.seller.d,
          "the answer names the seller the window asked about");
    const repl::ArrayValue* list = array_of(c, "MarketplaceItemData");
    CHECK(list && list->elements.size() == 1, "the answer holds the one listing");
    if (!list || list->elements.size() != 1) return;
    const repl::ElementState& e = list->elements[0];
    CHECK(member_number(c, "MarketplaceItemData", e, "MarketplaceItemData.NodeGuid").value_or(0) == l.node, "the listing names its node");
    CHECK(member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.PlayerGuid.A") == l.seller.a && member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.PlayerGuid.B") == l.seller.b &&
              member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.PlayerGuid.C") == l.seller.c && member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.PlayerGuid.D") == l.seller.d,
          "the listing names its seller");
    CHECK(member_text(c, "MarketplaceItemData", e, "MarketplaceItemData.PlayerName") == l.seller_name, "the listing carries the seller's name");
    CHECK(member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.MarketplaceItemGuid.A") == l.guid.a &&
              member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.MarketplaceItemGuid.B") == l.guid.b &&
              member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.MarketplaceItemGuid.C") == l.guid.c &&
              member_word(c, "MarketplaceItemData", e, "MarketplaceItemData.MarketplaceItemGuid.D") == l.guid.d,
          "the listing has its own guid");
    const auto* item = repl::rpcf::as<repl::ItemInstance>(member_of(c, "MarketplaceItemData", e, "MarketplaceItemData.Item"));
    CHECK(item && item->has_item && item->record_id == l.item.record_id && item->quantity == 1 && item->quality == 51 && item->enchantment_level == 6, "the listing's item is the recorded one");
    CHECK(member_text(c, "MarketplaceItemData", e, "MarketplaceItemData.ItemName") == l.item_name, "the listing carries the item's name");
    const auto* price = repl::rpcf::as<repl::CurrencyContainer>(member_of(c, "MarketplaceItemData", e, "MarketplaceItemData.PricePerUnit"));
    CHECK(price && price->entries.size() == 1 && price->entries[0].tier == items::kMoneyTier && price->entries[0].amount == 2000, "the listing's price is 2000 copper in the Money tier");
    const auto* issue = repl::rpcf::as<double>(member_of(c, "MarketplaceItemData", e, "MarketplaceItemData.IssueDate"));
    const auto* expiry = repl::rpcf::as<double>(member_of(c, "MarketplaceItemData", e, "MarketplaceItemData.ExpirationDate"));
    CHECK(issue && std::fabs(*issue - l.issue_date) < 1e-9 && expiry && std::fabs(*expiry - l.expiration_date) < 1e-9, "the listing keeps its issue and expiration dates");
    CHECK(member_enum(c, "MarketplaceItemData", e, "MarketplaceItemData.Status").value_or(99) == 0, "the listing is LISTED");
}

/// Worn gear and quest items are refused before anything is taken, each with a code of its own (7 for worn gear, 6 for a quest item).
static void test_marketplace_worn_and_quest() {
    std::printf("the Marketplace: a worn item and a quest item are not listed\n");
    MarketHarness h;
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* worn = h.s->inventory().at(Worn, 1);
    CHECK(worn && worn->item_record_id == fi::kHelmet, "the character wears the helmet");
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    if (worn) {
        const size_t bag_before = h.s->inventory().count(Bag), worn_before = h.s->inventory().count(Worn);
        const int64_t purse = h.s->wallet().copper();
        const size_t from = h.got.size();
        h.client_request(sell_request(market, items::to_instance(*worn), 1, kPrice), h.pc_ch);
        const repl::RpcCall* answer = registration_answer(pc_calls_since(h, from));
        CHECK(answer && enum_of(*answer, "Response").value_or(0) == 7, "a worn item is refused with ITEM_IN_USE (7)");
        CHECK(h.s->inventory().count(Bag) == bag_before && h.s->inventory().count(Worn) == worn_before && h.s->wallet().copper() == purse,
              "the worn refusal changes neither the bags nor the worn gear nor the purse");
    }

    MarketHarness q(quest_record());
    q.play();
    q.run(milliseconds(1500));
    q.open_market(q.manager);
    const svc::InventoryItem* quest = q.s->inventory().find_guid(guid_n(777));
    CHECK(quest && quest->container == svc::ItemContainer::Quest, "the character holds the quest item");
    if (quest) {
        const size_t bag_before = q.s->inventory().count(Bag), quest_before = q.s->inventory().count(svc::ItemContainer::Quest);
        const int64_t purse = q.s->wallet().copper();
        const size_t from = q.got.size();
        q.client_request(sell_request(market, items::to_instance(*quest), 1, kPrice), q.pc_ch);
        const repl::RpcCall* answer = registration_answer(market_calls_since(q.got, q.pc_ch, from));
        CHECK(answer && enum_of(*answer, "Response").value_or(0) == 6, "a quest item is refused with ITEM_UNTRADABLE (6)");
        CHECK(q.s->inventory().count(Bag) == bag_before && q.s->inventory().count(svc::ItemContainer::Quest) == quest_before && q.s->wallet().copper() == purse,
              "the quest refusal changes neither the bags nor the quest storage nor the purse");
    }
}

/// Ten active listings pass; the eleventh is refused with ERROR_GENERIC (1) and nothing is taken.
static void test_marketplace_listing_cap() {
    std::printf("the Marketplace: ten listings pass, the eleventh is refused\n");
    MarketHarness h(eleven_record());
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    for (int i = 0; i < 10; ++i) {
        const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
        CHECK(held && held->quantity == 11 - i, "the stack holds its units before the next listing");
        if (!held) return;
        const size_t from = h.got.size();
        h.client_request(sell_request(market, items::to_instance(*held), 1, kPrice), h.pc_ch);
        const repl::RpcCall* answer = registration_answer(pc_calls_since(h, from));
        CHECK(answer && enum_of(*answer, "Response").value_or(99) == 0, "a listing within the cap is made");
    }
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 1, "ten listings took ten units, one stays");
    if (!held) return;
    const size_t bags = h.s->inventory().count(Bag);
    const int64_t purse = h.s->wallet().copper();
    const size_t from = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*held), 1, kPrice), h.pc_ch);
    const repl::RpcCall* answer = registration_answer(pc_calls_since(h, from));
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 1, "the eleventh listing is refused with ERROR_GENERIC (1)");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->quantity == 1 && h.s->inventory().count(Bag) == bags && h.s->wallet().copper() == purse,
          "the eleventh listing takes nothing from the bag and charges nothing");
}

AOC_REGISTER_TEST(test_marketplace_sell_takes_the_units);
AOC_REGISTER_TEST(test_marketplace_listing_fee);
AOC_REGISTER_TEST(test_marketplace_sell_answer);
AOC_REGISTER_TEST(test_marketplace_sell_charges_the_fee);
AOC_REGISTER_TEST(test_marketplace_sell_refused_without_the_fee);
AOC_REGISTER_TEST(test_marketplace_delist_refunds_nothing);
AOC_REGISTER_TEST(test_marketplace_recorded_registration);
AOC_REGISTER_TEST(test_marketplace_sell_refusals);
AOC_REGISTER_TEST(test_marketplace_buy_tab_headers);
AOC_REGISTER_TEST(test_marketplace_recorded_headers);
AOC_REGISTER_TEST(test_marketplace_sell_tab_data);
AOC_REGISTER_TEST(test_marketplace_two_sellers);
AOC_REGISTER_TEST(test_marketplace_other_market);
AOC_REGISTER_TEST(test_marketplace_worn_and_quest);
AOC_REGISTER_TEST(test_marketplace_listing_cap);
