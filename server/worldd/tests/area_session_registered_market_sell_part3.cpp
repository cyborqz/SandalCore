// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_registered_market_sell_part3.cpp: registered Marketplace kept-buff, mail-claim, range and wire tests
// ============================================================================
#include "area_session_market_helpers.h"

/// A logout while the listing's save is in flight: the bags the world writes afterwards carry the kept buffs, whether the store kept the listing or refused it, and a new session has them.
static void test_marketplace_logout_during_a_save_writes_the_kept_buffs_with_the_bags() {
    std::printf("the Marketplace: a seller who logs out while a save is in flight has the kept buffs written with the final bag, and a new session has the buff\n");
    const abilities::Catalog* catalog = market_effect_catalog();
    CHECK(catalog != nullptr, "the real content.db's effects are there");
    if (!catalog) return;
    for (const bool accepted : {true, false}) {
        MarketSaveSink sink;
        sink.hold = true;
        if (!accepted) {
            sink.answer = svc::CallStatus::Refused;
            sink.reason = "the store refused it";
        }
        const svc::SavedEffect buff = market_kept_buff();
        svc::Character record = cyb_record();
        record.effects = {buff};
        MarketHarness h(record, &sink);
        h.fx.world->set_ability_catalog(catalog);
        std::string guid;
        int64_t purse = 0;
        repl::GuidValue seller;
        if (!list_destroy_and_log_out(h, sink, 1, guid, purse, seller)) {
            sink.release();
            return;
        }
        const size_t bags_before = sink.inventories.size();
        sink.release();
        CHECK(step_world_until(h, [&] { return sink.inventories.size() > bags_before; }, 3000), "the final bag is written once the save is answered");
        svc::Character next = cyb_record();
        {
            std::lock_guard<std::mutex> lock(sink.mu);
            CHECK(sink.bag_effects.size() == 1 && market_same_kept_buff(sink.bag_effects.back(), buff),
                  "the final bag is the seven-argument call: it names the kept buffs, the scroll's row, so the service stores them with the bags");
            next.effects = sink.bag_effects.empty() ? std::vector<svc::SavedEffect>() : sink.bag_effects.back();
        }
        if (!sink.inventories.empty()) next.items = sink.inventories.back();
        MarketPeer again(h, next);
        again.play();
        CHECK(market_session_keeps_buff(*again.s, buff.effect_guid), "a new session of the seller has the buff");
        again.s->finish("the client left");
    }
}

/// A logout while the save is being tried again: the world finishes it, and the listing is made.
static void test_marketplace_logout_during_an_unclear_save_finishes_it() {
    std::printf("the Marketplace: a seller who logs out while an unclear save is tried again still has the listing\n");
    MarketSaveSink sink;
    sink.answers = {svc::CallStatus::Unavailable};
    sink.hold = true;
    sink.hold_attempt = 2;   // the second try waits: the logout comes while the save is undecided
    MarketHarness h(cyb_record(), &sink);
    std::string guid;
    int64_t purse = 0;
    repl::GuidValue seller;
    if (!list_destroy_and_log_out(h, sink, 2, guid, purse, seller)) {
        sink.release();
        return;
    }
    const size_t bags_before = sink.inventories.size();
    CHECK(h.fx.world->market_listings()->count(seller) == 0, "the listing is not in the world while the save is undecided");
    sink.release();
    CHECK(step_world_until(h, [&] { return h.fx.world->market_listings()->count(seller) == 1; }, 3000), "the world takes the answer: the listing is in the market");
    CHECK(step_world_until(h, [&] { return sink.inventories.size() > bags_before; }, 3000), "the final bag is written after the listing");
    CHECK(sink.market_saves.size() == 2, "the save was asked for twice, no more");
    CHECK(!sink.bag_wallets.empty() && !sink.bag_wallets.back().empty() && sink.bag_wallets.back()[0].amount == purse - 1000, "the final purse has paid the fee once");
    check_listing_shown_to_a_new_session(h, seller);
}

/// The listings are read again, off the network thread, when the first read failed: until they are read a registration is refused and no storefront answers.
static void test_marketplace_failed_read_is_tried_again() {
    std::printf("the Marketplace: a world whose first read of the listings failed reads them again\n");
    MarketSaveSink sink;
    const svc::Character who = cyb_record();
    const std::optional<repl::GuidValue> seller = items::guid_of(who.id);
    CHECK(seller.has_value(), "the seller's id reads as a guid");
    if (!seller) return;
    const int64_t unix_now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    svc::MarketListing row;
    row.id = guid_n(0x9101);
    row.seller_id = who.id;
    row.seller_name = "cyb";
    row.node = kNode;
    row.item = make_item(Bag, 1, fi::kPotion, 921, 5);
    row.item.quantity = 2;
    row.price_per_unit = kPrice;
    row.status = 0;
    row.issue_date_ms = unix_now - 3'600'000;
    row.expiry_date_ms = row.issue_date_ms + 259'200'000;
    sink.saved_listings.listings.push_back(row);
    svc::MarketListingsResult down;
    down.status = svc::CallStatus::Unavailable;
    down.reason = "the character service is not up yet";
    sink.reads.push_back(down);
    MarketHarness h(who, &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    CHECK(!h.fx.world->market_listings()->loaded(), "the listings are not loaded: the first read failed");
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    size_t from = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), h.pc_ch);
    const std::vector<repl::RpcCall> refused_calls = pc_calls_since(h, from);
    const repl::RpcCall* refused = registration_answer(refused_calls);
    CHECK(refused && enum_of(*refused, "Response").value_or(0) == 1 && h.s->wallet().copper() == purse, "a registration before the listings are read is refused with ERROR_GENERIC (1) and takes nothing");
    from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    const std::vector<repl::RpcCall> none_calls = pc_calls_since(h, from);
    const repl::RpcCall* none = call_named(none_calls, "ClientReceiveMarketplaceHeaders");
    CHECK(none == nullptr || array_of(*none, "Headers") == nullptr, "no storefront answers before the listings are read");
    h.run(milliseconds(30'000));   // the world runs half a minute before the world's step takes the rows the second read got
    double loaded_at = 0;          // the world's time at the step that took the rows, and Unix time then
    int64_t unix_at_load = 0;
    CHECK(step_world_until(h, [&] {
              if (!h.fx.world->market_listings()->loaded()) return false;
              loaded_at = world_time_at(h.t);
              unix_at_load = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
              return true;
          }, 3000),
          "the listings are loaded after the read was tried again");
    CHECK(loaded_at > 30.0, "the world's time had passed half a minute when the rows were taken");
    CHECK(sink.read_calls.load() == 2, "the listings were read twice");
    CHECK(h.fx.world->market_listings()->size() == 1 && h.fx.world->market_listings()->count(*seller) == 1, "the saved listing is in the world");
    from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    const std::vector<repl::RpcCall> header_calls = pc_calls_since(h, from);
    const repl::RpcCall* headers = call_named(header_calls, "ClientReceiveMarketplaceHeaders");
    const repl::ArrayValue* fronts = headers ? array_of(*headers, "Headers") : nullptr;
    CHECK(fronts && fronts->elements.size() == 1, "the storefront shows the saved listing");
    // the dates are the saved Unix times on the client's clock as it reads at the step that took the rows, not as it read when the world started
    const double expected_issue = bootstrap::effect_clock(loaded_at) + (static_cast<double>(row.issue_date_ms) - static_cast<double>(unix_at_load)) / 1000.0;
    const double expected_expiry = bootstrap::effect_clock(loaded_at) + (static_cast<double>(row.expiry_date_ms) - static_cast<double>(unix_at_load)) / 1000.0;
    if (fronts && fronts->elements.size() == 1) {
        const auto* date = repl::rpcf::as<double>(member_of(*headers, "Headers", fronts->elements[0], "Headers.IssueDate"));
        CHECK(date && std::fabs(*date - expected_issue) < 0.2, "the storefront's issue date is the saved one on the client's clock");
    }
    from = h.got.size();
    h.client_request(data_request(market, *seller, true), h.pc_ch);
    const std::vector<repl::RpcCall> data_calls = pc_calls_since(h, from);
    const repl::RpcCall* data = call_named(data_calls, "ClientReceiveMarketplaceData");
    const repl::ArrayValue* sold = data ? array_of(*data, "MarketplaceItemData") : nullptr;
    CHECK(sold && sold->elements.size() == 1, "the Sell tab shows the saved listing");
    if (sold && sold->elements.size() == 1) {
        const auto* issue = repl::rpcf::as<double>(member_of(*data, "MarketplaceItemData", sold->elements[0], "MarketplaceItemData.IssueDate"));
        const auto* expiry = repl::rpcf::as<double>(member_of(*data, "MarketplaceItemData", sold->elements[0], "MarketplaceItemData.ExpirationDate"));
        CHECK(issue && std::fabs(*issue - expected_issue) < 0.2, "the Sell tab's issue date is the saved one on the client's clock");
        CHECK(expiry && std::fabs(*expiry - expected_expiry) < 0.2, "the Sell tab's expiry date is the saved one on the client's clock");
    }
    from = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*h.s->inventory().at(Bag, 1)), 2, kPrice), h.pc_ch);
    const std::vector<repl::RpcCall> made_calls = pc_calls_since(h, from);
    const repl::RpcCall* made = registration_answer(made_calls);
    CHECK(made && enum_of(*made, "Response").value_or(1) == 0, "a registration is made once the listings are read");
}

/// A mail claim writes the seller's bags on the mail worker: a listing is refused while one is in flight, and made, with the claimed item in its bags, after it.
static void test_marketplace_listing_waits_for_a_mail_claim() {
    std::printf("the Marketplace: a listing is refused while a mail claim writes the bags\n");
    MarketSaveSink sink;
    const std::string mail_id = guid_n(9001), attachment = guid_n(9101);
    sink.mails.push_back(potion_mail(mail_id, attachment));
    sink.hold_claim = true;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    h.client_request(actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerFetchMail", {}), h.pc_ch);
    CHECK(h.s->mail_loaded(), "the mails are loaded");
    h.client_sends({h.client.actor(h.pc_ch, claim_request(h, mail_id), true)});
    CHECK(sink.wait_claim_started(3000), "the claim's bag save is in flight");
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    const svc::InventoryItem* claimed = h.s->inventory().at(Bag, 2);
    CHECK(held && held->quantity == 5 && claimed && claimed->instance_guid == attachment && potion_units(h.s->inventory()) == 6, "the claimed potion is in the next slot: six units in all");
    if (!held) {
        sink.release_claim();
        return;
    }
    const std::string guid = held->instance_guid;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const int64_t purse = h.s->wallet().copper();
    const size_t from = h.got.size();
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    for (int i = 0; i < 5; ++i) h.step();
    const std::vector<repl::RpcCall> refused_calls = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(refused_calls);
    CHECK(answer && enum_of(*answer, "Response").value_or(0) == 1, "the listing is refused with ERROR_GENERIC (1) while the claim is in flight");
    const svc::InventoryItem* still = h.s->inventory().at(Bag, 1);
    CHECK(still && still->quantity == 5 && potion_units(h.s->inventory()) == 6 && h.s->wallet().copper() == purse, "the refusal takes neither units nor money");
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        CHECK(sink.market_saves.empty(), "no listing save was asked for");
    }
    sink.release_claim();
    h.settle();
    const svc::InventoryItem* after_claim = h.s->inventory().at(Bag, 1);
    CHECK(after_claim && after_claim->instance_guid == guid, "the claim is done and the stack is where it was");
    if (!after_claim) return;
    h.client_request(sell_request(market, items::to_instance(*after_claim), 2, kPrice), h.pc_ch);
    std::lock_guard<std::mutex> lock(sink.mu);
    CHECK(sink.market_saves.size() == 1, "the listing is saved once the claim is done");
    if (sink.market_saves.size() == 1) {
        int64_t units = 0;
        for (const svc::InventoryItem& it : sink.save_bags[0]) units += it.item_record_id == fi::kPotion ? it.quantity : 0;
        CHECK(units == 4, "its bags hold the claimed potion: three of the stack and the claimed one");
    }
}

/// A mail claim is turned down while a listing's save writes the bags, and goes through after it.
static void test_marketplace_mail_claim_waits_for_a_listing() {
    std::printf("the Marketplace: a mail claim is turned down while a listing's save writes the bags\n");
    MarketSaveSink sink;
    sink.hold = true;
    const std::string mail_id = guid_n(9002), attachment = guid_n(9102);
    sink.mails.push_back(potion_mail(mail_id, attachment));
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    h.client_request(actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerFetchMail", {}), h.pc_ch);
    CHECK(h.s->mail_loaded(), "the mails are loaded");
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) {
        sink.release();
        return;
    }
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    CHECK(sink.wait_started(3000), "the listing's save is in flight");
    h.client_sends({h.client.actor(h.pc_ch, claim_request(h, mail_id), true)});
    for (int i = 0; i < 5; ++i) h.step();
    CHECK(sink.claim_saves.load() == 0, "no mail claim wrote the bags while the listing's save is in flight");
    const svc::InventoryItem* rest = h.s->inventory().at(Bag, 1);
    CHECK(rest && rest->quantity == 3 && potion_units(h.s->inventory()) == 3 && !h.s->inventory().at(Bag, 2), "the claim placed nothing in the bag");
    sink.release();
    h.settle();
    h.client_request(claim_request(h, mail_id), h.pc_ch);
    CHECK(sink.claim_saves.load() == 1, "the claim goes through once the listing is saved");
    const svc::InventoryItem* after = h.s->inventory().at(Bag, 2);
    CHECK(after && after->instance_guid == attachment && potion_units(h.s->inventory()) == 4, "the claimed potion is in the bag");
}

// ---- the reach to the Manager, the answers of a second login, and the answers against the recorded ones --------------------------------------------------------------

/// A client move on the ground: the time stamp, the place and whether the player holds the walk key.
static repl::NetworkMove walk_move(float ts, double x, double y, double z, bool moving) {
    repl::NetworkMove m;
    m.time_stamp = ts;
    m.acceleration = repl::quantize_vector(10, moving ? 100 : 0, 0, 0);
    m.location = repl::quantize_vector(100, x, y, z);
    m.movement_mode = repl::kMoveWalking;
    m.input_bits = moving ? 1 : 0;
    return m;
}

static BunchWriter walk_bunch(const repl::NetworkMove& mv) {
    const schema::ClassSchema& cls = class_named("PlayerPawn_C");
    const schema::NetField* f = cls.field("ServerMovePacked");
    BunchWriter out;
    repl::MovePacked p;
    p.new_move = mv;
    BunchWriter params;
    BunchWriter field;
    if (!f || !repl::write_move_packed(params, p) || repl::write_field(cls, f->index, params, field) == 0) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

/// The client walks along x at `cm_per_s`: a move every 100 ms, each answered by the server's tick.
struct Walker {
    MarketHarness& h;
    float          ts = 10.0f;
    double         x, y, z;
    explicit Walker(MarketHarness& harness) : h(harness), x(harness.s->movement().good().x), y(harness.s->movement().good().y), z(harness.s->movement().good().z) {}
    void move(bool moving) {
        ts += 0.1f;
        h.client_sends({h.client.actor(h.pawn_ch, walk_bunch(walk_move(ts, x, y, z, moving)), /*reliable=*/false)});
        h.step(milliseconds(100));
    }
    void to(double target, double cm_per_s) {
        while (std::fabs(target - x) > 1e-6) {
            const double stride = cm_per_s * 0.1;
            x += std::fabs(target - x) <= stride ? target - x : (target > x ? stride : -stride);
            move(true);
        }
        move(false);
    }
};

/// The reach to the Manager (1000 units) is measured from where the player stands now, not from the place the last periodic save recorded: a player whose last save is far away
/// walks to the Manager, and his calls are answered.
static void test_marketplace_range_follows_the_live_position() {
    std::printf("the Marketplace: the reach to the Manager is measured from where the player stands\n");
    MarketSaveSink sink;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    Walker w(h);
    const double home = w.x;
    w.to(home - 2500, 300);   // 33 m from the Manager, who stands 8 m from the login spot
    CHECK(std::fabs(h.s->movement().good().x - (home - 2500)) < 1.0, "the player walked 25 m away");
    const size_t saves = h.s->positions_handed_over();
    for (int i = 0; i < 700 && h.s->positions_handed_over() == saves; ++i) w.move(false);
    CHECK(h.s->positions_handed_over() > saves, "the periodic save recorded the far place");
    const size_t saves_at_the_far_place = h.s->positions_handed_over();
    w.to(home, 300);   // back at the Manager's 8 m, before the next save
    CHECK(std::fabs(h.s->movement().good().x - home) < 1.0, "the player walked back to the Manager");
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    const repl::GuidValue seller = character_guid(h);
    size_t from = h.got.size();
    h.open_market(h.manager);
    CHECK(count_calls(pc_calls_since(h, from), "ClientOpenMarketplaceUI") == 1, "the Manager opens his window");
    from = h.got.size();
    h.client_request(market_headers_request(market, 1843), h.pc_ch);
    CHECK(count_calls(pc_calls_since(h, from), "ClientReceiveMarketplaceHeaders") == 1, "the storefront request is answered");
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    from = h.got.size();
    h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), h.pc_ch);
    const std::vector<repl::RpcCall> listed = pc_calls_since(h, from);
    const repl::RpcCall* answer = registration_answer(listed);
    CHECK(answer && enum_of(*answer, "Response").value_or(1) == 0, "the listing is made");
    from = h.got.size();
    h.client_request(data_request(market, seller, true), h.pc_ch);
    const std::vector<repl::RpcCall> data_calls = pc_calls_since(h, from);
    const repl::RpcCall* data = call_named(data_calls, "ClientReceiveMarketplaceData");
    const repl::ArrayValue* sold = data ? array_of(*data, "MarketplaceItemData") : nullptr;
    CHECK(sold && sold->elements.size() == 1, "the Sell tab request is answered with the listing");
    CHECK(h.s->positions_handed_over() == saves_at_the_far_place, "no periodic save came between the walk and these calls: the last save still records the far place");
}

/// The same character logs out and in again on the same world: the storefront shows the seller, and the Sell tab's data, asked with the header's guid and with the
/// character's own guid, carries the listing.
static void test_marketplace_relog_shows_the_listing() {
    std::printf("the Marketplace: a seller who logs out and in again sees the listing in the storefront and the data\n");
    MarketSaveSink sink;
    MarketHarness h(cyb_record(), &sink);
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return;
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), h.pc_ch);
    CHECK(h.fx.world->market_listings()->size() == 1, "the world holds the listing");
    h.s->finish("the client left");
    h.s.reset();

    MarketPeer peer(h, cyb_record());
    peer.play();
    size_t from = peer.got.size();
    peer.request(interact(market_component(h.fx.world->registry(), h.manager)), peer.pawn_ch);
    CHECK(count_calls(market_calls_since(peer.got, peer.pc_ch, from), "ClientOpenMarketplaceUI") == 1, "the second session opens the Manager's window");
    from = peer.got.size();
    peer.request(market_headers_request(market, 1843), peer.pc_ch);
    const std::vector<repl::RpcCall> header_calls = market_calls_since(peer.got, peer.pc_ch, from);
    const repl::RpcCall* headers = call_named(header_calls, "ClientReceiveMarketplaceHeaders");
    const repl::ArrayValue* fronts = headers ? array_of(*headers, "Headers") : nullptr;
    CHECK(fronts && fronts->elements.size() == 1, "the storefront shows one seller");
    if (!fronts || fronts->elements.size() != 1) return;
    const repl::ElementState& front = fronts->elements[0];
    const repl::GuidValue header_guid{member_word(*headers, "Headers", front, "Headers.PlayerGuid.A").value_or(0), member_word(*headers, "Headers", front, "Headers.PlayerGuid.B").value_or(0),
                                      member_word(*headers, "Headers", front, "Headers.PlayerGuid.C").value_or(0), member_word(*headers, "Headers", front, "Headers.PlayerGuid.D").value_or(0)};
    const auto& own = peer.s->bootstrap().setup().character_guid;
    const repl::GuidValue own_guid{own[0], own[1], own[2], own[3]};
    CHECK(header_guid == own_guid, "the storefront names the seller by the guid the character has in the second session");
    for (const repl::GuidValue& asked : {header_guid, own_guid}) {
        from = peer.got.size();
        peer.request(data_request(market, asked, true), peer.pc_ch);
        const std::vector<repl::RpcCall> data_calls = market_calls_since(peer.got, peer.pc_ch, from);
        const repl::RpcCall* data = call_named(data_calls, "ClientReceiveMarketplaceData");
        const repl::ArrayValue* sold = data ? array_of(*data, "MarketplaceItemData") : nullptr;
        CHECK(data && word_of(*data, "PlayerGuid.A") == asked.a && word_of(*data, "PlayerGuid.D") == asked.d, "the data answer names the seller asked about");
        CHECK(sold && sold->elements.size() == 1, "the data answer carries the listing");
        if (sold && sold->elements.size() == 1) {
            const auto* item = repl::rpcf::as<repl::ItemInstance>(member_of(*data, "MarketplaceItemData", sold->elements[0], "MarketplaceItemData.Item"));
            CHECK(item && item->quantity == 2 && item->record_id == static_cast<uint64_t>(fi::kPotion), "the listing holds the two potions");
        }
    }
}

/// The calls of the window leave a line each: the answers say what they carried, and a call that is ignored says why.
static void test_marketplace_answers_are_logged() {
    std::printf("the Marketplace: each storefront and data answer, and each ignored call, leaves a line\n");
    MarketSaveSink sink;
    std::ostringstream log;
    auto logger = std::make_shared<spdlog::logger>("market_log_test", std::make_shared<spdlog::sinks::ostream_sink_mt>(log, true));
    logger->set_level(spdlog::level::info);
    const std::shared_ptr<spdlog::logger> previous = spdlog::default_logger();
    spdlog::set_default_logger(logger);
    repl::GuidValue seller;
    {
        MarketHarness h(cyb_record(), &sink);
        h.play();
        h.run(milliseconds(1500));
        h.open_market(h.manager);
        const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
        const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
        seller = character_guid(h);
        h.client_request(market_headers_request(market, 1843), h.pc_ch);
        if (held) h.client_request(sell_request(market, items::to_instance(*held), 2, kPrice), h.pc_ch);
        h.client_request(market_headers_request(market, 1843), h.pc_ch);
        h.client_request(data_request(market, seller, true), h.pc_ch);
        h.s->gm_teleport(h.conn, kCx - 4000, kCy, bootstrap::kDefaultSpawn.z, h.t, "the test");   // 48 m from the Manager
        h.client_request(market_headers_request(market, 1843), h.pc_ch);
        h.client_request(data_request(market, seller, true), h.pc_ch);
    }
    spdlog::set_default_logger(previous);
    spdlog::drop("market_log_test");
    std::istringstream lines(log.str());
    std::string line;
    std::vector<std::string> pages, answers, ignored;
    while (std::getline(lines, line)) {
        if (line.find("[market]") == std::string::npos) continue;
        if (line.find("storefront page") != std::string::npos) pages.push_back(line);
        if (line.find("the data of seller") != std::string::npos) answers.push_back(line);
        if (line.find("is ignored") != std::string::npos) ignored.push_back(line);
    }
    CHECK(pages.size() == 2, "one line for each storefront page that was sent");
    if (pages.size() == 2) {
        CHECK(pages[0].find(std::to_string(kNode)) != std::string::npos && pages[0].find("0 storefront(s)") != std::string::npos, "the first page names the node and holds no storefront");
        CHECK(pages[1].find("1 storefront(s)") != std::string::npos, "the second page holds the seller's storefront");
    }
    CHECK(answers.size() == 1, "one line for the data that was sent");
    if (answers.size() == 1) {
        char guid[64];
        std::snprintf(guid, sizeof guid, "%u/%u/%u/%u", seller.a, seller.b, seller.c, seller.d);
        CHECK(answers[0].find(guid) != std::string::npos && answers[0].find(std::to_string(kNode)) != std::string::npos && answers[0].find("1 listing(s)") != std::string::npos,
              "the line names the node, the guid that was asked and the listing sent");
    }
    CHECK(ignored.size() == 2, "one line for each call that was ignored");
    for (const std::string& each : ignored) CHECK(each.find(" m away") != std::string::npos, "the line says how far the Manager is");
}

/// The retail answers the emulator reads in its tests, as one bunch of the PlayerController's channel each: a seller's data with one listing, and a storefront page of two
/// sellers (the answer to a search for "ruby").
static const char* kRecordedDataBunch = "be8888b30f1251c3169163296358a7076415fcbda66b00409e955d09b4180000a2862d22c752c6b04e0fc82af87b4d57020000001d5a99599a5b181b00320b8b664d93dc16f77c142354d826d17f0074d59df2142a01010000000000000000b02000000080fb1351b87d2573820b6012defb28400c403ad70249306f0400000000000000000000000000000000f727a270fb4ae60417c024bcf75180188074ae059260de08000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000c003000040539a5cd9dd9b5d991b88549adb194000000000004059d703790a5540ee0ceacb4a9501fa00000000000000d3aa9eae7b725a10d3aa9eae1f925a1000";
static const char* kRecordedHeadersBunch = "56538c134a31cfcaae045a0c00a000409e955d09b41800c0e3ac3187c5d372c1404114ee57c052840200008051195bd8599d1b5918c00500008051195bd8599d1b59d8c91cc814dd9b5c9999dc9b1b1d00ffba3475f53a5a903c2bbb1268310080e802227170a0bd08d050d6d1cd65bd0c06000000a43436b6bb3436b6b4b036800c000000a43436b6bb3436b6b4b0b693399029ba37b93233b937373a008759a1a1fe19b52016000000c8d589e50108";

/// The first call of the recorded bunch (nullopt when it does not read).
static std::optional<repl::RpcCall> recorded_pc_call(const char* hex, size_t bits) {
    const std::vector<uint8_t> bytes = recorded_bytes(hex);
    BunchWriter w;
    w.write_bit_range(bytes.data(), 0, bits);
    const auto blocks = repl::read_content_blocks(w.data(), w.bit_pos(), 0);
    if (!blocks) return std::nullopt;
    for (const auto& b : *blocks) {
        if (!b.header.is_actor || b.header.has_rep_layout) continue;
        size_t p = b.payload_pos;
        auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), w.data(), b.payload_pos + b.payload_bits, p);
        if (calls && !calls->empty()) return std::move(calls->front());
    }
    return std::nullopt;
}

/// The data answer the emulator builds from a recorded listing is the recorded answer: every field of the element and the seller's guid, the same values at the same places.
static void test_marketplace_data_answer_is_the_recorded_one() {
    std::printf("the Marketplace: the data answer built from a recorded listing is the recorded answer\n");
    const std::optional<repl::RpcCall> recorded = recorded_pc_call(kRecordedDataBunch, 2217);
    CHECK(recorded && recorded->decoded && recorded->rpc && std::string(recorded->rpc->name) == "ClientReceiveMarketplaceData", "the recorded data answer reads");
    if (!recorded || !recorded->decoded || !recorded->rpc) return;
    const repl::ArrayValue* list = array_of(*recorded, "MarketplaceItemData");
    CHECK(list && list->elements.size() == 1, "it holds one listing");
    if (!list || list->elements.size() != 1) return;
    const repl::ElementState& e = list->elements[0];
    const char* array = "MarketplaceItemData";
    repl::MarketListing l;
    l.node = member_number(*recorded, array, e, "MarketplaceItemData.NodeGuid").value_or(0);
    l.seller = repl::GuidValue{member_word(*recorded, array, e, "MarketplaceItemData.PlayerGuid.A").value_or(0), member_word(*recorded, array, e, "MarketplaceItemData.PlayerGuid.B").value_or(0),
                               member_word(*recorded, array, e, "MarketplaceItemData.PlayerGuid.C").value_or(0), member_word(*recorded, array, e, "MarketplaceItemData.PlayerGuid.D").value_or(0)};
    l.seller_name = member_text(*recorded, array, e, "MarketplaceItemData.PlayerName");
    l.guid = repl::GuidValue{member_word(*recorded, array, e, "MarketplaceItemData.MarketplaceItemGuid.A").value_or(0), member_word(*recorded, array, e, "MarketplaceItemData.MarketplaceItemGuid.B").value_or(0),
                             member_word(*recorded, array, e, "MarketplaceItemData.MarketplaceItemGuid.C").value_or(0), member_word(*recorded, array, e, "MarketplaceItemData.MarketplaceItemGuid.D").value_or(0)};
    if (const auto* item = repl::rpcf::as<repl::ItemInstance>(member_of(*recorded, array, e, "MarketplaceItemData.Item"))) l.item = *item;
    l.item_name = member_text(*recorded, array, e, "MarketplaceItemData.ItemName");
    if (const auto* price = repl::rpcf::as<repl::CurrencyContainer>(member_of(*recorded, array, e, "MarketplaceItemData.PricePerUnit"))) l.price = *price;
    if (const auto* issue = repl::rpcf::as<double>(member_of(*recorded, array, e, "MarketplaceItemData.IssueDate"))) l.issue_date = *issue;
    if (const auto* expiry = repl::rpcf::as<double>(member_of(*recorded, array, e, "MarketplaceItemData.ExpirationDate"))) l.expiration_date = *expiry;
    l.status = static_cast<uint8_t>(member_enum(*recorded, array, e, "MarketplaceItemData.Status").value_or(99));
    const repl::GuidValue asked{word_of(*recorded, "PlayerGuid.A").value_or(0), word_of(*recorded, "PlayerGuid.B").value_or(0), word_of(*recorded, "PlayerGuid.C").value_or(0),
                                word_of(*recorded, "PlayerGuid.D").value_or(0)};
    CHECK(asked == l.seller, "the recorded answer names the seller whose listing it carries");
    const repl::MarketListing one[1] = {l};
    const std::optional<repl::RpcParams> built = repl::market_data_params(*recorded->rpc, asked, one);
    CHECK(built.has_value(), "the answer builds from the recorded listing");
    if (!built) return;
    CHECK(*built == recorded->params, "the built answer holds the recorded values at the recorded places: nothing more, nothing less");
    BunchWriter mine, theirs;
    bool failed = false;
    repl::write_rpc_params(*recorded->rpc, *built, mine, {}, &failed);
    repl::write_rpc_params(*recorded->rpc, recorded->params, theirs, {}, &failed);
    bool same = !failed && mine.bit_pos() == theirs.bit_pos();
    for (size_t i = 0; same && i < mine.bit_pos(); ++i) same = ((mine.data()[i / 8] >> (i % 8)) & 1) == ((theirs.data()[i / 8] >> (i % 8)) & 1);
    CHECK(same, "the built answer is the recorded one bit for bit");
}

/// The storefront page the emulator builds from the recorded storefronts holds the recorded storefronts, the recorded node and the recorded last-page flag.
static void test_marketplace_headers_answer_is_the_recorded_one() {
    std::printf("the Marketplace: the storefront page built from recorded storefronts is the recorded page\n");
    const std::optional<repl::RpcCall> recorded = recorded_pc_call(kRecordedHeadersBunch, 1404);
    CHECK(recorded && recorded->decoded && recorded->rpc && std::string(recorded->rpc->name) == "ClientReceiveMarketplaceHeaders", "the recorded storefront page reads");
    if (!recorded || !recorded->decoded || !recorded->rpc) return;
    const repl::ArrayValue* list = array_of(*recorded, "Headers");
    CHECK(list && list->elements.size() == 2, "it holds two storefronts");
    if (!list || list->elements.size() != 2) return;
    std::vector<repl::MarketHeader> headers;
    for (const repl::ElementState& e : list->elements) {
        repl::MarketHeader h;
        h.node = member_number(*recorded, "Headers", e, "Headers.NodeGuid").value_or(0);
        h.seller = repl::GuidValue{member_word(*recorded, "Headers", e, "Headers.PlayerGuid.A").value_or(0), member_word(*recorded, "Headers", e, "Headers.PlayerGuid.B").value_or(0),
                                   member_word(*recorded, "Headers", e, "Headers.PlayerGuid.C").value_or(0), member_word(*recorded, "Headers", e, "Headers.PlayerGuid.D").value_or(0)};
        h.seller_name = member_text(*recorded, "Headers", e, "Headers.PlayerName");
        h.description = member_text(*recorded, "Headers", e, "Headers.Description");
        if (const auto* issue = repl::rpcf::as<double>(member_of(*recorded, "Headers", e, "Headers.IssueDate"))) h.issue_date = *issue;
        if (const auto* city = repl::rpcf::as<bool>(member_of(*recorded, "Headers", e, "Headers.bIsCityNodeHeader"))) h.city_node = *city;
        headers.push_back(h);
    }
    const int64_t node = number_of(*recorded, "NodeId").value_or(0);
    const auto* complete = repl::rpcf::as<bool>(repl::rpcf::value_of(*recorded->rpc, recorded->params, "bComplete"));
    const std::optional<repl::RpcParams> built = repl::market_headers_params(*recorded->rpc, node, headers, complete && *complete);
    CHECK(built.has_value(), "the page builds from the recorded storefronts");
    if (!built) return;
    const repl::Value* mine = repl::rpcf::value_of(*recorded->rpc, *built, "Headers");
    const repl::Value* theirs = repl::rpcf::value_of(*recorded->rpc, recorded->params, "Headers");
    CHECK(mine && theirs && *mine == *theirs, "the built storefronts are the recorded ones, field for field");
    CHECK(number_of(*recorded, "NodeId") == node && repl::rpcf::int_or(repl::rpcf::value_of(*recorded->rpc, *built, "NodeId"), 0) == node, "the page names the recorded node");
    const auto* built_complete = repl::rpcf::as<bool>(repl::rpcf::value_of(*recorded->rpc, *built, "bComplete"));
    CHECK(complete && built_complete && *complete == *built_complete, "the page carries the recorded last-page flag");
}

AOC_REGISTER_TEST(test_marketplace_logout_during_a_save_writes_the_kept_buffs_with_the_bags);
AOC_REGISTER_TEST(test_marketplace_logout_during_an_unclear_save_finishes_it);
AOC_REGISTER_TEST(test_marketplace_failed_read_is_tried_again);
AOC_REGISTER_TEST(test_marketplace_listing_waits_for_a_mail_claim);
AOC_REGISTER_TEST(test_marketplace_mail_claim_waits_for_a_listing);
AOC_REGISTER_TEST(test_marketplace_range_follows_the_live_position);
AOC_REGISTER_TEST(test_marketplace_relog_shows_the_listing);
AOC_REGISTER_TEST(test_marketplace_answers_are_logged);
AOC_REGISTER_TEST(test_marketplace_data_answer_is_the_recorded_one);
AOC_REGISTER_TEST(test_marketplace_headers_answer_is_the_recorded_one);
