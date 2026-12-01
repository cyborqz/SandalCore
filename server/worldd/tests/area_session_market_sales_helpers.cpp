// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_market_sales_helpers.cpp: compiled Marketplace sales,
//  logout and mail helpers for split test_worldd_area_session TUs
// ============================================================================
#include "area_session_market_sales_helpers.h"
#include "shared_world_data.h"

const svc::InventoryItem* saved_item(const std::vector<svc::InventoryItem>& bag, const std::string& guid) {
    for (const svc::InventoryItem& it : bag) {
        if (it.instance_guid == guid) return &it;
    }
    return nullptr;
}

bool list_destroy_and_log_out(MarketHarness& h, MarketSaveSink& sink, size_t attempts, std::string& guid, int64_t& purse, repl::GuidValue& seller) {
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
    const svc::InventoryItem* held = h.s->inventory().at(Bag, 1);
    CHECK(held && held->quantity == 5, "the bag holds the stack of five");
    if (!held) return false;
    guid = held->instance_guid;
    purse = h.s->wallet().copper();
    seller = character_guid(h);
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    h.client_sends({h.client.actor(h.pc_ch, sell_request(market, items::to_instance(*held), 2, kPrice), true)});
    CHECK(sink.wait_attempts(attempts, 3000), "the listing's save reached the sink");
    h.client_sends({h.client.actor(h.pc_ch, bag_event(h, repl::StorageEventType::Remove, fi::kPotion, guid, 1, 1, 0), true)});
    for (int i = 0; i < 3; ++i) h.step();
    const svc::InventoryItem* rest = h.s->inventory().at(Bag, 1);
    CHECK(rest && rest->quantity == 2, "the player destroyed one of the three units that stayed: two are left");
    h.s->finish("the client left");
    h.s.reset();
    return true;
}

void check_listing_shown_to_a_new_session(MarketHarness& h, const repl::GuidValue& seller) {
    MarketPeer peer(h, cyb_record());
    peer.play();
    const repl::GuidValue market = ::aoc::worldd::market::marketplace_guid(kNode);
    peer.request(interact(market_component(h.fx.world->registry(), h.manager)), peer.pawn_ch);
    size_t from = peer.got.size();
    peer.request(market_headers_request(market, 1843), peer.pc_ch);
    const std::vector<repl::RpcCall> header_calls = market_calls_since(peer.got, peer.pc_ch, from);
    const repl::RpcCall* headers = call_named(header_calls, "ClientReceiveMarketplaceHeaders");
    const repl::ArrayValue* fronts = headers ? array_of(*headers, "Headers") : nullptr;
    CHECK(fronts && fronts->elements.size() == 1, "the storefront of a new session shows the seller");
    from = peer.got.size();
    peer.request(data_request(market, seller, true), peer.pc_ch);
    const std::vector<repl::RpcCall> data_calls = market_calls_since(peer.got, peer.pc_ch, from);
    const repl::RpcCall* data = call_named(data_calls, "ClientReceiveMarketplaceData");
    const repl::ArrayValue* sold = data ? array_of(*data, "MarketplaceItemData") : nullptr;
    CHECK(sold && sold->elements.size() == 1, "the Sell tab of a new session shows the listing");
}

svc::SavedEffect market_kept_buff() {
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

const abilities::Catalog* market_effect_catalog() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? std::string(env) : std::string("dist/content/content.db");
    if (!std::filesystem::exists(path)) return nullptr;
    shared_world::Entry& entry = shared_world::get(path);
    return entry.data ? entry.data->ability_catalog() : nullptr;
}

bool market_same_kept_buff(const std::vector<svc::SavedEffect>& rows, const svc::SavedEffect& want) {
    return rows.size() == 1 && rows[0].effect_guid == want.effect_guid && rows[0].stacks == want.stacks && rows[0].duration_ms == want.duration_ms && rows[0].mods == want.mods &&
           std::llabs(rows[0].end_ms - want.end_ms) < 60'000;
}

bool market_session_keeps_buff(const PlayerSession& s, int64_t effect) {
    if (s.pipeline() && s.effects_restored()) {
        for (const AbilityPipeline::KeptEffect& k : s.pipeline()->kept_effects()) {
            if (k.effect == effect) return true;
        }
        return false;
    }
    for (const svc::SavedEffect& e : s.loaded_effects()) {
        if (e.effect_guid == effect) return true;
    }
    return false;
}

BunchWriter social_rpc(const Harness& h, const char* name, const repl::RpcParams& params) {
    BunchWriter out;
    const schema::ClassSchema& cls = class_named("UIntrepidSocialComponent");
    const schema::RpcSchema* rpc = cls.rpc(name);
    if (!rpc) return out;
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(cls, *rpc, params, field, {}, &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.object = h.s->bootstrap().setup().guids.social;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

BunchWriter claim_request(const Harness& h, const std::string& mail_id) {
    const schema::RpcSchema* rpc = class_named("UIntrepidSocialComponent").rpc("ServerClaimMailItem");
    const auto mail = items::guid_of(mail_id);
    repl::RpcParams params;
    if (!rpc || !mail || !put_guid(*rpc, params, "MailboxGuid", repl::GuidValue{5100u, 0u, 0u, 0u}) || !put_guid(*rpc, params, "MailGuid", *mail)) return BunchWriter();
    return social_rpc(h, "ServerClaimMailItem", params);
}

svc::Mail potion_mail(const std::string& id, const std::string& item_guid) {
    svc::Mail mail;
    mail.id = id;
    mail.sender = "Lionhold Post";
    mail.subject = "A potion";
    mail.body = "The post left this for you.";
    mail.status = 0;
    mail.issued_at_ms = 1'700'000'000'000ll;
    mail.expires_at_ms = 1'700'604'800'000ll;
    svc::MailItem attachment;
    attachment.item = make_item(Bag, 0, fi::kPotion, 0, 1);
    attachment.item.instance_guid = item_guid;
    attachment.item.created_at_ms = 1'700'000'000'000ll;
    attachment.claimed = false;
    mail.items.push_back(attachment);
    return mail;
}

bool step_session_until(MarketHarness& h, const std::function<bool()>& done, int milliseconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    for (;;) {
        h.step();
        if (done()) return true;
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

BunchWriter purchase_request(const repl::GuidValue& market, const repl::GuidValue& listing, int32_t quantity) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestMarketplaceItemPurchase");
    if (!rpc) return BunchWriter();
    repl::RpcParams params;
    const bool ok = put_guid(*rpc, params, "MarketplaceActorGuid", market) && put_guid(*rpc, params, "MarketplaceItemGuid", listing) &&
                    repl::set_rpc_param(*rpc, params, "Quantity", repl::Value::i64(quantity));
    return ok ? actor_rpc(pc, "ServerRequestMarketplaceItemPurchase", params) : BunchWriter();
}

std::optional<repl::RpcCall> call_in(const BunchWriter& w, bool server_form) {
    const auto blocks = repl::read_content_blocks(w.data(), w.bit_pos(), 0, server_form);
    if (!blocks) return std::nullopt;
    for (const auto& b : *blocks) {
        if (!b.header.is_actor || b.header.has_rep_layout) continue;
        size_t p = b.payload_pos;
        auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), w.data(), b.payload_pos + b.payload_bits, p);
        if (calls && !calls->empty()) return std::move(calls->front());
    }
    return std::nullopt;
}

bool same_bits(const BunchWriter& a, const BunchWriter& b) {
    bool same = a.bit_pos() == b.bit_pos();
    for (size_t i = 0; same && i < a.bit_pos(); ++i) same = ((a.data()[i / 8] >> (i % 8)) & 1) == ((b.data()[i / 8] >> (i % 8)) & 1);
    return same;
}

bool params_write_same_bits(const schema::RpcSchema& rpc, const repl::RpcParams& a, const repl::RpcParams& b) {
    BunchWriter x, y;
    bool failed = false;
    repl::write_rpc_params(rpc, a, x, {}, &failed);
    repl::write_rpc_params(rpc, b, y, {}, &failed);
    return !failed && same_bits(x, y);
}

BunchWriter recorded_writer(const Recorded& r) {
    const std::vector<uint8_t> bytes = recorded_bytes(r.hex);
    BunchWriter w;
    w.write_bit_range(bytes.data(), 0, r.bits);
    return w;
}

std::optional<repl::RpcCall> recorded_call(const Recorded& r, bool server_form) { return call_in(recorded_writer(r), server_form); }

BunchWriter recorded_chain(std::initializer_list<Recorded> pieces) {
    BunchWriter w;
    for (const Recorded& r : pieces) {
        const std::vector<uint8_t> bytes = recorded_bytes(r.hex);
        w.write_bit_range(bytes.data(), 0, r.bits);
    }
    return w;
}

const repl::RpcCall* purchase_answer(const std::vector<repl::RpcCall>& calls) { return call_named(calls, "ClientMarketplaceItemPurchaseResponse"); }
const repl::RpcCall* removal_answer(const std::vector<repl::RpcCall>& calls) { return call_named(calls, "ClientMarketplaceItemRemovalResponse"); }

repl::GuidValue answer_listing(const repl::RpcCall& c) {
    return {word_of(c, "MarketplaceItemGuid.A").value_or(0), word_of(c, "MarketplaceItemGuid.B").value_or(0), word_of(c, "MarketplaceItemGuid.C").value_or(0),
            word_of(c, "MarketplaceItemGuid.D").value_or(0)};
}

repl::GuidValue guid_of_hex(const std::string& hex) { return items::guid_of(hex).value_or(repl::GuidValue{}); }

void ready_to_trade(MarketHarness& h) {
    h.play();
    h.run(milliseconds(1500));
    h.open_market(h.manager);
}

bool test_mailbox_unread_state(const Harness& h, int32_t& out) {
    if (!h.s) return false;
    const repl::Subobject* social = h.s->bootstrap().player_controller().find(h.s->bootstrap().setup().guids.social);
    if (!social || !social->obj.schema) return false;
    const repl::Value* value = social->obj.state.get(*social->obj.schema, "NumUnreadMail");
    const auto* number = value ? value->get_if<int64_t>() : nullptr;
    out = number ? static_cast<int32_t>(*number) : 0;
    return true;
}

std::vector<repl::RpcCall> test_mailbox_pawn_calls_since(const Harness& h, size_t from) {
    std::vector<repl::RpcCall> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pawn_ch || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t p = b.payload_pos;
            auto calls = repl::read_rpc_fields(class_named("PlayerPawn_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (calls) {
                for (auto& c : *calls) out.push_back(std::move(c));
            }
        }
    }
    return out;
}

market::Listing stranger_listing(uint32_t n) {
    market::Listing l;
    l.node = kNode;
    l.seller = repl::GuidValue{0x51000000u + n, 7u, 11u, 13u};
    l.seller_name = "seller " + std::to_string(n);
    l.guid = repl::GuidValue{0x52000000u + n, 7u, 11u, 13u};
    l.item = make_item(Bag, 1, fi::kPotion, 5000 + n, 1);
    l.item_name = "potion";
    l.price_per_unit = kPrice;
    l.issue_date = 1000.0 + n;
    l.expiration_date = l.issue_date + kLifeSeconds;
    return l;
}

bool wait_until_true(const std::function<bool()>& ok, int milliseconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    while (!ok()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

svc::Character buyer_record() { return with_start_purse(cyb_record()); }

svc::Character second_record() {
    svc::Character c = with_start_purse(cyb_record());
    c.id = kSecondId;
    c.name = "second";
    return c;
}

int32_t cached_quantity(MarketHarness& h, const std::string& id) {
    const ::aoc::worldd::market::Listing* l = h.fx.world->market_listings()->find(guid_of_hex(id));
    return l ? l->item.quantity : -1;
}

BuyerState state_of(MarketHarness& h) { return BuyerState{h.s->inventory().items(), h.s->wallet().copper()}; }

bool tick_world_until(MarketHarness& h, const std::function<bool()>& done, int milliseconds) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    for (;;) {
        h.fx.world->tick_world(world_time_at(h.t));
        if (done()) return true;
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

std::string add_sale_mail(MarketDb& db, const std::string& owner, int64_t money) {
    market_db::MailRow m;
    m.owner = owner;
    m.mail.id = db.fresh();
    m.mail.sender = "Marketplace";
    m.mail.subject = "Item sold";
    m.mail.body = "Something sold.";
    m.mail.money = money;
    m.mail.issued_at_ms = market_db::wall_ms();
    db.mails.push_back(m);
    return m.mail.id;
}

BunchWriter claim_currency_request(const Harness& h, const std::string& mail_id) {
    const schema::RpcSchema* rpc = class_named("UIntrepidSocialComponent").rpc("ServerClaimMailCurrency");
    const auto mail = items::guid_of(mail_id);
    repl::RpcParams params;
    if (!rpc || !mail || !put_guid(*rpc, params, "MailboxGuid", repl::GuidValue{5100u, 0u, 0u, 0u}) || !put_guid(*rpc, params, "MailGuid", *mail)) return BunchWriter();
    return social_rpc(h, "ServerClaimMailCurrency", params);
}

BunchWriter claim_all_request(const Harness& h, const std::vector<std::string>& ids) {
    const schema::RpcSchema* rpc = class_named("UIntrepidSocialComponent").rpc("ServerClaimAllMail");
    repl::RpcParams params;
    if (!rpc || !put_guid(*rpc, params, "MailboxGuid", repl::GuidValue{5100u, 0u, 0u, 0u})) return BunchWriter();
    repl::ArrayValue list;
    for (const std::string& id : ids) {
        const auto guid = items::guid_of(id);
        if (!guid) return BunchWriter();
        repl::ElementState element;
        element.values[1] = repl::Value::i64(static_cast<int64_t>(guid->a));
        element.values[2] = repl::Value::i64(static_cast<int64_t>(guid->b));
        element.values[3] = repl::Value::i64(static_cast<int64_t>(guid->c));
        element.values[4] = repl::Value::i64(static_cast<int64_t>(guid->d));
        list.elements.push_back(std::move(element));
    }
    if (!repl::set_rpc_param(*rpc, params, "MailGuids", repl::Value(std::move(list)))) return BunchWriter();
    return social_rpc(h, "ServerClaimAllMail", params);
}

const svc::Mail* mail_in_cache(MarketHarness& h, const std::string& id) {
    for (const svc::Mail& m : h.s->mails()) {
        if (m.id == id) return &m;
    }
    return nullptr;
}
