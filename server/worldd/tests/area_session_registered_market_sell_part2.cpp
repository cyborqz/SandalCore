// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_market_sell_part2.cpp: registered Marketplace persistence, refund and logout tests
// ============================================================================
#include "area_session_market_helpers.h"

static svc::Character eleven_record() {
    std::vector<svc::InventoryItem> items = kit();
    for (svc::InventoryItem& it : items) {
        if (it.container == Bag && it.slot == 1) it.quantity = 11;
    }
    return cyb_record(std::move(items));
}

/// The Marketplace: a listing's save carries the bag after the units left it, and the client hears of the listing only when the store answered.
static void test_marketplace_listing_reaches_the_store() {
    std::printf("the Marketplace: a listing reaches the store with the bag after it\n");
    MarketSaveSink sink;
    sink.hold = true;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t fee = 1000;
    const int64_t purse = h.s->wallet().copper();
    const size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, stack, 2, kPrice), true)});
    CHECK(sink.wait_started(3000), "the listing's save reached the sink");
    for (int i = 0; i < 3; ++i) h.step();
    CHECK(registration_answer(pc_calls_since(h, from)) == nullptr, "the client is told nothing before the store answers");
    CHECK(currency_callout(pc_calls_since(h, from)) == nullptr, "no money popup is sent before the store answers");
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        CHECK(sink.market_saves.size() == 1 && sink.save_bags.size() == 1, "the store was asked once");
        if (!sink.market_saves.empty() && !sink.save_bags.empty()) {
            const svc::MarketListing& listing = sink.market_saves.back();
            CHECK(listing.item.quantity == 2, "the listing carries two units");
            bool listedInBag = false;
            for (const svc::InventoryItem& it : sink.save_bags.back()) {
                listedInBag = listedInBag || it.instance_guid == listing.item.instance_guid;
            }
            CHECK(!listedInBag, "the saved bag does not hold the listed stack");
        }
    }
    // the purse the worker was given already lost the fee
    CHECK(!sink.save_wallets.empty() && sink.save_wallets.back().size() >= 1 && sink.save_wallets.back()[0].amount == purse - fee,
          "the saved purse has paid the listing fee");
    sink.release();
    h.settle();
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(1) == 0, "the listing is answered once the store has it");
    CHECK(currency_callout(calls) != nullptr, "the money popup follows the saved listing");
    CHECK(h.s->wallet().copper() == purse - fee, "the fee left the purse");
}

/// The Marketplace: a refused save gives the stack and the fee back and answers ERROR_GENERIC.
static void test_marketplace_refused_save_gives_back() {
    std::printf("the Marketplace: a refused listing save gives the stack and the fee back\n");
    MarketSaveSink sink;
    sink.answer = svc::CallStatus::Refused;
    sink.reason = "the store refused it";
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::ItemInstance stack = items::to_instance(*held);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    const size_t listings = h.fx.world->market_listings()->size();
    const size_t from = h.got.size();
    h.client_request(sell_request(market, stack, 2, kPrice), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 1, "a refused save answers ERROR_GENERIC (1)");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->quantity == 5 && still->instance_guid == items::guid_hex(stack.guid), "the stack is back in the bag");
    CHECK(h.s->wallet().copper() == purse, "the fee is back in the purse");
    CHECK(h.fx.world->market_listings()->size() == listings, "the refusal makes no listing");
    CHECK(currency_callout(calls) == nullptr, "a refused save sends no money popup");
}

/// The Marketplace: a periodic bag save waits while a listing's save is in flight, then goes after it.
static void test_marketplace_bag_save_waits() {
    std::printf("the Marketplace: a bag save is held while a listing's save is in flight\n");
    MarketSaveSink sink;
    sink.hold = true;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    if (!held) return;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    CHECK(sink.wait_started(3000), "the listing's save reached the sink");
    const size_t saved_before = sink.inventories.size();
    h.run(milliseconds(61'000));   // the periodic save's interval, held by the market's
    CHECK(sink.inventories.size() == saved_before, "no bag save was written while the listing's save is in flight");
    CHECK(h.s->inventory_dirty(), "the bag stays marked for saving");
    sink.release();
    h.settle();
    CHECK(sink.inventories.size() > saved_before, "the held bag save goes after the listing's answer");
}

/// The Marketplace: a part of a stack leaves as a new instance; a whole stack keeps the stack's guid.
static void test_marketplace_partial_stack_new_guid() {
    std::printf("the Marketplace: a part of a stack gets a new instance guid\n");
    MarketSaveSink sink;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    if (!held) return;
    const repl::GuidValue stack = items::to_instance(*held).guid;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), h.pc_ch);
    CHECK(sink.market_saves.size() == 1, "the partial listing was saved");
    if (!sink.market_saves.empty()) {
        const std::optional<repl::GuidValue> listed = items::guid_of(sink.market_saves.back().item.instance_guid);
        CHECK(listed && !(listed->a == stack.a && listed->b == stack.b && listed->c == stack.c && listed->d == stack.d), "the listed part has a guid of its own");
    }
    const svc::InventoryItem* rest = h.s->inventory().at(Bag, 1);
    CHECK(rest && rest->quantity == 3, "three units stay in the bag");
    if (!rest) return;
    h.client_request(sell_request(market, items::to_instance(*rest), 3, kPrice), h.pc_ch);
    CHECK(sink.market_saves.size() == 2, "the whole rest was saved");
    if (sink.market_saves.size() == 2) {
        const std::optional<repl::GuidValue> listed = items::guid_of(sink.market_saves.back().item.instance_guid);
        CHECK(listed && listed->a == stack.a && listed->b == stack.b && listed->c == stack.c && listed->d == stack.d, "a whole stack keeps its own instance guid");
    }
}

/// The Marketplace: the cap counts the listing whose save is in flight.
static void test_marketplace_cap_counts_in_flight() {
    std::printf("the Marketplace: a listing while another one's save is in flight waits, and the cap counts the one that landed\n");
    MarketSaveSink sink;
    MarketHarness h(eleven_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    for (int i = 0; i < 9; ++i) {
        const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
        if (!held) return;
        h.client_request(sell_request(market, items::to_instance(*held), 1, kPrice), h.pc_ch);
    }
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 2, "nine listings took nine of the eleven units");
    if (!held) return;
    sink.hold = true;
    sink.reset_started();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 1, kPrice), true)});
    CHECK(sink.wait_started(3000), "the tenth listing's save is in flight");
    const svc::InventoryItem* left = h.s->inventory().at(Bag, 1);
    CHECK(left && left->quantity == 1, "the tenth listing took one unit");
    if (!left) { sink.release(); return; }
    // the eleventh listing is another stack (the sword at the bag's first slot): the same stack is refused as held
    const svc::InventoryItem* other = h.s->inventory().at(Bag, 0);
    CHECK(other && other->instance_guid != left->instance_guid, "the bag holds a second stack to list");
    if (!other) { sink.release(); return; }
    const size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*other), 1, kPrice), true)});
    for (int i = 0; i < 3; ++i) h.step();
    const repl::RpcCall* answer = registration_answer(pc_calls_since(h, from));
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 3, "a listing is refused with REQUEST_ALREADY_IN_PROGRESS (3) while the tenth is in flight");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->quantity == 1, "the refused listing takes nothing");
    sink.release();
    h.settle();
    // the tenth landed: the cap now holds the ten
    const svc::InventoryItem* again = h.s->inventory().at(Bag, 0);
    CHECK(again != nullptr, "the second stack is still in the bag");
    if (!again) return;
    const size_t after = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*again), 1, kPrice), h.pc_ch);
    const repl::RpcCall* capped = registration_answer(pc_calls_since(h, after));
    CHECK(capped && enum_of(*capped, "Response").value_or(0) == 1, "the eleventh listing is refused with ERROR_GENERIC (1) by the cap");
}

/// The Marketplace: a world that restarts reads the saved listings and shows their storefronts, prices and dates, and the cap counts them.
static void test_marketplace_restart_shows_saved_listings() {
    std::printf("the Marketplace: a restarted world shows the saved listings\n");
    MarketSaveSink sink;
    std::vector<svc::InventoryItem> many = kit();
    for (svc::InventoryItem& it : many) {
        if (it.container == Bag && it.slot == 1) it.quantity = 15;
    }
    const svc::Character who = cyb_record(std::move(many));
    const std::optional<repl::GuidValue> seller = items::guid_of(who.id);
    CHECK(seller.has_value(), "the seller's id reads as a guid");
    if (!seller) return;
    const int64_t unix_before = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    svc::MarketListing row;
    row.id = guid_n(0x9001);
    row.seller_id = who.id;
    row.seller_name = "cyb";
    row.node = kNode;
    row.item = make_item(Bag, 1, fi::kPotion, 920, 5);
    row.item.quantity = 2;
    row.price_per_unit = kPrice;
    row.status = 0;
    row.issue_date_ms = unix_before - 3'600'000;   // listed an hour before the restart
    row.expiry_date_ms = row.issue_date_ms + 259'200'000;
    sink.saved_listings.status = svc::CallStatus::Ok;
    sink.saved_listings.listings.push_back(row);
    MarketHarness h(who, &sink);
    const double expected_issue = bootstrap::effect_clock(0.0) + (static_cast<double>(row.issue_date_ms) - static_cast<double>(unix_before)) / 1000.0;
    h.play();
    h.run(milliseconds(1500));
    CHECK(h.fx.world->market_listings()->size() == 1 && h.fx.world->market_listings()->count(*seller) == 1, "the world read the one saved listing");
    CHECK(h.fx.world->market_listings()->storefronts(kNode).size() == 1, "the saved listing is at the market's node");
    CHECK(h.fx.world->market_listings()->listings(kNode, *seller).size() == 1, "the saved listing is the seller's at the market's node");
    const world::WorldActor* manager = h.fx.world->registry().find(h.manager);
    CHECK(manager && ::aoc::worldd::market::node_of(manager->actor) == kNode, "the test Manager carries the market's node");
    h.open_market(h.manager);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    CHECK(h.fx.world->market_listings()->storefronts(kNode).size() == 1, "the storefront is in the cache before the request");
    size_t from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    // one header built from the loaded storefront reads back on its own, so the wire below is checked against a known-good encoding
    {
        const std::vector<::aoc::worldd::market::Storefront> fronts = h.fx.world->market_listings()->storefronts(kNode);
        const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
        const schema::RpcSchema* rpc = pc.rpc("ClientReceiveMarketplaceHeaders");
        CHECK(fronts.size() == 1 && rpc != nullptr, "the storefront reads for its own encoding");
        if (fronts.size() == 1 && rpc) {
            repl::MarketHeader one;
            one.node = kNode;
            one.seller = fronts[0].seller;
            one.seller_name = fronts[0].seller_name;
            one.description = fronts[0].seller_name + "'s Storefront";
            one.issue_date = fronts[0].issue_date;
            const std::optional<repl::RpcParams> params = repl::market_headers_params(*rpc, kNode, std::span<const repl::MarketHeader>(&one, 1), true);
            BunchWriter w;
            bool failed = false;
            if (params) repl::write_rpc_params(*rpc, *params, w, {}, &failed);
            size_t pos = 0;
            const std::optional<repl::RpcParams> back = params && !failed ? repl::read_rpc_params(*rpc, w.data(), w.bit_pos(), pos) : std::nullopt;
            CHECK(back && pos == w.bit_pos(), "a loaded storefront's header writes and reads back");
            if (back) {
                const repl::RpcCall c{rpc, *back, true, 0, w.bit_pos()};
                const repl::ArrayValue* list = array_of(c, "Headers");
                CHECK(list && list->elements.size() == 1, "the same header reads as one array element");
            }
        }
    }
    const std::vector<repl::RpcCall> header_calls = pc_calls_since(h, from);
    const repl::RpcCall* headers = call_named(header_calls, "ClientReceiveMarketplaceHeaders");
    CHECK(headers != nullptr, "the storefront page is answered after the restart");
    CHECK(h.fx.world->market_listings()->storefronts(kNode).size() == 1, "the storefront is still in the cache after the request");
    if (headers) {
        CHECK(headers->decoded, "the headers packet reads with the client's schema");
        CHECK(number_of(*headers, "NodeId").value_or(-1) == kNode, "the headers name the market's node");
        CHECK(enum_of(*headers, "HeaderVersion").value_or(0) == 1843, "the headers carry their version");
        const repl::ArrayValue* list = array_of(*headers, "Headers");
        CHECK(list && list->elements.size() == 1, "one storefront header for the saved listing");
        if (list && list->elements.size() == 1) {
            CHECK(member_text(*headers, "Headers", list->elements[0], "Headers.PlayerName") == "cyb", "the saved listing's storefront names its seller");
            const auto* date = repl::rpcf::as<double>(member_of(*headers, "Headers", list->elements[0], "Headers.IssueDate"));
            CHECK(date && std::fabs(*date - expected_issue) < 0.2, "the storefront's issue date is the saved one on the client's clock");
        }
    }
    from = h.got.size();
    h.client_request(data_request(market, *seller, true), h.pc_ch);
    const std::vector<repl::RpcCall> data_calls = pc_calls_since(h, from);
    const repl::RpcCall* data = call_named(data_calls, "ClientReceiveMarketplaceData");
    CHECK(data != nullptr, "the Sell tab is answered after the restart");
    if (data) {
        CHECK(word_of(*data, "PlayerGuid.A") == seller->a && word_of(*data, "PlayerGuid.B") == seller->b, "the data echoes the seller's guid");
        const repl::ArrayValue* list = array_of(*data, "MarketplaceItemData");
        CHECK(list && list->elements.size() == 1, "the seller's saved listing is in the Sell tab");
        if (list && list->elements.size() == 1) {
            CHECK(word_of(*data, "PlayerGuid.A") == seller->a && word_of(*data, "PlayerGuid.B") == seller->b, "the data names the seller the window asked about");
            const auto* item = repl::rpcf::as<repl::ItemInstance>(member_of(*data, "MarketplaceItemData", list->elements[0], "MarketplaceItemData.Item"));
            const auto* price = repl::rpcf::as<repl::CurrencyContainer>(member_of(*data, "MarketplaceItemData", list->elements[0], "MarketplaceItemData.PricePerUnit"));
            const auto* issue = repl::rpcf::as<double>(member_of(*data, "MarketplaceItemData", list->elements[0], "MarketplaceItemData.IssueDate"));
            const auto* expiry = repl::rpcf::as<double>(member_of(*data, "MarketplaceItemData", list->elements[0], "MarketplaceItemData.ExpirationDate"));
            CHECK(item && item->quantity == 2 && price && price->entries.size() == 1 && price->entries[0].amount == kPrice, "the saved listing keeps its stack and its price");
            CHECK(issue && expiry && std::fabs(*issue - expected_issue) < 0.2 && std::fabs((*expiry - *issue) - kLifeSeconds) < 0.01, "the saved listing keeps its dates");
        }
    }
    // the cap counts the saved listing: nine new ones fit, the tenth does not.
    for (int i = 0; i < 9 && h.s->inventory().at(Bag, 1); ++i) {
        const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
        h.client_request(sell_request(market, items::to_instance(*held), 1, kPrice), h.pc_ch);
    }
    CHECK(h.fx.world->market_listings()->count(*seller) == 10, "the saved listing and the nine new ones fill the cap");
}

/// The Marketplace: until the saved listings are read, a registration is refused and no storefront answers.
static void test_marketplace_not_loaded_refuses() {
    std::printf("the Marketplace: a world whose listings did not load refuses registrations\n");
    MarketSaveSink sink;
    sink.saved_listings.status = svc::CallStatus::Failed;
    sink.saved_listings.reason = "the character service is down";
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    CHECK(!h.fx.world->market_listings()->loaded(), "the world knows the listings were not read");
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    const size_t from = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), h.pc_ch);
    const repl::RpcCall* answer = registration_answer(pc_calls_since(h, from));
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 1, "a registration before the read is refused with ERROR_GENERIC (1)");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->quantity == 5 && h.s->wallet().copper() == purse, "the refusal takes nothing");
    const size_t at = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    const std::vector<repl::RpcCall> calls = pc_calls_since(h, at);
    const repl::RpcCall* headers = call_named(calls, "ClientReceiveMarketplaceHeaders");
    CHECK(headers == nullptr || array_of(*headers, "Headers") == nullptr, "a world whose listings did not load answers no storefront");
}

/// A refused save gives back exactly the listed units and the fee, to the rest of the stack wherever it is by then; no other item of the bag changes.
static void test_marketplace_refund_follows_the_rest_that_moved() {
    std::printf("the Marketplace: a refused save gives the units back to the rest of the stack where it went\n");
    MarketSaveSink sink;
    sink.hold = true;
    sink.answer = svc::CallStatus::Refused;
    sink.reason = "the store refused it";
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const std::string guid = held->instance_guid;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    CHECK(sink.wait_started(3000), "the listing's save reached the sink");
    // the three units that stayed go to another slot while the save is in flight
    h.client_sends({h.client.actor(h.pc_ch, bag_event(h, repl::StorageEventType::Move, fi::kPotion, guid, 1, 3, 9), true)});
    for (int i = 0; i < 3; ++i) h.step();
    const svc::InventoryItem* moved = h.s->inventory().at(Bag, 9);
    CHECK(moved && moved->instance_guid == guid && moved->quantity == 3 && !h.s->inventory().at(Bag, 1), "the three units that stayed are in slot 9 now");
    sink.release();
    h.settle();
    const svc::InventoryItem* back = h.s->inventory().at(Bag, 9);
    CHECK(back && back->instance_guid == guid && back->quantity == 5, "the two listed units joined the rest where it is now: five in slot 9");
    CHECK(!h.s->inventory().at(Bag, 1), "the stack's first slot stays empty");
    CHECK(potion_units(h.s->inventory()) == 5 && items_with_guid(h.s->inventory(), guid) == 1, "five units in all, and the stack's guid is held once");
    CHECK(h.s->wallet().copper() == purse, "the fee is back in the purse");
    const svc::InventoryItem* sword = h.s->inventory().at(Bag, 0);
    CHECK(sword && sword->item_record_id == fi::kSword2H && sword->instance_guid == guid_n(200), "no other item of the bag changed");
}

/// A unit of the rest destroyed during the flight stays destroyed: the refund adds the listed units to what the rest holds now.
static void test_marketplace_refund_keeps_a_unit_the_player_destroyed() {
    std::printf("the Marketplace: a refused save does not give back a unit the player destroyed meanwhile\n");
    MarketSaveSink sink;
    sink.hold = true;
    sink.answer = svc::CallStatus::Refused;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const std::string guid = held->instance_guid;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    CHECK(sink.wait_started(3000), "the listing's save reached the sink");
    h.client_sends({h.client.actor(h.pc_ch, bag_event(h, repl::StorageEventType::Remove, fi::kPotion, guid, 1, 1, 0), true)});
    for (int i = 0; i < 3; ++i) h.step();
    const svc::InventoryItem* rest = h.s->inventory().at(Bag, 1);
    CHECK(rest && rest->quantity == 2, "one of the three units that stayed was destroyed: two are left");
    sink.release();
    h.settle();
    const svc::InventoryItem* back = h.s->inventory().at(Bag, 1);
    CHECK(back && back->instance_guid == guid && back->quantity == 4, "the two listed units joined the two that are left: four, not five");
    CHECK(potion_units(h.s->inventory()) == 4 && items_with_guid(h.s->inventory(), guid) == 1, "four units in all, and the stack's guid is held once");
    CHECK(h.s->wallet().copper() == purse, "the fee is back in the purse");
}

/// The whole rest destroyed during the flight: the listed units come back under the stack's own guid at its slot.
static void test_marketplace_refund_when_the_rest_is_gone() {
    std::printf("the Marketplace: a refused save puts the units back at the stack's slot when the rest is gone\n");
    MarketSaveSink sink;
    sink.hold = true;
    sink.answer = svc::CallStatus::Refused;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const std::string guid = held->instance_guid;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    CHECK(sink.wait_started(3000), "the listing's save reached the sink");
    h.client_sends({h.client.actor(h.pc_ch, bag_event(h, repl::StorageEventType::Remove, fi::kPotion, guid, 1, 3, 0), true)});
    for (int i = 0; i < 3; ++i) h.step();
    CHECK(!h.s->inventory().at(Bag, 1) && potion_units(h.s->inventory()) == 0, "the three units that stayed were destroyed");
    sink.release();
    h.settle();
    const svc::InventoryItem* back = h.s->inventory().at(Bag, 1);
    CHECK(back && back->instance_guid == guid && back->quantity == 2, "the two listed units are back under the stack's guid in its slot");
    CHECK(potion_units(h.s->inventory()) == 2 && items_with_guid(h.s->inventory(), guid) == 1, "two units in all, and the guid is held once");
    CHECK(h.s->wallet().copper() == purse, "the fee is back in the purse");
}

/// A whole stack listed: when its slot was taken during the flight the stack comes back to the lowest free slot, and the item that took the slot stays.
static void test_marketplace_refund_of_a_whole_stack_to_a_free_slot() {
    std::printf("the Marketplace: a refused save puts a whole stack back at a free slot when its own was taken\n");
    MarketSaveSink sink;
    sink.hold = true;
    sink.answer = svc::CallStatus::Refused;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const std::string guid = held->instance_guid;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 5, kPrice), true)});
    CHECK(sink.wait_started(3000), "the listing's save reached the sink");
    CHECK(!h.s->inventory().at(Bag, 1), "the whole stack left its slot");
    // the sword moves into the slot the stack left
    h.client_sends({h.client.actor(h.pc_ch, bag_event(h, repl::StorageEventType::Move, fi::kSword2H, guid_n(200), 0, 1, 1), true)});
    for (int i = 0; i < 3; ++i) h.step();
    const svc::InventoryItem* sword = h.s->inventory().at(Bag, 1);
    CHECK(sword && sword->instance_guid == guid_n(200) && !h.s->inventory().at(Bag, 0), "the sword took the stack's slot");
    sink.release();
    h.settle();
    const svc::InventoryItem* back = h.s->inventory().at(Bag, 0);
    CHECK(back && back->instance_guid == guid && back->quantity == 5, "the stack is back under its guid in the lowest free slot");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->instance_guid == guid_n(200), "the item that took the slot stays in it");
    CHECK(potion_units(h.s->inventory()) == 5 && items_with_guid(h.s->inventory(), guid) == 1, "five units in all, and the guid is held once");
    CHECK(h.s->wallet().copper() == purse, "the fee is back in the purse");
}

/// A save the store answers with Unavailable or Failed may have been written: the same save is asked for again until the answer is clear, and the seller's bags stay held and
/// the client unanswered meanwhile.
static void test_marketplace_unclear_save_is_tried_again() {
    std::printf("the Marketplace: a save that is not answered clearly is tried again, the same one, until it is\n");
    MarketSaveSink sink;
    sink.answers = {svc::CallStatus::Unavailable, svc::CallStatus::Failed};
    sink.hold = true;
    sink.hold_attempt = 3;   // the third try waits, so the test sees the seller while the save is undecided
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const repl::GuidValue seller = character_guid(h);
    const int64_t fee = 1000;
    const int64_t purse = h.s->wallet().copper();
    const size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    CHECK(sink.wait_attempts(3, 2000), "the save was asked for three times: the two unclear answers were tried again");
    for (int i = 0; i < 3; ++i) h.step();
    CHECK(count_calls(pc_calls_since(h, from), "ClientMarketplaceItemRegistrationResponse") == 0, "the client is told nothing while the save is undecided");
    CHECK(h.fx.world->market_listings()->count(seller) == 0, "no listing is in the world while the save is undecided");
    const size_t bags_before = sink.inventories.size();
    h.run(milliseconds(61'000));   // the periodic bag save's interval
    CHECK(sink.inventories.size() == bags_before && h.s->inventory_dirty(), "no bag save is written while the save is undecided");
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        bool same = sink.market_saves.size() == 3;
        for (size_t i = 1; same && i < sink.market_saves.size(); ++i) {
            same = sink.market_saves[i] == sink.market_saves[0] && sink.save_bags[i] == sink.save_bags[0] && sink.save_wallets[i] == sink.save_wallets[0];
        }
        CHECK(same, "every try carries the same listing, the same bags and the same purse");
    }
    sink.release();
    h.settle();
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(count_calls(calls, "ClientMarketplaceItemRegistrationResponse") == 1 && answer && enum_of(*answer, "Response").value_or(1) == 0, "the client is answered once, with the listing");
    CHECK(h.fx.world->market_listings()->count(seller) == 1, "the world holds one listing");
    const svc::InventoryItem* rest = h.s->inventory().at(Bag, 1);
    CHECK(rest && rest->quantity == 3 && h.s->wallet().copper() == purse - fee, "three units stay in the bag and the fee was spent once");
    CHECK(sink.market_saves.size() == 3, "no fourth try was made after the clear answer");
    CHECK(sink.inventories.size() > bags_before, "the held bag save goes after the answer");
}

/// A clear refusal after an unclear answer gives back exactly what the listing took.
static void test_marketplace_unclear_then_refused_gives_back() {
    std::printf("the Marketplace: an unclear answer and then a refusal give the stack and the fee back\n");
    MarketSaveSink sink;
    sink.answers = {svc::CallStatus::Unavailable};
    sink.answer = svc::CallStatus::Refused;
    sink.reason = "the store refused it";
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const std::string guid = held->instance_guid;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const repl::GuidValue seller = character_guid(h);
    const int64_t purse = h.s->wallet().copper();
    const size_t from = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), h.pc_ch);
    const auto calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(calls);
    CHECK(count_calls(calls, "ClientMarketplaceItemRegistrationResponse") == 1 && answer && enum_of(*answer, "Response").value_or(0) == 1, "the client is answered once, with ERROR_GENERIC (1)");
    const svc::InventoryItem* back = h.s->inventory().at(Bag, 1);
    CHECK(back && back->instance_guid == guid && back->quantity == 5 && potion_units(h.s->inventory()) == 5, "the stack is back in the bag");
    CHECK(h.s->wallet().copper() == purse, "the fee is back in the purse");
    CHECK(h.fx.world->market_listings()->count(seller) == 0, "the world holds no listing");
    CHECK(currency_callout(calls) == nullptr, "no money popup is sent");
    CHECK(sink.market_saves.size() == 2, "the save was asked for twice");
}

/// A world that stops while a save is still undecided says so once, with what the character service may hold.
static void test_marketplace_undecided_save_is_logged_at_stop() {
    std::printf("the Marketplace: a world that stops with an undecided save logs it once\n");
    MarketSaveSink sink;
    sink.answer = svc::CallStatus::Unavailable;
    sink.reason = "the character service is down";
    std::ostringstream log;
    auto logger = std::make_shared<spdlog::logger>("market_stop_test", std::make_shared<spdlog::sinks::ostream_sink_mt>(log, true));
    logger->set_level(spdlog::level::err);
    const std::shared_ptr<spdlog::logger> previous = spdlog::default_logger();
    spdlog::set_default_logger(logger);
    std::string listing_id, stack_guid;
    {
        MarketHarness h(cyb_record(), &sink);
        h.play();
        h.run(milliseconds(1500));
        h.open_market(h.manager);
        const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
        CHECK(held && held->quantity == 5, "the bag holds the stack of five");
        if (held) {
            const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
            h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
            CHECK(sink.wait_attempts(3, 2000), "the save keeps being tried while the store does not answer clearly");
            std::lock_guard<std::mutex> lock(sink.mu);
            if (!sink.market_saves.empty()) {
                listing_id = sink.market_saves.back().id;
                stack_guid = sink.market_saves.back().item.instance_guid;
            }
        }
    }   // the session ends and the world stops with the save undecided
    spdlog::set_default_logger(previous);
    spdlog::drop("market_stop_test");
    std::istringstream lines(log.str());
    std::string line, found;
    size_t undecided = 0;
    while (std::getline(lines, line)) {
        if (line.find("undecided") == std::string::npos) continue;
        ++undecided;
        found = line;
    }
    CHECK(undecided == 1, "one line says a listing was left undecided");
    CHECK(!listing_id.empty() && found.find(listing_id) != std::string::npos, "the line names the listing's guid");
    CHECK(found.find(kCyb) != std::string::npos, "the line names the seller");
    CHECK(!stack_guid.empty() && found.find(stack_guid) != std::string::npos && found.find("x2") != std::string::npos, "the line names the stack and its units");
    CHECK(found.find("fee 1000 copper") != std::string::npos, "the line names the fee");
}

/// A logout while the listing's save is in flight and the store answers Ok: the world takes the answer, the listing is on the storefront and the Sell tab, the cap counts it, and the
/// bag the player left with is written after the listing.
static void test_marketplace_logout_during_a_save_keeps_the_listing() {
    std::printf("the Marketplace: a seller who logs out while the save is in flight still has the listing\n");
    MarketSaveSink sink;
    sink.hold = true;
    MarketHarness h(cyb_record(), &sink);
    std::string guid;
    int64_t purse = 0;
    repl::GuidValue seller;
    if (!list_destroy_and_log_out(h, sink, 1, guid, purse, seller)) {
        sink.release();
        return;
    }
    const size_t bags_before = sink.inventories.size();
    CHECK(h.fx.world->market_listings()->count(seller) == 0, "the listing is not in the world before the store answered");
    sink.release();
    CHECK(step_world_until(h, [&] { return h.fx.world->market_listings()->count(seller) == 1; }, 3000), "the world takes the answer of the seller who left: the listing is in the market");
    CHECK(step_world_until(h, [&] { return sink.inventories.size() > bags_before; }, 3000), "the bag the seller left with is written once the listing is saved");
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        const size_t n = sink.order.size();
        CHECK(n >= 2 && sink.order[n - 2] == "listing" && sink.order[n - 1] == "bag", "the final bag is saved after the listing");
    }
    if (!sink.inventories.empty()) {
        const std::vector<svc::InventoryItem>& last = sink.inventories.back();
        const svc::InventoryItem* rest = saved_item(last, guid);
        CHECK(rest && rest->quantity == 2, "the final bag keeps the unit the player destroyed after the listing");
        std::string listed;
        {
            std::lock_guard<std::mutex> lock(sink.mu);
            if (!sink.market_saves.empty()) listed = sink.market_saves.back().item.instance_guid;
        }
        CHECK(!listed.empty() && saved_item(last, listed) == nullptr, "the final bag does not hold the listed units");
    }
    CHECK(!sink.bag_wallets.empty() && !sink.bag_wallets.back().empty() && sink.bag_wallets.back()[0].amount == purse - 1000, "the final purse has paid the fee once");
    check_listing_shown_to_a_new_session(h, seller);
    CHECK(h.fx.world->market_listings()->count(seller) == 1, "the cap counts the listing");
}

/// A logout while the save is in flight and the store refuses it: the final bag gets the units and the fee back.
static void test_marketplace_logout_during_a_refused_save_gives_back() {
    std::printf("the Marketplace: a seller who logs out while a save is in flight gets the units back when it is refused\n");
    MarketSaveSink sink;
    sink.hold = true;
    sink.answer = svc::CallStatus::Refused;
    sink.reason = "the store refused it";
    MarketHarness h(cyb_record(), &sink);
    std::string guid;
    int64_t purse = 0;
    repl::GuidValue seller;
    if (!list_destroy_and_log_out(h, sink, 1, guid, purse, seller)) {
        sink.release();
        return;
    }
    const size_t bags_before = sink.inventories.size();
    sink.release();
    CHECK(step_world_until(h, [&] { return sink.inventories.size() > bags_before; }, 3000), "the bag the seller left with is written once the save is refused");
    if (!sink.inventories.empty()) {
        const std::vector<svc::InventoryItem>& last = sink.inventories.back();
        const svc::InventoryItem* rest = saved_item(last, guid);
        CHECK(rest && rest->quantity == 4, "the final bag has the two listed units back with the two that were left");
        int64_t units = 0;
        size_t with_guid = 0;
        for (const svc::InventoryItem& it : last) {
            if (it.item_record_id == fi::kPotion) units += it.quantity;
            with_guid += it.instance_guid == guid ? 1 : 0;
        }
        CHECK(units == 4 && with_guid == 1, "four units in all, and the guid is held once");
    }
    CHECK(!sink.bag_wallets.empty() && !sink.bag_wallets.back().empty() && sink.bag_wallets.back()[0].amount == purse, "the final purse has the fee back");
    CHECK(h.fx.world->market_listings()->count(seller) == 0, "the world holds no listing");
}

AOC_REGISTER_TEST(test_marketplace_not_loaded_refuses);
AOC_REGISTER_TEST(test_marketplace_listing_reaches_the_store);
AOC_REGISTER_TEST(test_marketplace_refused_save_gives_back);
AOC_REGISTER_TEST(test_marketplace_bag_save_waits);
AOC_REGISTER_TEST(test_marketplace_partial_stack_new_guid);
AOC_REGISTER_TEST(test_marketplace_cap_counts_in_flight);
AOC_REGISTER_TEST(test_marketplace_restart_shows_saved_listings);
AOC_REGISTER_TEST(test_marketplace_refund_follows_the_rest_that_moved);
AOC_REGISTER_TEST(test_marketplace_refund_keeps_a_unit_the_player_destroyed);
AOC_REGISTER_TEST(test_marketplace_refund_when_the_rest_is_gone);
AOC_REGISTER_TEST(test_marketplace_refund_of_a_whole_stack_to_a_free_slot);
AOC_REGISTER_TEST(test_marketplace_unclear_save_is_tried_again);
AOC_REGISTER_TEST(test_marketplace_unclear_then_refused_gives_back);
AOC_REGISTER_TEST(test_marketplace_undecided_save_is_logged_at_stop);
AOC_REGISTER_TEST(test_marketplace_logout_during_a_save_keeps_the_listing);
AOC_REGISTER_TEST(test_marketplace_logout_during_a_refused_save_gives_back);
