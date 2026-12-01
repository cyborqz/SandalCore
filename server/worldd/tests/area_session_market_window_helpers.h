// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_market_window_helpers.h: window helpers shared by
//  market-sales and downstream Marketplace TUs
// ============================================================================
#pragma once

#include "area_session_market_helpers.h"

#include <future>

bool step_session_until(MarketHarness& h, const std::function<bool()>& done, int milliseconds);
market::Listing stranger_listing(uint32_t n);
bool wait_until_true(const std::function<bool()>& ok, int milliseconds);

struct MarketLoginGateway : svc::GatewayApi {
    std::mutex                 mu;
    std::map<std::string, int> redeems;
    svc::RedeemResult redeem_ticket(const std::string& ticket, const std::string& character_id, uint32_t) override {
        {
            std::lock_guard<std::mutex> lock(mu);
            ++redeems[ticket];
        }
        svc::RedeemResult result;
        result.status = svc::CallStatus::Ok;
        result.account_id = 3;
        result.character_id = character_id;
        return result;
    }
    int redeemed(const std::string& ticket) {
        std::lock_guard<std::mutex> lock(mu);
        const auto it = redeems.find(ticket);
        return it == redeems.end() ? 0 : it->second;
    }
};

struct MarketLoginCharacters : svc::CharacterApi {
    MarketSaveSink&            sink;
    svc::Character             record;
    std::string                stored_for;
    std::mutex                 mu;
    std::map<std::string, int> reads;
    MarketLoginCharacters(MarketSaveSink& s, svc::Character base, std::string who) : sink(s), record(std::move(base)), stored_for(std::move(who)) {}
    svc::CharacterResult get_character(const std::string& id) override {
        {
            std::lock_guard<std::mutex> lock(mu);
            ++reads[id];
        }
        svc::CharacterResult result;
        result.status = svc::CallStatus::Ok;
        result.character = record;
        result.character.id = id;
        result.character.account_id = 3;
        if (id == stored_for) result.character.items = sink.stored_bags(record.items);
        return result;
    }
    svc::CallStatus save_position(const std::string&, const svc::Position&) override { return svc::CallStatus::Ok; }
    int loaded(const std::string& id) {
        std::lock_guard<std::mutex> lock(mu);
        const auto it = reads.find(id);
        return it == reads.end() ? 0 : it->second;
    }
};

inline void set_world_barrier(LoginService& service, PlayerWorld& world, std::chrono::milliseconds bound) {
    LoginService::Barrier barrier;
    PlayerWorld* w = &world;
    barrier.redeemed = [w](uint64_t session, const std::string& who) { w->login_began(who, session); };
    barrier.writes_pending = [w](const std::string& who) { return w->character_writes_pending(who); };
    barrier.bound = bound;
    barrier.poll = std::chrono::milliseconds(2);
    service.set_barrier(std::move(barrier));
}

struct MarketLogin {
    static constexpr const char* kTicket = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    MarketLoginGateway       gateway;
    MarketLoginCharacters    characters;
    LoginService             service;
    std::string              id;
    uint64_t                 session;
    std::future<LoginResult> result;
    MarketLogin(PlayerWorld& world, MarketSaveSink& sink, svc::Character record, uint64_t session_id, std::chrono::milliseconds bound = std::chrono::seconds(10))
        : characters(sink, record, record.id), service(gateway, characters), id(record.id), session(session_id) {
        set_world_barrier(service, world, bound);
    }
    void start() {
        result = std::async(std::launch::async, [this] { return service.login(LoginRequest{id, kTicket}, 7, session); });
    }
    bool done(std::chrono::milliseconds wait) { return result.wait_for(wait) == std::future_status::ready; }
};
