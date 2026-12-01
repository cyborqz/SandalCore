// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_market_sales_part2.cpp: registered
//  Marketplace sales tests (part 2: lost answer, logout, expiry, seller mail)
// ============================================================================
#include "area_session_market_sales_helpers.h"
#include "market/market.h"
#include "market/market_tax.h"
#include "protocol/repl/market_rpc.h"

#include <chrono>
#include <set>
#include <thread>

// ---- lost answers and a log-out in the middle --------------------------------------------------------------------------------------------

/// The database stores the purchase and its answer is lost: the world asks again with the same request and is answered "replayed": the bags change once, the money is paid once.
static void test_market_lost_answer_is_asked_again() {
    std::printf("the Marketplace: a purchase whose answer was lost is asked again and paid once\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    db.fail_buy_before = 1;
    db.lose_buy_answers = 1;
    MarketHarness h(record, &db);
    ready_to_trade(h);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const size_t from = h.got.size();
    h.client_request(purchase_request(market, guid_of_hex(listing), 3), h.pc_ch);
    const std::vector<repl::RpcCall> answer_calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = purchase_answer(answer_calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(9) == 0, "the purchase is answered 0 at last");
    CHECK(db.buy_calls == 3, "the database was asked three times: one that never arrived, one stored with its answer lost, and the one that was answered");
    bool one_id = db.buys.size() == 3;
    for (const svc::BuyRequest& r : db.buys) {
        one_id = one_id && r.purchase_id == db.buys.front().purchase_id && r.bags.items == db.buys.front().bags.items && r.bags.wallet == db.buys.front().bags.wallet;
    }
    CHECK(one_id, "every ask was the same request: the same id, the same bags");
    CHECK(h.s->wallet().copper() == kStartPurse - 450 && db.copper_of(record.id) == kStartPurse - 450, "the purse paid 300 and 150 tax once, here and in the database");
    CHECK(potion_units(h.s->inventory()) == 5 + 3 && db.units_of(record.id, fi::kPotion) == 5 + 3, "the 3 units are in the bags once");
    CHECK(db.sale_mails(kSeller).size() == 1 && db.sale_mails(kSeller)[0].money == 300 && db.collected_of(kNode) == 150, "the seller's mail and the node's total hold one sale");
    CHECK(cached_quantity(h, listing) == 7, "the window shows the 7 units that are left");
}

/// A buyer who leaves while the purchase is in flight: the world takes the answer and writes the bags, with the purchase when it was stored and without it when it was refused;
/// the log-in waits for that.
static void test_market_logout_during_a_purchase() {
    std::printf("the Marketplace: a buyer who leaves during a purchase loses nothing and pays once\n");
    {
        MarketDb db;
        const svc::Character record = buyer_record();
        db.store_character(record);
        const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
        db.hold_buy = true;
        MarketHarness h(record, &db);
        ready_to_trade(h);
        const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
        h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(listing), 4), true)});
        CHECK(db.wait_started(3000), "the purchase reached the database");
        h.s->finish("the client left");
        h.s.reset();
        CHECK(h.fx.world->character_writes_pending(record.id), "a log-in of the buyer waits: the purchase has no answer yet");
        db.release_all();
        CHECK(tick_world_until(h, [&] { return !h.fx.world->character_writes_pending(record.id); }, 5000), "the world finished the purchase and wrote the bags");
        CHECK(db.units_of(record.id, fi::kPotion) == 5 + 4 && db.copper_of(record.id) == kStartPurse - 600, "the bags hold the 4 units and the purse paid 400 and 200 tax, once");
        CHECK(cached_quantity(h, listing) == 6 && db.quantity_of(listing) == 6 && db.sale_mails(kSeller).size() == 1, "the listing shows 6 units and the seller is mailed");
        MarketPeer again(h, db.stored_character(record));
        again.play();
        CHECK(potion_units(again.s->inventory()) == 5 + 4 && again.s->wallet().copper() == kStartPurse - 600, "the relog reads the bags the purchase made");
        again.s->finish("the client left");
        again.s.reset();
    }
    {
        MarketDb db;
        const svc::Character record = buyer_record();
        db.store_character(record);
        const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
        db.hold_buy = true;
        MarketHarness h(record, &db);
        ready_to_trade(h);
        const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
        h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(listing), 4), true)});
        CHECK(db.wait_started(3000), "the second purchase reached the database");
        {
            std::lock_guard<std::mutex> lock(db.mu);
            db.rows[0].status = market_db::kRemoved;   // the seller took it off meanwhile (in another world): the purchase is refused
        }
        h.s->finish("the client left");
        h.s.reset();
        db.release_all();
        CHECK(tick_world_until(h, [&] { return !h.fx.world->character_writes_pending(record.id); }, 5000), "the world finished the refused purchase");
        CHECK(db.units_of(record.id, fi::kPotion) == 5 && db.copper_of(record.id) == kStartPurse, "the bags and the purse are the ones before the purchase: it was refused");
        CHECK(db.sale_mails(kSeller).empty() && db.collected_of(kNode) == 0 && cached_quantity(h, listing) == -1, "no mail, no tax, and the listing is gone from the window");
    }
}

/// A seller who leaves while a removal is in flight: the stack is in the bags the world writes when the removal was stored.
static void test_market_logout_during_a_removal() {
    std::printf("the Marketplace: a seller who leaves during a removal loses nothing\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string listing = db.seed_listing(record.id, "cyb", kNode, fi::kPotion, 8, kUnitPrice);
    db.hold_remove = true;
    MarketHarness h(record, &db);
    ready_to_trade(h);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_sends({h.client.actor(h.pc_ch, removal_request(market, guid_of_hex(listing)), true)});
    CHECK(db.wait_started(3000), "the removal reached the database");
    h.s->finish("the client left");
    h.s.reset();
    CHECK(h.fx.world->character_writes_pending(record.id), "a log-in of the seller waits");
    db.release_all();
    CHECK(tick_world_until(h, [&] { return !h.fx.world->character_writes_pending(record.id); }, 5000), "the world finished the removal");
    CHECK(db.units_of(record.id, fi::kPotion) == 5 + 8 && db.status_of(listing) == market_db::kRemoved, "the stack is in the stored bags and the listing is REMOVED");
    CHECK(cached_quantity(h, listing) == -1, "the listing left the window");
}

/// A buff the character keeps (the Constitution scroll's, an hour left on the system clock).  The session holds it and the database does not (it was put on after the last save that
/// carried the buffs): the purchase and the removal write the bags and leave the buffs alone, so the bags the world writes for a session that left must carry them.
static svc::SavedEffect sales_kept_buff() {
    svc::SavedEffect e;
    e.effect_guid = 6064630560632275141ll;
    e.stacks = 1;
    e.end_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count() + 3'600'000;
    e.duration_ms = 10'800'000;
    e.mods = {{109183598614140ll, 26.0}};
    e.item_record_id = 6064630417664311553ll;
    e.item_quality = 1;
    return e;
}

/// A buyer or a seller who leaves while a step is in flight: the bags the world writes when the step is answered carry the kept buffs, in the same call, and a relog has the buff.
/// A purchase that was stored, a purchase that was refused (the bags are the ones set aside for that case), and a removal that was stored.
static void test_market_logout_during_a_step_writes_the_kept_buffs_with_the_bags() {
    std::printf("the Marketplace: a buyer or seller who leaves during a purchase or a removal has the kept buffs written with the bags the world saves, and a relog has the buff\n");
    const abilities::Catalog* catalog = market_effect_catalog();
    CHECK(catalog != nullptr, "the real content.db's effects are there");
    if (!catalog) return;
    for (const int scene : {0, 1, 2}) {   // 0: a purchase that is stored, 1: a purchase that is refused, 2: a removal that is stored
        MarketDb db;
        const svc::Character record = buyer_record();
        const svc::SavedEffect buff = sales_kept_buff();
        db.store_character(record);   // (the database holds the character with no buff)
        svc::Character session = record;
        session.effects = {buff};   // (the session holds one)
        const std::string listing = scene == 2 ? db.seed_listing(record.id, "cyb", kNode, fi::kPotion, 8, kUnitPrice) : db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
        if (scene == 2) db.hold_remove = true;
        else db.hold_buy = true;
        MarketHarness h(session, &db);
        h.fx.world->set_ability_catalog(catalog);
        ready_to_trade(h);
        const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
        h.client_sends({h.client.actor(h.pc_ch, scene == 2 ? removal_request(market, guid_of_hex(listing)) : purchase_request(market, guid_of_hex(listing), 4), true)});
        CHECK(db.wait_started(3000), "the step reached the database");
        if (scene == 1) {
            std::lock_guard<std::mutex> lock(db.mu);
            db.rows[0].status = market_db::kRemoved;   // the seller took it off meanwhile: the purchase is refused
        }
        h.s->finish("the client left");
        h.s.reset();
        CHECK(db.buffs_of(record.id).empty(), "the database holds no buff while the step is in flight");
        db.release_all();
        CHECK(tick_world_until(h, [&] { return !h.fx.world->character_writes_pending(record.id); }, 5000), "the world finished the step and wrote the bags");
        CHECK(market_same_kept_buff(db.buffs_of(record.id), buff), "the database holds the scroll's row: it was written with the bags");
        CHECK(db.units_of(record.id, fi::kPotion) == (scene == 0 ? 5 + 4 : scene == 1 ? 5 : 5 + 8), "and the bags are the ones the step's answer decided, in the same call");
        MarketPeer again(h, db.stored_character(record));
        again.play();
        CHECK(market_session_keeps_buff(*again.s, buff.effect_guid), "the relog has the buff");
        again.s->finish("the client left");
        again.s.reset();
    }
}

/// The world goes down in the middle of a purchase (its answer lost): what the database holds is all of it or none of it, and a world that starts again reads it.
static void test_market_restart_in_the_middle_of_a_purchase() {
    std::printf("the Marketplace: a restart in the middle of a purchase commits all or nothing\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    db.lose_all_answers = true;   // the world never hears an answer
    {
        MarketHarness h(record, &db);
        ready_to_trade(h);
        const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
        h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(listing), 4), true)});
        CHECK(db.wait_started(3000), "the purchase reached the database");
        CHECK(wait_until_true([&] { return db.collected_of(kNode) > 0; }, 3000), "the database stored it, and the answer is lost");
        for (int i = 0; i < 3; ++i) h.step();
        CHECK(h.s->market_pending() == 1, "the world has no answer");
    }   // the world stops here: the step is undecided
    const bool stored = db.collected_of(kNode) > 0;
    CHECK(stored == (db.quantity_of(listing) == 6) && stored == (db.sale_mails(kSeller).size() == 1) && stored == (db.units_of(record.id, fi::kPotion) == 5 + 4) &&
              stored == (db.copper_of(record.id) == kStartPurse - 600),
          "the listing, the seller's mail, the node's total and the buyer's bags and purse all hold the purchase, or none of them does");
    db.lose_all_answers = false;
    MarketHarness again(db.stored_character(record), &db);
    again.play();
    CHECK(cached_quantity(again, listing) == db.quantity_of(listing), "the world that starts again reads the listing as the database holds it");
    CHECK(potion_units(again.s->inventory()) == db.units_of(record.id, fi::kPotion) && again.s->wallet().copper() == db.copper_of(record.id), "and the buyer logs in with the bags and the purse the database holds");
}

// ---- the expiry --------------------------------------------------------------------------------------------------------------------------

/// A listing past its time is expired by the world's sweep: its seller is mailed the stack and the unread count, a buy or a removal of it is answered 5 and sweeps it at once.
static void test_market_expiry_mails_the_stack_back() {
    std::printf("the Marketplace: an expired listing comes back to its seller by mail\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    db.seed_listing(record.id, "cyb", kNode, fi::kPotion, 4, kUnitPrice, /*expires_in_ms=*/-5000, /*issued_ago_ms=*/72ll * 3600 * 1000 + 5000);
    const std::string live = db.seed_listing(record.id, "cyb", kNode, fi::kPotion, 2, kUnitPrice);
    MarketHarness h(record, &db);   // the world reads the rows at its start: the first sweep expires what ended while it was down
    ready_to_trade(h);
    CHECK(h.fx.world->market_listings()->size() == 2, "the world holds both listings");
    CHECK(tick_world_until(h, [&] { return h.fx.world->market_listings()->size() == 1 && !db.mails_of(record.id).empty(); }, 5000), "the sweep takes the expired listing out of the window");
    CHECK(cached_quantity(h, live) == 2, "and leaves the other");
    const std::vector<svc::Mail> mails = db.mails_of(record.id);
    CHECK(mails.size() == 1 && mails[0].sender == "Marketplace" && mails[0].subject == "Listing expired" && mails[0].items.size() == 1 && mails[0].items[0].item.quantity == 4 &&
              mails[0].items[0].item.item_record_id == fi::kPotion,
          "the seller has a mail with the 4 units attached");
    CHECK(db.expire_calls == 1, "one call, on the worker");
    for (int i = 0; i < 400 && h.s->mails().empty(); ++i) h.step();
    CHECK(h.s->mails().size() == 1 && h.s->unread_mail_count() == 1, "the seller is online: the mail and the unread count reached the session at once");

    // a purchase or a removal of a listing past its time is answered 5 and the listing is swept at once
    const std::string late = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 3, kUnitPrice, -1000, 72ll * 3600 * 1000 + 1000);
    const std::string late2 = db.seed_listing(record.id, "cyb", kNode, fi::kPotion, 3, kUnitPrice, -1000, 72ll * 3600 * 1000 + 1000);
    MarketHarness restarted(db.stored_character(record), &db);
    restarted.play();
    restarted.run(milliseconds(1500));
    restarted.open_market(restarted.manager);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    CHECK(cached_quantity(restarted, late) == 3, "the world holds the listing that ended while it was down");
    const BuyerState before = state_of(restarted);
    size_t from = restarted.got.size();
    restarted.client_request(purchase_request(market, guid_of_hex(late), 1), restarted.pc_ch);
    const std::vector<repl::RpcCall> answer_calls = pc_calls_since(restarted, from);
    const repl::RpcCall* answer = purchase_answer(answer_calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 5 && state_of(restarted) == before, "a purchase of a listing past its time is answered 5 and changes nothing");
    from = restarted.got.size();
    restarted.client_request(removal_request(market, guid_of_hex(late2)), restarted.pc_ch);
    const std::vector<repl::RpcCall> removal_calls = pc_calls_since(restarted, from);
    const repl::RpcCall* removal = removal_answer(removal_calls);
    CHECK(removal && enum_of(*removal, "Response").value_or(0) == 5 && state_of(restarted) == before, "a removal of one is answered 5 as well: it comes back by mail, not through Cancel Listing");
    CHECK(tick_world_until(restarted, [&] { return db.status_of(late) == market_db::kExpiredClaimed && db.status_of(late2) == market_db::kExpiredClaimed; }, 5000), "both were swept at once");
    CHECK(tick_world_until(restarted, [&] { return cached_quantity(restarted, late) == -1 && cached_quantity(restarted, late2) == -1; }, 5000), "and left the window");
    CHECK(db.sale_mails(kSeller).empty() && db.mails_of(kSeller).size() == 1, "the seller of the first is mailed the stack back, not paid");
}


/// The seller takes the money of a sale mail into the purse, once: the claim by the mail, the claim-all, and a second claim of the same money.
static void test_market_the_seller_takes_the_money_by_mail() {
    std::printf("the Marketplace: the seller takes the sale's money from the mail into the purse\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string first = add_sale_mail(db, record.id, 700), second = add_sale_mail(db, record.id, 600), third = add_sale_mail(db, record.id, 50);
    MarketHarness h(record, &db);
    ready_to_trade(h);
    h.client_request(actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerFetchMail", {}), h.pc_ch);
    CHECK(h.s->mail_loaded() && h.s->mails().size() == 3, "the mails are loaded");
    const svc::Mail* m = mail_in_cache(h, first);
    CHECK(m && m->money == 700 && !m->money_claimed, "the sale mail carries 700 copper, not claimed");
    const int64_t purse = h.s->wallet().copper();
    size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, claim_currency_request(h, first), true)});
    h.settle();
    CHECK(h.s->wallet().copper() == purse + 700 && db.copper_of(record.id) == purse + 700, "the purse holds the 700 copper, here and in the database");
    m = mail_in_cache(h, first);
    CHECK(m && m->money_claimed, "the mail shows the money claimed");
    const std::vector<repl::RpcCall> callout_calls = pc_calls_since(h, from);
    const repl::RpcCall* callout = currency_callout(callout_calls);
    CHECK(callout != nullptr, "the money popup shows it");
    // the same claim again, and another's, change nothing
    const int64_t claims = db.claim_calls;
    from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, claim_currency_request(h, first), true)});
    h.client_sends({h.client.actor(h.pc_ch, claim_currency_request(h, guid_n(0xbeef)), true)});
    h.settle();
    CHECK(h.s->wallet().copper() == purse + 700 && db.claim_calls == claims && currency_callout(pc_calls_since(h, from)) == nullptr, "a second claim of the same money, and a claim of a mail that is not there, change nothing");
    // claim-all takes the money of the mails that still have some, once
    h.client_sends({h.client.actor(h.pc_ch, claim_all_request(h, {first, second, third}), true)});
    h.settle();
    CHECK(h.s->wallet().copper() == purse + 700 + 600 + 50 && db.copper_of(record.id) == purse + 1350, "claim-all took the money of the other two mails, and not the first one's again");
    CHECK(db.mails_of(record.id).size() == 3 && db.sale_mails(record.id).size() == 3, "the mails are still there");
    // the relog reads the purse with the money
    h.s->finish("the client left");
    h.s.reset();
    MarketPeer again(h, db.stored_character(record));
    again.play();
    CHECK(again.s->wallet().copper() == purse + 1350, "after the relog the purse is the same");
}

/// A purse that would pass its cap refuses the claim, and the money stays in the mail.
static void test_market_a_full_purse_refuses_the_money() {
    std::printf("the Marketplace: a purse that would pass its cap refuses the money\n");
    MarketDb db;
    svc::Character record = buyer_record();
    record.wallet = {{items::kCopperCurrency, items::kMoneyCap - 100}};
    db.store_character(record);
    const std::string mail = add_sale_mail(db, record.id, 700);
    MarketHarness h(record, &db);
    ready_to_trade(h);
    h.client_request(actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerFetchMail", {}), h.pc_ch);
    const int64_t purse = h.s->wallet().copper();
    CHECK(purse == items::kMoneyCap - 100, "the purse is 100 copper from its cap");
    h.client_sends({h.client.actor(h.pc_ch, claim_currency_request(h, mail), true)});
    h.settle();
    const svc::Mail* m = mail_in_cache(h, mail);
    CHECK(h.s->wallet().copper() == purse && m && !m->money_claimed && db.claim_calls == 0, "the purse is the same, the money is still in the mail and the database was not asked");
    h.client_sends({h.client.actor(h.pc_ch, claim_all_request(h, {mail}), true)});
    h.settle();
    CHECK(h.s->wallet().copper() == purse && db.claim_calls == 0, "claim-all refuses it as well");
}

/// A money claim the database refuses (the money was taken in another session) gives the money back; a session that ends with the claim in flight hands it to the world, which
/// writes the purse the answer decides.
static void test_market_money_claim_refused_and_handed_over() {
    std::printf("the Marketplace: a money claim that is refused gives the money back; a logout hands it over\n");
    {
        MarketDb db;
        const svc::Character record = buyer_record();
        db.store_character(record);
        const std::string mail = add_sale_mail(db, record.id, 700);
        MarketHarness h(record, &db);
        ready_to_trade(h);
        h.client_request(actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerFetchMail", {}), h.pc_ch);
        {
            std::lock_guard<std::mutex> lock(db.mu);
            db.mails[0].mail.money_claimed = true;   // another session of the character took it meanwhile
            db.bags[record.id] = h.s->inventory().items();
        }
        const int64_t purse = h.s->wallet().copper();
        h.client_sends({h.client.actor(h.pc_ch, claim_currency_request(h, mail), true)});
        h.settle();
        CHECK(h.s->wallet().copper() == purse && db.copper_of(record.id) == purse, "the claim was refused: the purse is back to what it was, here and in the database");
    }
    {
        MarketDb db;
        const svc::Character record = buyer_record();
        db.store_character(record);
        const std::string mail = add_sale_mail(db, record.id, 700);
        db.hold_claim = true;
        MarketHarness h(record, &db);
        ready_to_trade(h);
        h.client_request(actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerFetchMail", {}), h.pc_ch);
        const int64_t purse = h.s->wallet().copper();
        h.client_sends({h.client.actor(h.pc_ch, claim_currency_request(h, mail), true)});
        CHECK(db.wait_started(3000), "the claim reached the database");
        CHECK(h.s->wallet().copper() == purse + 700, "the purse holds the money while the claim is in flight");
        h.s->finish("the client left");
        h.s.reset();
        CHECK(h.fx.world->character_writes_pending(record.id), "a log-in of the seller waits for the claim");
        db.release_all();
        CHECK(wait_until_true([&] { return !h.fx.world->character_writes_pending(record.id); }, 5000), "the claim was answered and the bags were written");
        CHECK(db.copper_of(record.id) == purse + 700 && db.sale_mails(record.id).size() == 1 && db.sale_mails(record.id)[0].money_claimed, "the purse in the database holds the money and the mail shows it claimed");
    }
}

/// A step and a mail claim of one character write the same bags: a purchase is answered 3 while a claim is in flight, and a claim made while a purchase is in flight is not made.
static void test_market_step_and_mail_claim_wait_for_each_other() {
    std::printf("the Marketplace: a purchase and a mail claim of one character never overlap\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    const std::string mail_id = guid_n(9001), attachment = guid_n(9101);
    for (const std::pair<std::string, std::string>& m : {std::pair<std::string, std::string>{mail_id, attachment}, std::pair<std::string, std::string>{guid_n(9002), guid_n(9102)}}) {
        market_db::MailRow row;
        row.owner = record.id;
        row.mail = potion_mail(m.first, m.second);
        db.mails.push_back(row);
    }
    db.hold_claim = true;
    MarketHarness h(record, &db);
    ready_to_trade(h);
    h.client_request(actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerFetchMail", {}), h.pc_ch);
    CHECK(h.s->mail_loaded(), "the mails are loaded");
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_sends({h.client.actor(h.pc_ch, claim_request(h, mail_id), true)});
    CHECK(db.wait_started(3000), "the claim is in flight");
    const int64_t purse = h.s->wallet().copper();
    size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(listing), 2), true)});
    for (int i = 0; i < 5; ++i) h.step();
    const std::vector<repl::RpcCall> refused_calls = pc_calls_since(h, from);
    const repl::RpcCall* refused = purchase_answer(refused_calls);
    CHECK(refused && enum_of(*refused, "Response").value_or(0) == 3, "a purchase while a claim is in flight is answered 3");
    CHECK(h.s->wallet().copper() == purse && db.buy_calls == 0, "it took nothing and never reached the database");
    db.release_all();
    h.settle();
    CHECK(potion_units(h.s->inventory()) == 5 + 1, "the claim landed: the mailed potion is in the bags");

    // the other way round: a claim made while a purchase is in flight is not made
    db.hold_buy = true;
    db.reset_started();
    h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(listing), 2), true)});
    CHECK(db.wait_started(3000), "the purchase is in flight");
    const int claims = db.claim_calls;
    h.client_sends({h.client.actor(h.pc_ch, claim_request(h, guid_n(9002)), true)});
    for (int i = 0; i < 5; ++i) h.step();
    CHECK(db.claim_calls == claims, "a claim made while the purchase is in flight is not made");
    db.release_all();
    h.settle();
    CHECK(h.s->wallet().copper() == purse - 300 && potion_units(h.s->inventory()) == 5 + 1 + 2, "the purchase landed: 200 and 100 tax paid, 2 units in the bags");
}

/// A listing whose time comes while a purchase of it is in flight: the sweep leaves it to that step, the database refuses the purchase (its time has come), the buyer's bags
/// and purse go back, and the listing is then mailed back to its seller.
static void test_market_the_sweep_waits_for_a_step_in_flight() {
    std::printf("the Marketplace: the expiry sweep never overtakes a step of the listing\n");
    MarketDb db;
    const svc::Character record = buyer_record();
    db.store_character(record);
    const std::string listing = db.seed_listing(kSeller, "Brannoc", kNode, fi::kPotion, 10, kUnitPrice);
    db.hold_buy = true;
    MarketHarness h(record, &db);
    ready_to_trade(h);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_sends({h.client.actor(h.pc_ch, purchase_request(market, guid_of_hex(listing), 3), true)});
    CHECK(db.wait_started(3000), "the purchase is in flight, before the listing's time");
    {
        std::lock_guard<std::mutex> lock(db.mu);
        db.rows[0].l.expiry_date_ms = market_db::wall_ms() - 1;   // the database's clock passes the listing's time while the step waits
    }
    h.fx.world->tick_world(world_time_at(h.t) + 300000.0);   // (and the world's clock is well past it: the sweep looks at the listing)
    {
        std::lock_guard<std::mutex> lock(db.mu);
        CHECK(db.expire_calls == 0, "the sweep did not ask for the expiry: a step of the listing is in flight");
    }
    db.release_all();
    h.settle();
    CHECK(h.s->wallet().copper() == kStartPurse && potion_units(h.s->inventory()) == 5, "the database refused the purchase (its time had come): the bags and the purse are as they were");
    CHECK(db.sale_mails(kSeller).empty() && db.collected_of(kNode) == 0, "no sale mail and no tax");
    CHECK(tick_world_until(h, [&] { return db.status_of(listing) == market_db::kExpiredClaimed; }, 5000), "the refused purchase swept the listing at once: it is mailed back to its seller");
    CHECK(db.mails_of(kSeller).size() == 1 && db.mails_of(kSeller)[0].items.size() == 1 && db.mails_of(kSeller)[0].items[0].item.quantity == 10, "the seller has the 10 units by mail");
}

/// The memory index of listings takes a listing out, shrinks one and lists the ones that are due.
static void test_market_memory_store_follows_the_sales() {
    std::printf("the Marketplace: the listings' memory index follows a sale, a removal and an expiry\n");
    ::aoc::worldd::market::MemoryMarketStore store;
    const auto make = [](uint32_t n, int64_t node, uint32_t seller, int32_t quantity, double expires) {
        ::aoc::worldd::market::Listing l;
        l.node = node;
        l.seller = repl::GuidValue{seller, 2, 3, 4};
        l.seller_name = "s" + std::to_string(seller);
        l.guid = repl::GuidValue{n, 9, 9, 9};
        l.item.item_record_id = fi::kPotion;
        l.item.instance_guid = guid_n(n);
        l.item.quantity = quantity;
        l.price_per_unit = 100;
        l.issue_date = 10.0 + n;
        l.expiration_date = expires;
        return l;
    };
    store.add(make(1, kNode, 1, 10, 100.0));
    store.add(make(2, kNode, 1, 5, 200.0));
    store.add(make(3, kNode, 2, 7, 150.0));
    store.add(make(4, kNode + 1, 2, 1, 120.0));
    CHECK(store.size() == 4 && store.count(repl::GuidValue{1, 2, 3, 4}) == 2 && store.storefronts(kNode).size() == 2, "four listings, two at the market of the node");
    CHECK(store.set_quantity(repl::GuidValue{1, 9, 9, 9}, 4) && store.find(repl::GuidValue{1, 9, 9, 9})->item.quantity == 4, "a part sale leaves its units");
    CHECK(!store.set_quantity(repl::GuidValue{1, 9, 9, 9}, 0) && !store.set_quantity(repl::GuidValue{77, 9, 9, 9}, 3), "no units, and a listing that is not there, are not set");
    const std::vector<::aoc::worldd::market::Listing> due = store.expired(160.0, 10);
    CHECK(due.size() == 3 && due[0].guid.a == 1 && due[1].guid.a == 3 && due[2].guid.a == 4, "the three listings past 160 seconds are due, oldest first");
    CHECK(store.expired(160.0, 2).size() == 2, "the sweep takes a batch at most");
    CHECK(store.remove(repl::GuidValue{3, 9, 9, 9}) && store.find(repl::GuidValue{3, 9, 9, 9}) == nullptr && store.size() == 3, "a sold listing leaves");
    CHECK(!store.remove(repl::GuidValue{3, 9, 9, 9}), "it leaves once");
    CHECK(store.count(repl::GuidValue{2, 2, 3, 4}) == 1 && store.listings(kNode, repl::GuidValue{1, 2, 3, 4}).size() == 2 && store.listings(kNode, repl::GuidValue{2, 2, 3, 4}).empty(), "the indexes follow");
    CHECK(store.find(repl::GuidValue{1, 9, 9, 9}) && store.find(repl::GuidValue{2, 9, 9, 9}) && store.find(repl::GuidValue{4, 9, 9, 9}), "the others are where they were");
    CHECK(store.storefronts(kNode).size() == 1 && store.storefronts(kNode + 1).size() == 1, "and the storefronts");
}

/// A listing as FMarketplaceItemData carries it, read from element `e` of a data answer.
static repl::MarketListing listing_of_element(const repl::RpcCall& c, const repl::ElementState& e) {
    const char* array = "MarketplaceItemData";
    repl::MarketListing l;
    l.node = member_number(c, array, e, "MarketplaceItemData.NodeGuid").value_or(0);
    l.seller = repl::GuidValue{member_word(c, array, e, "MarketplaceItemData.PlayerGuid.A").value_or(0), member_word(c, array, e, "MarketplaceItemData.PlayerGuid.B").value_or(0),
                               member_word(c, array, e, "MarketplaceItemData.PlayerGuid.C").value_or(0), member_word(c, array, e, "MarketplaceItemData.PlayerGuid.D").value_or(0)};
    l.seller_name = member_text(c, array, e, "MarketplaceItemData.PlayerName");
    l.guid = repl::GuidValue{member_word(c, array, e, "MarketplaceItemData.MarketplaceItemGuid.A").value_or(0), member_word(c, array, e, "MarketplaceItemData.MarketplaceItemGuid.B").value_or(0),
                             member_word(c, array, e, "MarketplaceItemData.MarketplaceItemGuid.C").value_or(0), member_word(c, array, e, "MarketplaceItemData.MarketplaceItemGuid.D").value_or(0)};
    if (const auto* item = repl::rpcf::as<repl::ItemInstance>(member_of(c, array, e, "MarketplaceItemData.Item"))) l.item = *item;
    l.item_name = member_text(c, array, e, "MarketplaceItemData.ItemName");
    if (const auto* price = repl::rpcf::as<repl::CurrencyContainer>(member_of(c, array, e, "MarketplaceItemData.PricePerUnit"))) l.price = *price;
    if (const auto* issue = repl::rpcf::as<double>(member_of(c, array, e, "MarketplaceItemData.IssueDate"))) l.issue_date = *issue;
    if (const auto* expiry = repl::rpcf::as<double>(member_of(c, array, e, "MarketplaceItemData.ExpirationDate"))) l.expiration_date = *expiry;
    l.status = static_cast<uint8_t>(member_enum(c, array, e, "MarketplaceItemData.Status").value_or(99));
    return l;
}

/// What the reader made of a recorded call, in words.
static std::string describe_call(const char* what, const std::optional<repl::RpcCall>& c) {
    if (!c) return std::string(what) + ": no call";
    return std::string(what) + ": " + (c->rpc ? c->rpc->name : "?") + (c->decoded ? ", decoded, " : ", NOT decoded, ") + std::to_string(c->param_bits) + " parameter bits";
}

/// The data answers retail sent before and after the first of the recorded buys (one unit of a listing that held two).  Joined, the three pieces of each are an answer of 22,687 bits, and
/// the two answers differ in exactly two neighbouring bits of that listing's units (a packed 2 becoming 1): the answer after a part sale keeps the listing, in the same place and
/// the same form, with the units that are left and nothing else changed.  Where the reader can read the joined answers, the listing's units are the units before minus the one
/// bought, every other listing is as it was, and the answer our builder makes from the decoded listings is the recorded one.
static void test_market_recorded_data_answer_after_a_part_sale() {
    std::printf("the Marketplace: the recorded data answer after a part sale is the one our layout builds\n");
    const BunchWriter a_bits = recorded_chain({kDataFirstPiece, kDataBeforeMiddle, kDataLastPiece});
    const BunchWriter b_bits = recorded_chain({kDataFirstPiece, kDataAfterMiddle, kDataLastPiece});
    std::vector<size_t> differing;
    for (size_t i = 0; i < a_bits.bit_pos() && i < b_bits.bit_pos(); ++i) {
        if (((a_bits.data()[i / 8] >> (i % 8)) & 1) != ((b_bits.data()[i / 8] >> (i % 8)) & 1)) differing.push_back(i);
    }
    CHECK(a_bits.bit_pos() == 22687 && b_bits.bit_pos() == 22687, "each answer is the three pieces joined: 22,687 bits");
    CHECK(differing.size() == 2 && differing[1] == differing[0] + 1 && differing[0] >= kDataFirstPiece.bits && differing[1] < kDataFirstPiece.bits + kDataBeforeMiddle.bits,
          ("the two recorded answers differ in two neighbouring bits of the middle piece: " + std::to_string(differing.size()) + " bits differ").c_str());
    const std::optional<repl::RpcCall> before = call_in(a_bits, true);
    const std::optional<repl::RpcCall> after = call_in(b_bits, true);
    const std::optional<repl::RpcCall> bought = recorded_call(kBuy1Request, false);
    CHECK(bought && bought->decoded, "the first buy's request reads");
    if (!bought || !bought->decoded) return;
    if (!before || !after || !before->decoded || !after->decoded) {
        std::printf("  [note] the reader does not decode the recorded data answers (%s; %s): they are compared bit for bit only\n", describe_call("before", before).c_str(),
                    describe_call("after", after).c_str());
        return;
    }
    const std::optional<repl::MarketPurchase> purchase = repl::parse_market_purchase(*bought);
    const repl::ArrayValue* a = array_of(*before, "MarketplaceItemData");
    const repl::ArrayValue* b = array_of(*after, "MarketplaceItemData");
    CHECK(purchase && a && b && a->elements.size() == b->elements.size() && a->elements.size() >= 2, "both answers hold the same number of listings");
    if (!purchase || !a || !b || a->elements.size() != b->elements.size()) return;
    int found = 0;
    bool others_same = true;
    for (size_t i = 0; i < a->elements.size(); ++i) {
        const repl::MarketListing x = listing_of_element(*before, a->elements[i]), y = listing_of_element(*after, b->elements[i]);
        if (x.guid == purchase->listing) {
            ++found;
            repl::MarketListing y_with_before_units = y;
            y_with_before_units.item.quantity = x.item.quantity;
            CHECK(x.item.quantity == y.item.quantity + static_cast<uint32_t>(purchase->quantity), "the bought listing shows the units that are left: the answer's units before minus the units bought");
            CHECK(y_with_before_units == x && y.status == 0 && x.status == 0, "nothing else of it changed: the same guid, price, dates and status LISTED");
        } else {
            others_same = others_same && a->elements[i] == b->elements[i];
        }
    }
    CHECK(found == 1 && others_same, "the listing is in the answer once, and every other listing is exactly as it was");
    std::vector<repl::MarketListing> listings;
    for (const repl::ElementState& e : b->elements) listings.push_back(listing_of_element(*after, e));
    const repl::GuidValue seller{word_of(*after, "PlayerGuid.A").value_or(0), word_of(*after, "PlayerGuid.B").value_or(0), word_of(*after, "PlayerGuid.C").value_or(0), word_of(*after, "PlayerGuid.D").value_or(0)};
    const std::optional<repl::RpcParams> built = repl::market_data_params(*after->rpc, seller, listings);
    CHECK(built && params_write_same_bits(*after->rpc, *built, after->params), "the answer our builder makes from the decoded listings is the recorded one after the sale, bit for bit");
}


AOC_REGISTER_TEST(test_market_lost_answer_is_asked_again);
AOC_REGISTER_TEST(test_market_logout_during_a_purchase);
AOC_REGISTER_TEST(test_market_logout_during_a_removal);
AOC_REGISTER_TEST(test_market_logout_during_a_step_writes_the_kept_buffs_with_the_bags);
AOC_REGISTER_TEST(test_market_restart_in_the_middle_of_a_purchase);
AOC_REGISTER_TEST(test_market_expiry_mails_the_stack_back);
AOC_REGISTER_TEST(test_market_the_seller_takes_the_money_by_mail);
AOC_REGISTER_TEST(test_market_a_full_purse_refuses_the_money);
AOC_REGISTER_TEST(test_market_money_claim_refused_and_handed_over);
AOC_REGISTER_TEST(test_market_step_and_mail_claim_wait_for_each_other);
AOC_REGISTER_TEST(test_market_the_sweep_waits_for_a_step_in_flight);
AOC_REGISTER_TEST(test_market_memory_store_follows_the_sales);
AOC_REGISTER_TEST(test_market_recorded_data_answer_after_a_part_sale);
