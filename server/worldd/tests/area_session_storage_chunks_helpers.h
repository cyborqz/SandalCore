// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_storage_chunks_helpers.h: compiled storage-clerk test
//  harness and wire readers shared with storage_tabs and downstream storage TUs
// ============================================================================
#pragma once

#include "area_session_dialogue_helpers.h"

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace chunks_shared {

inline constexpr int64_t kClerkRoot = 6064634349883575708ll;
inline constexpr int64_t kClerkGreeting = 6064634349883575709ll;
inline constexpr int64_t kJoeva = 108646121231993ll;
inline constexpr int64_t kHalcyon = 108646610851452ll;
inline constexpr int64_t kBase = 6064631806178426880ll;
inline constexpr int64_t kLevel3Citizen = 6064631901614047232ll;
inline constexpr int64_t kLevel3 = 6064631901618372609ll;
inline constexpr int64_t kLevel4Citizen = 6064631901627613188ll;
inline constexpr int64_t kLevel4 = 6064631901632004101ll;
inline constexpr int64_t kLevel5 = 6064631901632266246ll;
inline constexpr int64_t kGold = 10'000;
inline constexpr const char* kTradeWait = "Your bags are being saved for something else. Try again in a moment.";
inline constexpr const char* kNodeWait = "Your last change to the node is still being saved. Try again in a moment.";

struct Save {
    std::vector<svc::WalletEntry>   wallet;
    std::vector<svc::WarehouseItem> warehouse;
    std::vector<svc::InventoryItem> items;
    int64_t copper() const;
    bool has_chunk(int64_t record) const;
};

struct Sink : RecordingSink {
    using RecordingSink::save_inventory;
    std::vector<Save> saves;
    std::function<svc::CommitTradeResult(const svc::CommitTradeRequest&)> on_commit;
    svc::CommitTradeResult commit_player_trade_now(const svc::CommitTradeRequest& request) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> known,
                        std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> effects) override;
};

struct Data {
    bool                              ok = false;
    std::string                       why;
    std::optional<content::ContentDb> db;
    content::WarehouseData            wh;
    std::unique_ptr<world::CityNodes> nodes;
    std::optional<dl::Book>           book;
    Data();
};

struct ClerkHarness : Harness {
    Sink     csink;
    uint64_t clerk = 0;
    int64_t  town = 0;
    static svc::Character record_in(const Data& d, int64_t town_guid, int64_t copper, std::vector<svc::InventoryItem> items = kit());
    ClerkHarness(const Data& d, int64_t town_guid, svc::Character record, const content_fixture::DbOptions& options = {});
    const Save& last_save() const { return csink.saves.back(); }
    void open_window();
};

BunchWriter summary_request(int64_t node);
BunchWriter purchase_request(int64_t record);
BunchWriter data_request(const emit::FIntrepidNetworkGUID& container);
BunchWriter move_into_chunk(Harness& h, int bag_slot, int count, const std::string& guid, int64_t record, const emit::FIntrepidNetworkGUID& chunk, int to_slot);

struct Seen {
    size_t        chain = 0;
    repl::RpcCall call;
};

std::vector<Seen> calls_of(const Harness& h, const char* cls, uint32_t channel, size_t from);
std::vector<Seen> named(const std::vector<Seen>& all, const char* name);
int64_t int_of(const repl::RpcCall& c, const char* name, int64_t fallback = INT64_MIN);
std::vector<int64_t> errors_since(const Harness& h, size_t from);
bool chain_names(const fake::Delivered& d, const emit::FIntrepidNetworkGUID& guid);
std::optional<size_t> chain_naming(const Harness& h, const emit::FIntrepidNetworkGUID& guid, uint32_t channel, size_t from);
inline bool null_guid(const emit::FIntrepidNetworkGUID& g) { return g.ObjectId == 0; }
inline warehouse::Key chunk_key(int64_t record) { return warehouse::Key{warehouse::Area::Items, 0, record}; }
std::vector<std::string> callout_texts(const Harness& h, size_t from);
bool told(const std::vector<std::string>& texts, const char* text);

class Ghost;

class HeldTrade {
public:
    explicit HeldTrade(ClerkHarness& h);
    HeldTrade(const HeldTrade&) = delete;
    HeldTrade& operator=(const HeldTrade&) = delete;
    ~HeldTrade();

    bool start(const std::string& character_id);
    void let_go();
    bool wait_settled(ClerkHarness& h, const std::string& character_id);

private:
    ClerkHarness&           h_;
    std::unique_ptr<Ghost>  one_, two_;
    std::mutex              mu_;
    std::condition_variable cv_;
    bool                    entered_ = false, released_ = false, started_ = false;
};

struct NodeSide {
    aoc::worldd::tests::FakeNodeStore store;
    std::mutex                        mu;
    std::condition_variable           cv;
    bool                              on = false, entered = false;

    void attach(ClerkHarness& h);
    void hold();
    void release();
    bool wait_entered(int limit_ms = 3000);
    int coupled_calls();
    int64_t treasury();
};

struct Open {
    NodeSide& side;
    ~Open() { side.release(); }
};

bool pump(ClerkHarness& h, const std::function<bool()>& done, int limit_ms = 3000);

}  // namespace chunks_shared

namespace chunks {

using chunks_shared::kClerkRoot;
using chunks_shared::kClerkGreeting;
using chunks_shared::kJoeva;
using chunks_shared::kHalcyon;
using chunks_shared::kBase;
using chunks_shared::kLevel3Citizen;
using chunks_shared::kLevel3;
using chunks_shared::kLevel4Citizen;
using chunks_shared::kLevel4;
using chunks_shared::kLevel5;
using chunks_shared::kGold;
using chunks_shared::kTradeWait;
using chunks_shared::kNodeWait;
using chunks_shared::Save;
using chunks_shared::Sink;
using chunks_shared::Data;
using chunks_shared::ClerkHarness;
using chunks_shared::summary_request;
using chunks_shared::purchase_request;
using chunks_shared::data_request;
using chunks_shared::move_into_chunk;
using chunks_shared::Seen;
using chunks_shared::calls_of;
using chunks_shared::named;
using chunks_shared::int_of;
using chunks_shared::errors_since;
using chunks_shared::chain_names;
using chunks_shared::chain_naming;
using chunks_shared::null_guid;
using chunks_shared::chunk_key;
using chunks_shared::callout_texts;
using chunks_shared::told;
using chunks_shared::HeldTrade;
using chunks_shared::NodeSide;
using chunks_shared::Open;
using chunks_shared::pump;

}  // namespace chunks
