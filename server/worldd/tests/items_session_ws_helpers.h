// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_ws_helpers.h: weaponsmithing station and peer helpers shared by tailoring and registered TUs
// ============================================================================
#pragma once

#include "items_session_fixture.h"
#include "spawns/captured_spawns.h"
#include "world/actor_registry.h"
#include "world/city_nodes.h"
#include "world/node_wire.h"
#include "protocol/repl/craft_rpc.h"
#include "protocol/repl/vendor_rpc.h"

namespace wss {
inline constexpr int64_t kSmith = 108752746862200ll;
inline constexpr int64_t kSmithT1 = 6064630515162480654ll, kSmithT2 = 6064630519397089280ll;
inline constexpr int64_t kHalcyon = 108646610851452ll;
inline constexpr int64_t kAxeRecipe = 6064634092895538328ll, kAxeItem = 6064633866903617615ll;
inline constexpr int64_t kCopper = 6064630417661755489ll, kTimber = 6064629252204724244ll, kAxeReagent = 6064634088230420900ll;
inline constexpr int64_t kGolgoraRecipe = 6064633764891354166ll, kGolgoraItem = 6064633764670301235ll;
inline constexpr int64_t kBoardOak = 6064630417661624408ll, kIngotBrass = 6064630417661755493ll, kMoldBasalt = 6064630417661165616ll;
inline constexpr const char* kT1Tax = "NodeTax.ArtisanTax.SmithyBaseTax.ServiceTax.WeaponsmithServiceTax";
}  // namespace wss

struct WsStation {
    uint64_t                     id = 0;
    uint64_t                     component = 0;
    emit::FIntrepidNetworkGUID guid;
};

struct WsPeer {
    Connection conn{ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0};
    fake::Client client{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870};
    std::unique_ptr<PlayerSession> s;
    Clock::time_point t = t0;
    uint32_t pawn_ch = 0, pc_ch = 0;
    std::string error;
    std::vector<fake::Delivered> got;

    bool join(PlayerWorld& world, const svc::Character& rec) {
        s = PlayerSession::join(conn, world, rec, identity(), world_time_at(t), error);
        if (!s) {
            std::printf("  [FAIL] the second player does not join: %s\n", error.c_str());
            ++g_fail;
            return false;
        }
        pawn_ch = s->channel_of(bs::Role::Pawn);
        pc_ch = s->channel_of(bs::Role::PlayerController);
        settle();
        return true;
    }
    void flush() {
        for (auto& pkt : conn.flush(t)) {
            const auto r = client.receive(pkt);
            for (const auto& d : r.delivered) got.push_back(d);
        }
    }
    void client_sends(std::vector<fake::Bunch> bunches) {
        for (const auto& pkt : client.packets(std::move(bunches))) {
            const std::vector<InBunch> in = conn.receive(pkt, t);
            s->take_acks(conn);
            for (const InBunch& b : in) s->on_bunch(conn, b, t);
            s->end_of_datagram(conn);
        }
    }
    void step() {
        t += milliseconds(20);
        s->tick(conn, t);
        flush();
        s->take_acks(conn);
        client_sends({});
    }
    void settle() {
        for (int quiet = 0, i = 0; quiet < 3 && i < 400; ++i) {
            const size_t before = got.size();
            step();
            quiet = (got.size() == before && s->join_pending() == 0 && s->replies_pending() == 0) ? quiet + 1 : 0;
        }
    }
    void request(const BunchWriter& b, uint32_t channel) {
        client_sends({client.actor(channel, b, true)});
        settle();
    }
    void run(int ms) {
        for (int done = 0; done < ms; done += 20) step();
    }
};

const char* ws_real_db();
svc::Character ws_character(int tier, std::vector<int64_t> taught, std::vector<svc::InventoryItem> items, const char* name = "cyb", int64_t copper = 100000);
void ws_apply_nodes(Harness& h);
repl::CraftResource wss_resource(int64_t record, int count, int rarity = 0);
WsStation ws_add_station(Harness& h, int64_t def, const char* name, const char* tax_tag, double dx, double dy);
void ws_phase_in(Harness& h);
BunchWriter ws_interact(uint64_t component);
BunchWriter ws_start_craft(const WsStation& station, int64_t recipe, std::vector<repl::CraftResource> general);
std::optional<svc::InventoryItem> ws_held(const PlayerSession& s, int64_t record);
void ws_run(Harness& h, int ms);
void ws_peer_phase_in(WsPeer& p);
std::vector<repl::ItemStorageEvent> ws_storage_events_since(const Harness& h, size_t from);
