// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/grpc_services.h
//
//  GatewayApi, CharacterApi and MeshApi over gRPC.  Every call carries the
//  service token and a deadline; gRPC status codes map to CallStatus.
//  Thread-safe: each call uses its own ClientContext.
// ============================================================================
#pragma once

#include "svc/node_state.h"
#include "svc/node_vassal_tax.h"
#include "svc/services.h"
#include <chrono>
#include <memory>
#include <string>

namespace grpc { class ClientContext; class Status; }

namespace aoc { namespace worldd { namespace svc {

/// Maps a gRPC status to how worldd treats it.  Unauthenticated means the
/// service token is wrong: a setup error, reported as Failed.
CallStatus map_grpc_status(const grpc::Status& s);

class GrpcServices : public GatewayApi, public CharacterApi, public MeshApi, public NodeStateApi, public VassalTaxApi {
public:
    struct Addresses {
        std::string gateway;    // gateway's internal gRPC, e.g. 127.0.0.1:50054
        std::string character;  // e.g. 127.0.0.1:50052
        std::string mesh;       // e.g. 127.0.0.1:50053
    };

    /// `timeout` is every call's deadline but save_position's, which has its own (shorter: the saver's worker thread is
    /// waited for when worldd stops, so a hung character service may hold it for one deadline).
    GrpcServices(const Addresses& addresses, std::string token,
                 std::chrono::milliseconds timeout = std::chrono::seconds(5),
                 std::chrono::milliseconds save_timeout = std::chrono::seconds(2));
    ~GrpcServices() override;
// C-O-A captures, Cyb code

    RedeemResult redeem_ticket(const std::string& ticket, const std::string& character_id,
                               uint32_t server_id) override;
    CharacterResult get_character(const std::string& id) override;
    CharacterResult get_character_by_name(const std::string& name) override;
    CallStatus save_position(const std::string& id, const Position& position) override;
    CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items) override;
    CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet) override;
    CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs) override;
    CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                              const std::vector<int64_t>& known_recipes) override;
    CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                              const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) override;
    CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                              const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse, const std::vector<SavedEffect>& effects) override;
    CallStatus save_progress(const std::string& id, const Progress& progress) override;
    /// Social, step 9: SaveGuild / SaveGuildCooldown (migration 0026).
    CallStatus save_guild(const Guild& guild) override;
    CallStatus save_guild_cooldown(const std::string& character_id, int64_t until_ms) override;
    /// Mail (migration 0027): GetMails, SaveMail and CreateMail.
    MailsResult load_mails(const std::string& character_id) override;
    MailSaveResult save_mail(const std::string& character_id, const Mail& mail) override;
    MailResult create_mail(const std::string& character_id, const NewMail& mail) override;
    MailClaimResult claim_mail_items(const std::string& character_id, const std::vector<MailClaim>& claims, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet,
                                     const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) override;
    /// Marketplace (migration 0030): SaveInventoryAndListing and ListMarketListings.
    MarketSaveResult save_inventory_and_listing(const std::string& character_id, const std::vector<InventoryItem>& items,
                                                const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                                const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse,
                                                const MarketListing& listing) override;
    /// Node citizenship: SaveInventoryAndCitizenship, the bags and the account's citizenship in one transaction.
    CitizenshipSaveResult save_inventory_and_citizenship(const std::string& character_id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet,
                                                         const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes,
                                                         const std::vector<WarehouseItem>& warehouse, const Citizenship& citizenship) override;
    /// Quests: SaveInventoryAndQuests, the bags, the experience and the quest log in one transaction.
    QuestSaveResult save_inventory_and_quests(const std::string& character_id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet,
                                              const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse,
                                              const QuestXp* xp, const SavedQuestLog& log, const QuestSaveExtra* extra) override;
    MarketListingsResult list_market_listings() override;
    BuyResult buy_listing(const BuyRequest& request) override;
    RemoveResult remove_listing(const RemoveRequest& request) override;
    ExpireResult expire_listing(const std::string& listing_id, const std::string& item_name) override;
    /// Marketplace storefront descriptions (migration 0034): SetStorefrontDescription.
    StorefrontResult set_storefront(const StorefrontRequest& request) override;
    MailClaimResult claim_mail(const std::string& character_id, const std::vector<MailClaim>& claims, const std::vector<MoneyClaim>& money_mails,
                               const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                               const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) override;
    CommitTradeResult commit_player_trade(const CommitTradeRequest& request) override;
    DropWorldCrateResult drop_world_crate(const DropWorldCrateRequest& request) override;
    PickupWorldCrateResult pickup_world_crate(const PickupWorldCrateRequest& request) override;
    ListWorldCratesResult list_world_crates(int64_t now_ms) override;
    ExpireWorldCratesResult expire_world_crates(int64_t now_ms) override;
    FetchPersonalCrateResult  fetch_personal_crate(const std::string& crate_guid) override;
    PackPersonalCrateResult   pack_personal_crate(const PackPersonalCrateRequest& request) override;
    UnpackPersonalCrateResult unpack_personal_crate(const UnpackPersonalCrateRequest& request) override;
    CrackWorldCrateResult     crack_world_crate(const CrackWorldCrateRequest& request) override;
    /// Crates (migration 0044): GetCommodityTurnIns and RecordCommodityTurnIn.
    CommodityTurnInsResult get_commodity_turnins(int32_t window_days = 7, int64_t node_guid = 0) override;
    RecordCommodityTurnInResult record_commodity_turnin(int64_t node_guid, int64_t item_record_id, int32_t delta = 1, int64_t recorded_at_ms = 0, int32_t window_days = 7) override;
    DeclareGuildWarResult       declare_guild_war(const DeclareGuildWarRequest& request) override;
    UpdateGuildWarStateResult   update_guild_war_state(const UpdateGuildWarStateRequest& request) override;
    FlushGuildWarStatsResult    flush_guild_war_stats(const FlushGuildWarStatsRequest& request) override;
    FinishGuildWarResult        finish_guild_war(const FinishGuildWarRequest& request) override;
    ListGuildWarsResult         list_guild_wars(int64_t now_ms, int64_t charge_recovery_ms = 86400000ll,
                                                const std::string& guild_id = {}, bool include_history = false) override;
    ListGuildWarHistoryResult   list_guild_war_history(const ListGuildWarHistoryRequest& request) override;
    GetGuildWarPlayerStatsResult get_guild_war_player_stats(const std::string& war_guid, const std::string& character_id) override;
    ListGuildOrgWarStatsResult  list_guild_org_war_stats(int32_t war_type = 1, int32_t limit = 200) override;
    RemoveGuildWarChargesResult remove_guild_war_charges(const RemoveGuildWarChargesRequest& request) override;
    /// The node state service (aoc.nodestate.v1, served by the character process; migrations 0035 to 0037): the nodes' state in Postgres.  Each call blocks; a save and a treasury
    /// change carry the save deadline, the others the ordinary one.
    NodeLoadResult load_nodes() override;
    NodeVersionsResult list_node_versions() override;
    NodeSaveResult save_node(int64_t node, int64_t expected_version, uint32_t parts, const NodeState& state) override;
    NodeTreasuryResult add_treasury(int64_t node, int64_t delta) override;
    NodeImportResult import_nodes(const std::vector<NodeState>& nodes) override;
    NodeCoupledResult save_inventory_and_node(const NodeCoupledRequest& request) override;
    /// The vassal tax (migration 0046): RunVassalTaxes, one transaction for every vassal that is due; the save deadline.
    VassalTaxResult run_vassal_taxes(const VassalTaxRequest& request) override;
    RegisterResult register_server(const std::string& address,
                                   const std::vector<std::string>& regions) override;
    CallStatus heartbeat(uint32_t server_id) override;

private:
    struct Stubs;
    CallStatus save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, bool with_wallet, const std::vector<ProcessingJob>* jobs = nullptr,
                              const std::vector<int64_t>* known_recipes = nullptr, const std::vector<WarehouseItem>* warehouse = nullptr, const std::vector<SavedEffect>* effects = nullptr);
    void prepare(grpc::ClientContext& ctx, std::chrono::milliseconds timeout) const;
    void prepare(grpc::ClientContext& ctx) const { prepare(ctx, timeout_); }

    std::unique_ptr<Stubs> stubs_;
    std::string token_;
    std::chrono::milliseconds timeout_;
    std::chrono::milliseconds save_timeout_;
};

}}} // namespace aoc::worldd::svc
