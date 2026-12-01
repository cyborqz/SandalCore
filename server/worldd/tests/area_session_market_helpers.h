// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_market_helpers.h: shared Marketplace harnesses, MarketDb,
//  MarketSaveSink and RPC helpers for Marketplace and node-guard TUs
// ============================================================================
#pragma once

#include "area_session_fixture.h"
#include "bootstrap/constants.h"
#include "items/inventory.h"
#include "items/wallet.h"
#include "market/fee.h"
#include "market/market.h"
#include "market/market_tax.h"
#include "protocol/repl/market_rpc.h"
#include "protocol/repl/move_packed.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/storage_rpc.h"
#include "spawns/area_loader.h"
#include "svc/services.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <span>

namespace market_test {

inline constexpr int64_t kManagerInstance = 6064632772964253696ll;
inline constexpr int64_t kManagerComponent = 6064633962143220653ll;
inline constexpr int64_t kManagerInteraction = 6064632772967071745ll;
inline constexpr int64_t kNode = 108646121231993ll;
inline constexpr uint32_t kGuidA = 0x25765679u, kGuidB = 0x000062D0u, kGuidC = 0x4D4B5450u, kGuidD = 0x00000001u;
inline constexpr int64_t kGmGear = 6064634098852102156ll;
inline constexpr int64_t kStartPurse = 21 * 100 * 100;

}  // namespace market_test

using namespace market_test;

namespace market_sell_test {

inline constexpr int64_t kPrice = 10000;
inline constexpr double kLifeSeconds = 259200.0;
inline constexpr int64_t kMoneyTierType = 456318420933392641ll;
inline constexpr int64_t kOtherNode = kNode + 1;

}  // namespace market_sell_test

using namespace market_sell_test;

namespace market_db {

inline int64_t wall_ms() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }

inline constexpr int32_t kListed = 0, kSold = 1, kRemoved = 2, kExpiredClaimed = 4;

struct Row {
    svc::MarketListing l;
    int32_t            status = kListed;
};

struct MailRow {
    std::string owner;
    svc::Mail   mail;
    std::string listing;
    int32_t     sold = 0;
};

}  // namespace market_db

struct MarketDb : RecordingSink {
    mutable std::mutex      mu;
    std::condition_variable cv;
    std::vector<market_db::Row>     rows;
    std::map<std::string, std::vector<svc::InventoryItem>> bags;
    std::map<std::string, std::vector<svc::WalletEntry>>   purses;
    std::map<std::string, std::vector<svc::SavedEffect>>   kept_buffs;
    std::vector<market_db::MailRow> mails;
    std::map<int64_t, float>   rates;
    std::map<int64_t, int64_t> collected;
    std::map<std::string, std::string> purchases;
    std::map<std::pair<int64_t, std::string>, std::string> storefronts;
    std::map<int64_t, int64_t> header_raises;
    std::map<std::string, std::string> names;
    uint64_t                   next_id = 1;

    bool hold_buy = false, hold_remove = false, hold_expire = false, hold_claim = false, hold_storefront = false;
    int  fail_storefront_before = 0;
    int  lose_storefront_answers = 0;
    int  lose_buy_answers = 0;
    bool lose_all_answers = false;
    int  fail_buy_before = 0;
    int  lose_remove_answers = 0;
    int  fail_expire_before = 0;
    bool started = false;

    int buy_calls = 0, remove_calls = 0, expire_calls = 0, claim_calls = 0, listing_saves = 0, storefront_calls = 0;
    std::vector<svc::StorefrontRequest> storefront_requests;
    int claim_money_asks = 0, claim_changed_refusals = 0;
    std::vector<svc::BuyRequest>    buys;
    std::vector<svc::RemoveRequest> removes;
    std::vector<std::string>        expired_ids;

    MarketDb();
    ~MarketDb() override;

    std::chrono::milliseconds retry_delay() const override;
    bool character_busy(const std::string&) const override;

    std::string fresh();
    std::string seed_listing(const std::string& seller, const std::string& seller_name, int64_t node, int64_t record, int32_t quantity, int64_t price, int64_t expires_in_ms = 72ll * 3600 * 1000,
                             int64_t issued_ago_ms = 1000, int32_t quality = 1);
    market_db::Row* find_row(const std::string& id);
    int32_t status_of(const std::string& id);
    int32_t quantity_of(const std::string& id);
    int64_t copper_of(const std::string& id);
    int64_t collected_of(int64_t node);
    int64_t units_of(const std::string& id, int64_t record);
    std::vector<svc::Mail> sale_mails(const std::string& owner);
    std::vector<svc::Mail> mails_of(const std::string& owner);
    svc::Character stored_character(svc::Character base);
    void store_character(const svc::Character& c);
    std::vector<svc::SavedEffect> buffs_of(const std::string& id);
    bool wait_started(int milliseconds);
    void release_all();
    void reset_started();

    svc::MarketListingsResult list_market_listings() override;
    std::string storefront_of(int64_t node, const std::string& seller);
    int64_t raises_of(int64_t node);
    svc::StorefrontResult set_storefront_now(const svc::StorefrontRequest& r) override;
    svc::MarketSaveResult save_inventory_and_listing_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                                                         std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>,
                                                         const svc::MarketListing& listing) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                        std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                        std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> effects) override;
    svc::BuyResult buy_listing_now(const svc::BuyRequest& r) override;
    svc::RemoveResult remove_listing_now(const svc::RemoveRequest& r) override;
    svc::ExpireResult expire_listing_now(const std::string& id, const std::string& name) override;
    svc::MailsResult load_mails(const std::string& id) override;
    svc::MailSaveResult save_mail(const std::string& id, const svc::Mail& mail) override;
    svc::MailClaimResult claim_mail(const std::string& id, const std::vector<svc::MailClaim>& claims, const std::vector<svc::MoneyClaim>& money_mails, std::vector<svc::InventoryItem> items,
                                    std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>) override;
};

svc::Character with_start_purse(svc::Character c);
uint64_t market_component(const world::ActorRegistry& registry, uint64_t actor);
uint64_t add_market_manager(Fixture& fx, double x, double y, const char* name, int64_t node = kNode);

struct MarketHarness : Harness {
    uint64_t manager = 0, edge = 0, far = 0, unseen = 0, vendor = 0;
    explicit MarketHarness(svc::Character r = cyb_record());
    MarketHarness(svc::Character r, PositionSink* market);
    MarketHarness(svc::Character r, PositionSink* market, const content_fixture::DbOptions& options);
    ~MarketHarness() override;
    void populate();
    void talk_to(uint64_t actor);
    void open_market(uint64_t actor);
};

struct MarketPeer {
    MarketHarness&                 host;
    Connection                     conn;
    fake::Client                   client;
    std::unique_ptr<PlayerSession> s;
    std::vector<fake::Delivered>   got;
    uint32_t                       pawn_ch = 0, pc_ch = 0;
    std::string                    error;
    explicit MarketPeer(MarketHarness& h, svc::Character r);
    ~MarketPeer();
    void step();
    void client_sends(std::vector<fake::Bunch> bunches);
    void settle();
    void play();
    void request(const BunchWriter& rpc, uint32_t channel);
};

struct MarketSaveSink : RecordingSink {
    mutable std::mutex      mu;
    std::condition_variable cv;
    bool                    hold = false;
    size_t                  hold_attempt = 0;
    bool                    started = false;
    svc::CallStatus         answer = svc::CallStatus::Ok;
    std::string             reason;
    std::deque<svc::CallStatus> answers;
    svc::MarketListingsResult saved_listings{svc::CallStatus::Ok, std::string(), {}};
    std::deque<svc::MarketListingsResult> reads;
    std::atomic<int>        read_calls{0};
    std::vector<svc::MarketListing> market_saves;
    std::vector<std::vector<svc::InventoryItem>> save_bags;
    std::vector<std::vector<svc::WalletEntry>> save_wallets;
    std::vector<std::string> order;
    std::vector<std::vector<svc::WalletEntry>> bag_wallets;
    std::vector<std::vector<svc::SavedEffect>> bag_effects;
    std::vector<svc::Mail>  mails;
    bool                    hold_claim = false;
    bool                    claim_started = false;
    std::atomic<int>        claim_saves{0};
    std::optional<std::vector<svc::InventoryItem>> stored;
    bool                    hold_bags = false;
    std::atomic<bool>       bags_busy{false};
    std::function<void()>   on_bag_write;
    int                     retry_ms = 1;
    std::string             stuck_character;
    std::atomic<int>        stuck_tries{0};

    MarketSaveSink();
    ~MarketSaveSink() override;

    bool character_busy(const std::string&) const override;
    void release_bags();
    std::vector<svc::InventoryItem> stored_bags(const std::vector<svc::InventoryItem>& fallback) const;
    std::chrono::milliseconds retry_delay() const override;
    svc::MarketListingsResult list_market_listings() override;
    svc::MarketSaveResult save_inventory_and_listing_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                                                         std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>,
                                                         const svc::MarketListing& listing) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                        std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse) override;
    void save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                        std::vector<int64_t> known, std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> effects) override;
    svc::MailsResult load_mails(const std::string&) override;
    svc::MailSaveResult save_mail(const std::string&, const svc::Mail&) override;
    svc::MailClaimResult claim_mail_items(const std::string& id, const std::vector<svc::MailClaim>& claims, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry>,
                                          std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>) override;
    bool wait_started(int milliseconds);
    bool wait_attempts(size_t n, int milliseconds);
    bool wait_claim_started(int milliseconds);
    void release();
    void release_claim();
    void reset_started();
};

std::vector<repl::RpcCall> market_calls_since(const std::vector<fake::Delivered>& got, uint32_t pc_ch, size_t from);
BunchWriter market_data_request(const repl::GuidValue& market, const repl::GuidValue& seller, bool with_seller);
BunchWriter market_headers_request(const repl::GuidValue& market, uint64_t version);
bool put_guid(const schema::RpcSchema& rpc, repl::RpcParams& params, const char* prefix, const repl::GuidValue& g);
repl::GuidValue character_guid(const Harness& h);
BunchWriter sell_request(const repl::GuidValue& market, const repl::ItemInstance& item, int32_t quantity, int64_t copper);
BunchWriter data_request(const repl::GuidValue& market, const repl::GuidValue& seller, bool with_seller);
const repl::RpcCall* call_named(const std::vector<repl::RpcCall>& calls, const char* name);
std::optional<int64_t> number_of(const repl::RpcCall& c, const char* path);
std::optional<uint32_t> word_of(const repl::RpcCall& c, const char* path);
std::optional<uint64_t> enum_of(const repl::RpcCall& c, const char* path);
std::optional<double> double_of(const repl::RpcCall& c, const char* path);
std::string text_of(const repl::RpcCall& c, const char* path);
const repl::CurrencyContainer* price_of(const repl::RpcCall& c, const char* path);
const repl::ArrayValue* array_of(const repl::RpcCall& c, const char* path);
const repl::Value* member_of(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path);
std::optional<int64_t> member_number(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path);
std::optional<uint32_t> member_word(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path);
std::optional<uint64_t> member_enum(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path);
std::string member_text(const repl::RpcCall& c, const char* array, const repl::ElementState& e, const char* path);
std::vector<uint8_t> recorded_bytes(const char* hex);
const repl::RpcCall* registration_answer(const std::vector<repl::RpcCall>& calls);
const repl::RpcCall* currency_callout(const std::vector<repl::RpcCall>& calls);
repl::GuidValue listing_guid(const repl::RpcCall& c);
BunchWriter removal_request(const repl::GuidValue& market, const repl::GuidValue& listing);
void check_listing(const repl::RpcCall& c, const repl::GuidValue& seller, const std::string& seller_name, int64_t record, int32_t quantity, int64_t copper);
bool check_remove(const std::vector<repl::RpcCall>& calls, const repl::ItemInstance& stack, int32_t slot, int32_t count);
BunchWriter bag_event(const Harness& h, repl::StorageEventType type, int64_t record, const std::string& guid, int from, int count, int to);
int64_t potion_units(const items::Inventory& inventory);
size_t items_with_guid(const items::Inventory& inventory, const std::string& guid);
bool step_world_until(Harness& h, const std::function<bool()>& done, int milliseconds);
const svc::InventoryItem* saved_item(const std::vector<svc::InventoryItem>& bag, const std::string& guid);
bool list_destroy_and_log_out(MarketHarness& h, MarketSaveSink& sink, size_t attempts, std::string& guid, int64_t& purse, repl::GuidValue& seller);
void check_listing_shown_to_a_new_session(MarketHarness& h, const repl::GuidValue& seller);
svc::SavedEffect market_kept_buff();
const abilities::Catalog* market_effect_catalog();
bool market_same_kept_buff(const std::vector<svc::SavedEffect>& rows, const svc::SavedEffect& want);
bool market_session_keeps_buff(const PlayerSession& s, int64_t effect);
BunchWriter social_rpc(const Harness& h, const char* name, const repl::RpcParams& params);
BunchWriter claim_request(const Harness& h, const std::string& mail_id);
svc::Mail potion_mail(const std::string& id, const std::string& item_guid);
bool test_mailbox_unread_state(const Harness& h, int32_t& out);
std::vector<repl::RpcCall> test_mailbox_pawn_calls_since(const Harness& h, size_t from);
