// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_services.cpp: svc/grpc_services against in-process gRPC fakes
//  of the gateway, character and mesh services.
// ============================================================================
#include "svc/grpc_services.h"
#include "svc/service_token.h"
#include "aoc/character/v1/character.grpc.pb.h"
#include "aoc/gateway/v1/gateway.grpc.pb.h"
#include "aoc/mesh/v1/mesh.grpc.pb.h"
#include "aoc/nodestate/v1/nodestate.grpc.pb.h"
#include <grpcpp/grpcpp.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <thread>
#include <utility>

using namespace aoc::worldd;
namespace gatewayv1 = aoc::gateway::v1;
namespace characterv1 = aoc::character::v1;
namespace meshv1 = aoc::mesh::v1;
namespace nodestatev1 = aoc::nodestate::v1;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)

static const std::string kToken(64, 'a');

static std::string auth_of(grpc::ServerContext* ctx) {
    const auto& md = ctx->client_metadata();
    auto it = md.find(svc::kAuthorizationMetadata);
    return it == md.end() ? "" : std::string(it->second.data(), it->second.size());
}

struct Gateway final : gatewayv1::GatewayService::Service {
    grpc::StatusCode code = grpc::StatusCode::OK;
    std::string auth, ticket, character;
    uint32_t server = 0;
    std::chrono::system_clock::time_point deadline;
    grpc::Status RedeemTicket(grpc::ServerContext* ctx, const gatewayv1::RedeemTicketRequest* req,
                              gatewayv1::RedeemTicketResponse* resp) override {
        auth = auth_of(ctx);
        deadline = ctx->deadline();
        ticket = req->ticket();
        character = req->character_id();
        server = req->server_id();
        if (code != grpc::StatusCode::OK) return grpc::Status(code, "no");
        resp->set_account_id(3);
        resp->set_character_id(req->character_id());
        return grpc::Status::OK;
    }
};

struct SavedState {
    std::string id;
    bool has_position = false;
    double x = 0, y = 0, z = 0;
    float yaw = 0;
    std::string last_region;
    int32_t level = 0;
    int calls = 0;
};
// C.O.A with C Y B

/// Mail (migration 0027): a mail as the character service sends it, written from worldd's form.
static void set_proto_mail(characterv1::Mail* out, const svc::Mail& m) {
    out->set_id(m.id);
    out->set_sender(m.sender);
    out->set_subject(m.subject);
    out->set_body(m.body);
    out->set_status(m.status);
    out->set_issued_at_ms(m.issued_at_ms);
    out->set_expires_at_ms(m.expires_at_ms);
    for (const svc::MailItem& it : m.items) {
        auto* p = out->add_items();
        p->set_item_record_id(it.item.item_record_id);
        p->set_instance_guid(it.item.instance_guid);
        p->set_quantity(it.item.quantity);
        p->set_quality(it.item.quality);
        p->set_durability(it.item.durability);
        p->set_created_at_ms(it.item.created_at_ms);
        if (it.item.persisted_health) p->set_persisted_health(*it.item.persisted_health);
        if (it.item.persisted_mana) p->set_persisted_mana(*it.item.persisted_mana);
        p->set_lock_expiration(it.item.lock_expiration);
        p->set_claimed(it.claimed);
    }
}

/// Mail (migration 0027): the service's mail as worldd reads it; an attachment's container and slot are the placeholders until a claim moves it into the bags.
static svc::Mail mail_from_proto(const characterv1::Mail& m) {
    svc::Mail out;
    out.id = m.id();
    out.sender = m.sender();
    out.subject = m.subject();
    out.body = m.body();
    out.status = m.status();
    out.issued_at_ms = m.issued_at_ms();
    out.expires_at_ms = m.expires_at_ms();
    for (const auto& i : m.items()) {
        svc::MailItem it;
        it.item.container = svc::ItemContainer::Backpack;
        it.item.slot = 0;
        it.item.item_record_id = i.item_record_id();
        it.item.instance_guid = i.instance_guid();
        it.item.quantity = i.quantity();
        it.item.quality = i.quality();
        it.item.durability = i.durability();
        it.item.created_at_ms = i.created_at_ms();
        if (i.has_persisted_health()) it.item.persisted_health = i.persisted_health();
        if (i.has_persisted_mana()) it.item.persisted_mana = i.persisted_mana();
        it.item.lock_expiration = i.lock_expiration();
        it.claimed = i.claimed();
        out.items.push_back(std::move(it));
    }
    return out;
}

/// Mail (migration 0027): the create request as worldd reads it.
static svc::NewMail new_mail_from_proto(const characterv1::CreateMailRequest& r) {
    svc::NewMail out;
    out.sender = r.sender();
    out.subject = r.subject();
    out.body = r.body();
    out.expires_in_ms = r.expires_in_ms();
    for (const auto& i : r.items()) {
        svc::MailItem it;
        it.item.container = svc::ItemContainer::Backpack;
        it.item.slot = 0;
        it.item.item_record_id = i.item_record_id();
        it.item.instance_guid = i.instance_guid();
        it.item.quantity = i.quantity();
        it.item.quality = i.quality();
        it.item.durability = i.durability();
        it.item.created_at_ms = i.created_at_ms();
        if (i.has_persisted_health()) it.item.persisted_health = i.persisted_health();
        if (i.has_persisted_mana()) it.item.persisted_mana = i.persisted_mana();
        it.item.lock_expiration = i.lock_expiration();
        it.claimed = i.claimed();
        out.items.push_back(std::move(it));
    }
    return out;
}

struct Characters final : characterv1::CharacterService::Service {
    grpc::StatusCode code = grpc::StatusCode::OK;
    grpc::StatusCode save_code = grpc::StatusCode::OK;
    // Gathering stage 2: SaveProgress's professions as the service received them, and what GetCharacter answers with
    struct Prof {
        int64_t guid = 0;
        int32_t tier = 0, level = 0;
        int64_t xp = 0;
    };
    std::vector<Prof> got_professions, reply_professions;
    // Social step 6: SaveProgress's ignored names as the service received them, and what GetCharacter answers with
    bool got_replace_ignored = false;
    std::vector<std::string> got_ignored_characters, got_ignored_guilds, reply_ignored_characters, reply_ignored_guilds;
    // Social step 7: SaveProgress's friends and pending requests as the service received them, and what GetCharacter answers with
    bool got_replace_friends = false, got_replace_friend_requests = false;
    std::vector<svc::Friend> got_friends, reply_friends;
    std::vector<svc::FriendRequest> got_friend_requests, reply_friend_requests;
    int progress_calls = 0;
    int32_t got_level = 0;
    std::chrono::milliseconds save_delay{0};   // a service that hangs on SaveCharacterState
    bool with_position = true;
    std::string auth;
    SavedState saved;
    // Social step 7: GetCharacterByName's answer and what the call carried
    grpc::StatusCode name_code = grpc::StatusCode::OK;
    std::string got_name;
    int name_calls = 0;
    // Mail (migration 0027): the answers of GetMails, SaveMail and CreateMail, and what each call carried
    grpc::StatusCode mails_code = grpc::StatusCode::OK, save_mail_code = grpc::StatusCode::OK, create_mail_code = grpc::StatusCode::OK;
    std::string mails_reason = "no mails", save_mail_reason = "the mail save is stale", create_mail_reason = "the mail is refused";
    std::vector<svc::Mail> reply_mails;
    svc::Mail reply_created, got_mail;
    svc::NewMail got_new_mail;
    std::string got_mails_character, got_save_mail_character, got_create_mail_character;
    int32_t reply_unread_mail_count = 0;
    int mails_calls = 0, save_mail_calls = 0, create_mail_calls = 0;
    // the claim (ClaimMailItems): what the call carried and what the service answers
    grpc::StatusCode claim_code = grpc::StatusCode::OK;
    std::string claim_reason = "the claim is refused";
    characterv1::ClaimMailItemsRequest got_claim;
    int32_t reply_claimed = 0;
    bool reply_replayed = false;
    int claim_calls = 0;
    // Buffs that stay through a logout (migration 0038): the SaveInventory call as the service received it, its answer, and the kept effects GetCharacter answers with
    grpc::StatusCode inventory_code = grpc::StatusCode::OK;
    characterv1::SaveInventoryRequest got_inventory;
    int inventory_calls = 0;
    std::vector<svc::SavedEffect> reply_effects;
    // the bought containers GetCharacter answers with (storage clerks: migration 0040, and the job of a tab: 0041)
    std::vector<svc::WarehouseContainer> reply_containers;
    std::vector<svc::WarehouseFreeTabJob> reply_free_jobs;
    grpc::StatusCode crate_code = grpc::StatusCode::OK;
    bool crate_drop_replayed = false;
    characterv1::WorldCratePickupOutcome crate_pickup_outcome = characterv1::WORLD_CRATE_PICKUP_OUTCOME_OK;
    characterv1::WorldCrate got_drop_crate;
    std::string got_drop_char, got_pickup_char, got_pickup_guid;
    int64_t got_pickup_now_ms = 0, got_list_now_ms = 0, got_expire_now_ms = 0;
    size_t got_drop_items = 0, got_pickup_items = 0;
    bool got_drop_replace_effects = false;
    std::vector<characterv1::WorldCrate> reply_world_crates;
    std::vector<std::string> reply_expired_crates;

    grpc::Status DropWorldCrate(grpc::ServerContext* ctx, const characterv1::DropWorldCrateRequest* req,
                                characterv1::DropWorldCrateResponse* resp) override {
        auth = auth_of(ctx);
        got_drop_char = req->character_id();
        got_drop_crate = req->crate();
        got_drop_items = static_cast<size_t>(req->inventory().items_size());
        got_drop_replace_effects = req->inventory().replace_effects();
        if (crate_code != grpc::StatusCode::OK) return grpc::Status(crate_code, "crate drop failed");
        resp->set_replayed(crate_drop_replayed);
        return grpc::Status::OK;
    }
    grpc::Status PickupWorldCrate(grpc::ServerContext* ctx, const characterv1::PickupWorldCrateRequest* req,
                                  characterv1::PickupWorldCrateResponse* resp) override {
        auth = auth_of(ctx);
        got_pickup_char = req->character_id();
        got_pickup_guid = req->crate_guid();
        got_pickup_now_ms = req->now_ms();
        got_pickup_items = static_cast<size_t>(req->inventory().items_size());
        if (crate_code != grpc::StatusCode::OK) return grpc::Status(crate_code, "crate pickup failed");
        resp->set_outcome(crate_pickup_outcome);
        if (crate_pickup_outcome == characterv1::WORLD_CRATE_PICKUP_OUTCOME_OK) {
            *resp->mutable_crate() = got_drop_crate;
        }
        return grpc::Status::OK;
    }
    grpc::Status ListWorldCrates(grpc::ServerContext* ctx, const characterv1::ListWorldCratesRequest* req,
                                 characterv1::ListWorldCratesResponse* resp) override {
        auth = auth_of(ctx);
        got_list_now_ms = req->now_ms();
        if (crate_code != grpc::StatusCode::OK) return grpc::Status(crate_code, "crate list failed");
        for (const auto& c : reply_world_crates) *resp->add_crates() = c;
        return grpc::Status::OK;
    }
    grpc::Status ExpireWorldCrates(grpc::ServerContext* ctx, const characterv1::ExpireWorldCratesRequest* req,
                                   characterv1::ExpireWorldCratesResponse* resp) override {
        auth = auth_of(ctx);
        got_expire_now_ms = req->now_ms();
        if (crate_code != grpc::StatusCode::OK) return grpc::Status(crate_code, "crate expire failed");
        for (const auto& g : reply_expired_crates) resp->add_expired_crate_guids(g);
        return grpc::Status::OK;
    }
    grpc::Status SaveInventory(grpc::ServerContext* ctx, const characterv1::SaveInventoryRequest* req, characterv1::SaveInventoryResponse*) override {
        auth = auth_of(ctx);
        ++inventory_calls;
        got_inventory = *req;
        if (inventory_code != grpc::StatusCode::OK) return grpc::Status(inventory_code, "the bags are refused");
        return grpc::Status::OK;
    }
    // Marketplace (migration 0030): the answer of SaveInventoryAndListing, and what the call carried
    grpc::StatusCode market_code = grpc::StatusCode::OK;
    std::string got_market_character, got_market_listing;
    size_t got_market_items = 0;
    int market_calls = 0;
    grpc::Status SaveInventoryAndListing(grpc::ServerContext* ctx, const characterv1::SaveInventoryAndListingRequest* req,
                                         characterv1::SaveInventoryAndListingResponse*) override {
        auth = auth_of(ctx);
        ++market_calls;
        got_market_character = req->character_id();
        got_market_listing = req->listing().id();
        got_market_items = static_cast<size_t>(req->items_size());
        if (market_code != grpc::StatusCode::OK) return grpc::Status(market_code, "the listing's answer");
        return grpc::Status::OK;
    }
    // Node citizenship: the answer of SaveInventoryAndCitizenship, and what the call carried
    grpc::StatusCode citizenship_code = grpc::StatusCode::OK;
    characterv1::SaveInventoryAndCitizenshipRequest got_citizenship_save;
    int citizenship_calls = 0;
    grpc::Status SaveInventoryAndCitizenship(grpc::ServerContext* ctx, const characterv1::SaveInventoryAndCitizenshipRequest* req,
                                             characterv1::SaveInventoryAndCitizenshipResponse*) override {
        auth = auth_of(ctx);
        ++citizenship_calls;
        got_citizenship_save = *req;
        if (citizenship_code != grpc::StatusCode::OK) return grpc::Status(citizenship_code, "the citizenship's answer");
        return grpc::Status::OK;
    }
    // Node actions that also hold the bags (step 4): the answer of SaveInventoryAndNode, and what the call carried
    grpc::StatusCode node_code = grpc::StatusCode::OK;
    characterv1::SaveInventoryAndNodeRequest got_node_save;
    int node_calls = 0;
    bool node_duplicate = false;
    grpc::Status SaveInventoryAndNode(grpc::ServerContext* ctx, const characterv1::SaveInventoryAndNodeRequest* req, characterv1::SaveInventoryAndNodeResponse* resp) override {
        auth = auth_of(ctx);
        ++node_calls;
        got_node_save = *req;
        if (node_code != grpc::StatusCode::OK) return grpc::Status(node_code, "the node action's answer");
        resp->set_duplicate(node_duplicate);
        auto* v = resp->add_versions();
        v->set_node_guid(req->node_guid());
        v->set_version(9);
        resp->set_treasury(1234);
        return grpc::Status::OK;
    }
    grpc::Status GetMails(grpc::ServerContext* ctx, const characterv1::GetMailsRequest* req, characterv1::GetMailsResponse* resp) override {
        auth = auth_of(ctx);
        ++mails_calls;
        got_mails_character = req->character_id();
        if (mails_code != grpc::StatusCode::OK) return grpc::Status(mails_code, mails_reason);
        for (const svc::Mail& m : reply_mails) set_proto_mail(resp->add_mails(), m);
        return grpc::Status::OK;
    }
    grpc::Status SaveMail(grpc::ServerContext* ctx, const characterv1::SaveMailRequest* req, characterv1::SaveMailResponse*) override {
        auth = auth_of(ctx);
        ++save_mail_calls;
        got_save_mail_character = req->character_id();
        got_mail = mail_from_proto(req->mail());
        if (save_mail_code != grpc::StatusCode::OK) return grpc::Status(save_mail_code, save_mail_reason);
        return grpc::Status::OK;
    }
    grpc::Status ClaimMailItems(grpc::ServerContext* ctx, const characterv1::ClaimMailItemsRequest* req, characterv1::ClaimMailItemsResponse* resp) override {
        auth = auth_of(ctx);
        ++claim_calls;
        got_claim = *req;
        if (claim_code != grpc::StatusCode::OK) return grpc::Status(claim_code, claim_reason);
        resp->set_claimed(reply_claimed);
        resp->set_replayed(reply_replayed);
        return grpc::Status::OK;
    }
    grpc::Status CreateMail(grpc::ServerContext* ctx, const characterv1::CreateMailRequest* req, characterv1::CreateMailResponse* resp) override {
        auth = auth_of(ctx);
        ++create_mail_calls;
        got_create_mail_character = req->character_id();
        got_new_mail = new_mail_from_proto(*req);
        if (create_mail_code != grpc::StatusCode::OK) return grpc::Status(create_mail_code, create_mail_reason);
        set_proto_mail(resp->mutable_mail(), reply_created);
        return grpc::Status::OK;
    }
    grpc::Status GetCharacterByName(grpc::ServerContext* ctx, const characterv1::GetCharacterByNameRequest* req,
                                    characterv1::GetCharacterByNameResponse* resp) override {
        auth = auth_of(ctx);
        ++name_calls;
        got_name = req->name();
        if (name_code != grpc::StatusCode::OK) return grpc::Status(name_code, "no");
        auto* c = resp->mutable_character();
        c->set_id("11112222333344445555666677778888");
        c->set_account_id(3);
        c->set_name("Dee");
        c->set_race_id(1);
        c->set_gender_id(0);
        c->set_class_id(4);
        c->set_archetype_id(17748);
        c->set_class_name("Fighter");
        c->set_level(9);
        return grpc::Status::OK;
    }
    grpc::Status SaveCharacterState(grpc::ServerContext* ctx, const characterv1::SaveCharacterStateRequest* req,
                                    characterv1::SaveCharacterStateResponse*) override {
        auth = auth_of(ctx);
        ++saved.calls;
        if (save_delay.count() > 0) std::this_thread::sleep_for(save_delay);
        saved.id = req->id();
        saved.has_position = req->has_position();
        saved.x = req->position().x();
        saved.y = req->position().y();
        saved.z = req->position().z();
        saved.yaw = req->position().yaw();
        saved.last_region = req->last_region();
        saved.level = req->level();
        return save_code == grpc::StatusCode::OK ? grpc::Status::OK : grpc::Status(save_code, "no");
    }
    grpc::Status SaveProgress(grpc::ServerContext* ctx, const characterv1::SaveProgressRequest* req, characterv1::SaveProgressResponse*) override {
        auth = auth_of(ctx);
        ++progress_calls;
        got_level = req->level();
        got_professions.clear();
        for (const auto& p : req->professions()) got_professions.push_back({p.profession_guid(), p.certification_tier(), p.level(), p.xp()});
        got_replace_ignored = req->replace_ignored_names();
        got_ignored_characters.assign(req->ignored_character_names().begin(), req->ignored_character_names().end());
        got_ignored_guilds.assign(req->ignored_guild_names().begin(), req->ignored_guild_names().end());
        got_replace_friends = req->replace_friends();
        got_friends.clear();
        for (const auto& f : req->friends()) got_friends.push_back({f.guid(), f.name(), f.level(), f.class_id(), f.sub_archetype(), f.guild_name(), f.still_friend()});
        got_replace_friend_requests = req->replace_friend_requests();
        got_friend_requests.clear();
        for (const auto& q : req->friend_requests()) got_friend_requests.push_back({q.sender_guid(), q.sender_name(), q.recipient_guid(), q.expires_at_ms()});
        return save_code == grpc::StatusCode::OK ? grpc::Status::OK : grpc::Status(save_code, "no");
    }
    grpc::Status GetCharacter(grpc::ServerContext* ctx, const characterv1::GetCharacterRequest* req,
                              characterv1::GetCharacterResponse* resp) override {
        auth = auth_of(ctx);
        if (code != grpc::StatusCode::OK) return grpc::Status(code, "no");
        auto* c = resp->mutable_character();
        c->set_id(req->id());
        c->set_account_id(3);
        c->set_name("cyb");
        c->set_race_id(6);
        c->set_gender_id(1);
        c->set_class_id(7);
        c->set_archetype_id(17754);
        c->set_class_name("Bard");
        c->set_appearance_json("{}");
        c->set_level(5);
        c->set_last_region("Riverlands");
        for (const std::string& n : reply_ignored_characters) c->add_ignored_character_names(n);
        for (const std::string& n : reply_ignored_guilds) c->add_ignored_guild_names(n);
        for (const svc::Friend& f : reply_friends) {
            auto* x = c->add_friends();
            x->set_guid(f.guid);
            x->set_name(f.name);
            x->set_level(f.level);
            x->set_class_id(f.class_id);
            x->set_sub_archetype(f.sub_archetype);
            x->set_guild_name(f.guild_name);
            x->set_still_friend(f.still_friend);
        }
        for (const svc::FriendRequest& q : reply_friend_requests) {
            auto* x = c->add_friend_requests();
            x->set_sender_guid(q.sender_guid);
            x->set_sender_name(q.sender_name);
            x->set_recipient_guid(q.recipient_guid);
            x->set_expires_at_ms(q.expires_at_ms);
        }
        for (const Prof& p : reply_professions) {
            auto* x = c->add_professions();
            x->set_profession_guid(p.guid);
            x->set_certification_tier(p.tier);
            x->set_level(p.level);
            x->set_xp(p.xp);
        }
        if (with_position) {
            c->mutable_position()->set_x(1.5);
            c->mutable_position()->set_y(-2.5);
            c->mutable_position()->set_z(3.0);
            c->mutable_position()->set_yaw(90.0f);
        }
        c->set_unread_mail_count(reply_unread_mail_count);
        for (const svc::WarehouseContainer& b : reply_containers) {
            auto* x = c->add_warehouse_containers();
            x->set_area(b.area);
            x->set_node_guid(b.node_guid);
            x->set_container_guid(b.container_guid);
            x->set_specialization_guid(b.specialization_guid);
        }
        for (const svc::WarehouseFreeTabJob& j : reply_free_jobs) {
            auto* x = c->add_warehouse_free_tab_jobs();
            x->set_node_guid(j.node_guid);
            x->set_container_guid(j.container_guid);
            x->set_specialization_guid(j.specialization_guid);
        }
        for (const svc::SavedEffect& e : reply_effects) {
            auto* x = c->add_effects();
            x->set_effect_guid(e.effect_guid);
            x->set_stacks(e.stacks);
            x->set_end_ms(e.end_ms);
            x->set_duration_ms(e.duration_ms);
            if (e.next_tick_ms) x->set_next_tick_ms(*e.next_tick_ms);
            for (const svc::SavedEffectMod& m : e.mods) {
                auto* mod = x->add_mods();
                mod->set_stat_guid(m.stat_guid);
                mod->set_value(m.value);
            }
            x->set_item_record_id(e.item_record_id);
            x->set_item_quality(e.item_quality);
            x->set_pvp_force(e.pvp_force);
        }
        return grpc::Status::OK;
    }

    // Guild Wars (migration 0047)
    grpc::StatusCode war_code = grpc::StatusCode::OK;
    std::string war_err = "war refused";
    bool war_replayed = false;
    bool war_updated = true;
    bool war_transitioned = true;
    characterv1::DeclareGuildWarRequest got_war_declare;
    characterv1::UpdateGuildWarStateRequest got_war_state;
    characterv1::FlushGuildWarStatsRequest got_war_flush;
    characterv1::FinishGuildWarRequest got_war_finish;
    characterv1::ListGuildWarsRequest got_war_list;
    characterv1::ListGuildWarsResponse reply_war_list;
    characterv1::ListGuildWarHistoryRequest got_war_history;
    characterv1::ListGuildWarHistoryResponse reply_war_history;
    characterv1::GetGuildWarPlayerStatsRequest got_war_player_stats;
    characterv1::GetGuildWarPlayerStatsResponse reply_war_player_stats;
    characterv1::ListGuildOrgWarStatsRequest got_war_org_stats;
    characterv1::ListGuildOrgWarStatsResponse reply_war_org_stats;
    characterv1::RemoveGuildWarChargesRequest got_war_remove_charges;
    characterv1::RemoveGuildWarChargesResponse reply_war_remove_charges;

    grpc::Status DeclareGuildWar(grpc::ServerContext* ctx, const characterv1::DeclareGuildWarRequest* req,
                                 characterv1::DeclareGuildWarResponse* resp) override {
        auth = auth_of(ctx);
        got_war_declare = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        resp->set_replayed(war_replayed);
        *resp->mutable_war() = req->war();
        return grpc::Status::OK;
    }
    grpc::Status UpdateGuildWarState(grpc::ServerContext* ctx, const characterv1::UpdateGuildWarStateRequest* req,
                                     characterv1::UpdateGuildWarStateResponse* resp) override {
        auth = auth_of(ctx);
        got_war_state = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        resp->set_updated(war_updated);
        return grpc::Status::OK;
    }
    grpc::Status FlushGuildWarStats(grpc::ServerContext* ctx, const characterv1::FlushGuildWarStatsRequest* req,
                                    characterv1::FlushGuildWarStatsResponse* resp) override {
        auth = auth_of(ctx);
        got_war_flush = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        resp->set_updated(war_updated);
        return grpc::Status::OK;
    }
    grpc::Status FinishGuildWar(grpc::ServerContext* ctx, const characterv1::FinishGuildWarRequest* req,
                                characterv1::FinishGuildWarResponse* resp) override {
        auth = auth_of(ctx);
        got_war_finish = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        resp->set_transitioned(war_transitioned);
        auto* w = resp->mutable_war();
        w->set_war_guid(req->war_guid());
        w->set_end_reason(req->end_reason());
        w->set_date_ended_ms(req->date_ended_ms());
        w->set_surrendering_guild_id(req->surrendering_guild_id());
        w->set_declaring_score(req->declaring_score());
        w->set_target_score(req->target_score());
        w->set_winner_guild_id("22222222222222222222222222222222");
        return grpc::Status::OK;
    }
    grpc::Status ListGuildWars(grpc::ServerContext* ctx, const characterv1::ListGuildWarsRequest* req,
                               characterv1::ListGuildWarsResponse* resp) override {
        auth = auth_of(ctx);
        got_war_list = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        *resp = reply_war_list;
        return grpc::Status::OK;
    }
    grpc::Status ListGuildWarHistory(grpc::ServerContext* ctx, const characterv1::ListGuildWarHistoryRequest* req,
                                     characterv1::ListGuildWarHistoryResponse* resp) override {
        auth = auth_of(ctx);
        got_war_history = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        *resp = reply_war_history;
        return grpc::Status::OK;
    }
    grpc::Status GetGuildWarPlayerStats(grpc::ServerContext* ctx, const characterv1::GetGuildWarPlayerStatsRequest* req,
                                        characterv1::GetGuildWarPlayerStatsResponse* resp) override {
        auth = auth_of(ctx);
        got_war_player_stats = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        *resp = reply_war_player_stats;
        return grpc::Status::OK;
    }
    grpc::Status ListGuildOrgWarStats(grpc::ServerContext* ctx, const characterv1::ListGuildOrgWarStatsRequest* req,
                                      characterv1::ListGuildOrgWarStatsResponse* resp) override {
        auth = auth_of(ctx);
        got_war_org_stats = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        *resp = reply_war_org_stats;
        return grpc::Status::OK;
    }
    grpc::Status RemoveGuildWarCharges(grpc::ServerContext* ctx, const characterv1::RemoveGuildWarChargesRequest* req,
                                       characterv1::RemoveGuildWarChargesResponse* resp) override {
        auth = auth_of(ctx);
        got_war_remove_charges = *req;
        if (war_code != grpc::StatusCode::OK) return grpc::Status(war_code, war_err);
        *resp = reply_war_remove_charges;
        return grpc::Status::OK;
    }
};

struct Mesh final : meshv1::MeshService::Service {
    grpc::StatusCode heartbeat_code = grpc::StatusCode::OK;
    std::string auth, address;
    uint32_t heartbeat_id = 0;
    grpc::Status Register(grpc::ServerContext* ctx, const meshv1::RegisterRequest* req,
                          meshv1::RegisterResponse* resp) override {
        auth = auth_of(ctx);
        address = req->address();
        resp->set_server_id(7);
        resp->set_heartbeat_interval_ms(5000);
        return grpc::Status::OK;
    }
    grpc::Status Heartbeat(grpc::ServerContext* ctx, const meshv1::HeartbeatRequest* req,
                           meshv1::HeartbeatResponse*) override {
        auth = auth_of(ctx);
        heartbeat_id = req->server_id();
        return heartbeat_code == grpc::StatusCode::OK ? grpc::Status::OK : grpc::Status(heartbeat_code, "no");
    }
};

/// Social, step 7: GetCharacter's friends and pending requests reach the character record, SaveProgress sends both lists back with their replace flags, and the progress equality sees
/// every new field (the saver skips a save only when nothing changed).
static void test_friends_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("friends (social step 7)\n");
    CHECK(s.get_character("x").character.friends.empty() && s.get_character("x").character.friend_requests.empty(),
          "a character record with no friends and no pending requests maps to none");
    const std::vector<svc::Friend> friends = {{"0123456789abcdef0123456789abcdef", "Brannoc", 25, 7, 2, "Sandal Makers", true},
                                              {"fedcba9876543210fedcba9876543210", "Mirelle", 1, 0, 0, "", false}};
    const std::vector<svc::FriendRequest> requests = {{"11111111111111111111111111111111", "Brannoc", "0123456789abcdef0123456789abcdef", 1772209600000},
                                                      {"22222222222222222222222222222222", "Mirelle", "0123456789abcdef0123456789abcdef", 1772209601000}};
    ch.reply_friends = friends;
    ch.reply_friend_requests = requests;
    {
        const auto fr = s.get_character("x");
        CHECK(fr.status == svc::CallStatus::Ok && fr.character.friends == friends && fr.character.friend_requests == requests,
              "GetCharacter maps the friends and the pending requests, each list in order and with every field");
    }
    {
        svc::Progress p;
        p.level = 3;
        p.replace_friends = true;
        p.friends = friends;
        p.replace_friend_requests = true;
        p.friend_requests = requests;
        CHECK(s.save_progress("x", p) == svc::CallStatus::Ok && ch.got_replace_friends && ch.got_friends == friends && ch.got_replace_friend_requests && ch.got_friend_requests == requests,
              "SaveProgress sends replace_friends and replace_friend_requests with both lists, each in order and with every field");
        svc::Progress none;
        none.level = 3;
        CHECK(s.save_progress("x", none) == svc::CallStatus::Ok && !ch.got_replace_friends && ch.got_friends.empty() && !ch.got_replace_friend_requests && ch.got_friend_requests.empty(),
              "a save that does not replace the lists sends neither flag nor an entry");
        svc::Progress emptied;
        emptied.replace_friends = true;
        emptied.replace_friend_requests = true;
        CHECK(s.save_progress("x", emptied) == svc::CallStatus::Ok && ch.got_replace_friends && ch.got_friends.empty() && ch.got_replace_friend_requests && ch.got_friend_requests.empty(),
              "an empty replacement sends both flags alone");
        svc::Progress a = p, b = p;
        CHECK(a == b, "equal progress with equal friends and pending requests");
        b.friends[0].still_friend = false;
        CHECK(!(a == b), "progress that differs in a friend's still-friend flag is not equal");
        b = p;
        b.friends[1].level += 1;
        CHECK(!(a == b), "progress that differs in a friend's level is not equal");
        b = p;
        b.friend_requests[1].expires_at_ms += 1000;
        CHECK(!(a == b), "progress that differs in a request's expiry is not equal");
        b = p;
        b.replace_friend_requests = false;
        CHECK(!(a == b), "progress that differs in replace_friend_requests is not equal");
    }
    ch.reply_friends.clear();
    ch.reply_friend_requests.clear();
    ch.progress_calls = 0;
}

/// Social, step 7: the real by-name call (GrpcServices::get_character_by_name) against the character fake: the fields the friend request and the name check
/// need, and the two statuses the call can meet.  Its cost is measured beside it so the check on the network thread can be judged.
static void test_name_lookup(svc::GrpcServices& s, Characters& ch) {
    std::printf("name lookup (social step 7)\n");
    const auto found = s.get_character_by_name("Dee");
    CHECK(found.status == svc::CallStatus::Ok && found.character.id == "11112222333344445555666677778888" && found.character.name == "Dee" &&
              found.character.level == 9 && found.character.class_id == 4,
          "get_character_by_name maps the id, name, level and class of the character it finds");
    CHECK(ch.got_name == "Dee", "the call carries the name the client sent");
    ch.name_code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.get_character_by_name("Nobody_xyz").status == svc::CallStatus::NotFound, "NotFound -> NotFound");
    ch.name_code = grpc::StatusCode::UNAVAILABLE;
    CHECK(s.get_character_by_name("Dee").status == svc::CallStatus::Unavailable, "Unavailable -> Unavailable (worth retrying)");
    ch.name_code = grpc::StatusCode::OK;
    // the cost of one call: how many a 33.3 ms tick (30 a second) can carry
    constexpr int kCalls = 200;
    const auto start = std::chrono::steady_clock::now();
    svc::CallStatus last = svc::CallStatus::Failed;
    for (int i = 0; i < kCalls; ++i) last = s.get_character_by_name("Dee").status;
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / kCalls;
    const double per_tick = (1000.0 / 30.0) * 1000.0 / us;
    std::printf("    one by-name call: %.1f us (loopback, in-process service); a 33.3 ms tick carries %.0f of them\n", us, per_tick);
    CHECK(last == svc::CallStatus::Ok && us > 0.0 && us < (1000.0 / 30.0) * 1000.0, "one by-name call costs less than one tick");
    ch.name_calls = 0;
}

/// Mail (migration 0027): the three calls map every field, attachment, status and claimed flag; a stale save and a store that keeps no mails end with different
/// statuses (the caller tells them apart by the status, never by the reason's words); and the unread count helper counts live, unread mails.
static void test_mail_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("mail (migration 0027)\n");
    CHECK(svc::kMailStatusDeleted == 2 && svc::kMailStatusRead == 4, "the mail status bits are 2 (deleted) and 4 (read)");

    svc::Mail full;
    full.id = "11112222333344445555666677778888";
    full.sender = "Brannoc";
    full.subject = "Welcome";
    full.body = "Line one.\nLine two.";
    full.status = svc::kMailStatusRead | svc::kMailStatusDeleted;
    full.issued_at_ms = 1771000000123;
    full.expires_at_ms = 1771600000123;
    svc::MailItem first;
    first.item.container = svc::ItemContainer::Backpack;
    first.item.slot = 0;
    first.item.item_record_id = 6064630214426886486;
    first.item.instance_guid = "0123456789abcdef0123456789abcdef";
    first.item.quantity = 3;
    first.item.quality = 7;
    first.item.durability = 42.5f;
    first.item.created_at_ms = 1780000000123;
    first.item.persisted_health = 3210.5f;
    first.item.persisted_mana = 120.5f;
    first.item.lock_expiration = 1772000000;
    first.claimed = true;
    svc::MailItem second;
    second.item.item_record_id = 6064631131688402948;
    second.item.instance_guid = "fedcba9876543210fedcba9876543210";
    second.item.quantity = 1;
    second.item.quality = 1;
    second.item.durability = 0;
    second.item.created_at_ms = 1780000000124;
    second.item.lock_expiration = 0;
    second.claimed = false;
    full.items = {first, second};

    svc::Mail other;
    other.id = "88887777666655554444333322221111";
    other.sender = "Mirelle";
    other.subject = "No attachments";
    other.body = "";
    other.status = 0;
    other.issued_at_ms = 1770000000000;
    other.expires_at_ms = 0;

    ch.reply_mails = {full, other};
    ch.mails_code = grpc::StatusCode::OK;
    ch.auth.clear();
    const auto loaded = s.load_mails("char-a");
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.reason.empty() && ch.auth == "Bearer " + kToken && ch.got_mails_character == "char-a",
          "load_mails carries the character id and the token, and an Ok result carries no reason");
    CHECK(loaded.mails.size() == 2, "load_mails maps the two mails the service returned");
    if (loaded.mails.size() == 2) {
        CHECK(loaded.mails[0] == full, "load_mails maps every field of a mail: id, sender, subject, body, status, times and its attachments in order");
        CHECK(loaded.mails[0].items.size() == 2 && loaded.mails[0].items[0].item.container == svc::ItemContainer::Backpack && loaded.mails[0].items[0].item.slot == 0,
              "an attachment's container and slot are the placeholders until a claim moves it into the bags");
        CHECK(loaded.mails[1] == other, "load_mails maps a mail with no attachments and no expiry");
    }
    ch.mails_code = grpc::StatusCode::NOT_FOUND;
    const auto missing = s.load_mails("nobody");
    CHECK(missing.status == svc::CallStatus::NotFound && missing.reason == "no mails", "load_mails: NotFound carries the service's reason");
    ch.mails_code = grpc::StatusCode::UNIMPLEMENTED;
    const auto noStore = s.load_mails("nobody");
    CHECK(noStore.status == svc::CallStatus::Unsupported && noStore.reason == "no mails", "load_mails: Unimplemented (a store that keeps no mails) -> Unsupported");
    ch.mails_code = grpc::StatusCode::OK;

    ch.auth.clear();
    const auto saved = s.save_mail("char-a", full);
    CHECK(saved.status == svc::CallStatus::Ok && saved.reason.empty() && ch.auth == "Bearer " + kToken && ch.got_save_mail_character == "char-a",
          "save_mail carries the character id and the token, and Ok carries no reason");
    CHECK(ch.got_mail == full, "save_mail sends every field and every attachment with its persisted state and claimed flag");
    ch.save_mail_code = grpc::StatusCode::FAILED_PRECONDITION;
    const auto stale = s.save_mail("char-a", full);
    CHECK(stale.status == svc::CallStatus::Failed && stale.reason == "the mail save is stale", "a stale save is Failed with the service's reason");
    ch.save_mail_code = grpc::StatusCode::INVALID_ARGUMENT;
    CHECK(s.save_mail("char-a", full).status == svc::CallStatus::Refused, "save_mail: InvalidArgument (a refused mail) -> Refused");
    ch.save_mail_code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.save_mail("char-a", full).status == svc::CallStatus::NotFound, "save_mail: NotFound -> NotFound");
    ch.save_mail_code = grpc::StatusCode::UNIMPLEMENTED;
    CHECK(s.save_mail("char-a", full).status == svc::CallStatus::Unsupported, "save_mail: Unimplemented (a store that keeps no mails) -> Unsupported");
    ch.save_mail_code = grpc::StatusCode::OK;

    svc::NewMail fresh;
    fresh.sender = "Mirelle";
    fresh.subject = "For you";
    fresh.body = "Two things.";
    fresh.expires_in_ms = 3600000000LL;
    fresh.items = {first, second};
    fresh.items[0].claimed = false;
    ch.reply_created = full;
    ch.auth.clear();
    const auto made = s.create_mail("char-a", fresh);
    CHECK(made.status == svc::CallStatus::Ok && made.reason.empty() && ch.auth == "Bearer " + kToken && ch.got_create_mail_character == "char-a",
          "create_mail carries the character id and the token, and an Ok result carries no reason");
    CHECK(ch.got_new_mail == fresh, "create_mail sends the sender, subject, body, duration and the attachments");
    CHECK(made.mail == full, "create_mail maps the stored mail the service returns");
    ch.create_mail_code = grpc::StatusCode::INVALID_ARGUMENT;
    CHECK(s.create_mail("char-a", fresh).status == svc::CallStatus::Refused, "create_mail: InvalidArgument (a refused mail or a full mailbox) -> Refused");
    ch.create_mail_code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.create_mail("char-a", fresh).status == svc::CallStatus::NotFound, "create_mail: NotFound -> NotFound");
    ch.create_mail_code = grpc::StatusCode::UNIMPLEMENTED;
    CHECK(s.create_mail("char-a", fresh).status == svc::CallStatus::Unsupported, "create_mail: Unimplemented (a store that keeps no mails) -> Unsupported");
    ch.create_mail_code = grpc::StatusCode::OK;

    std::vector<svc::Mail> statuses(4);
    statuses[0].status = 0;
    statuses[1].status = svc::kMailStatusRead;
    statuses[2].status = svc::kMailStatusRead | svc::kMailStatusDeleted;
    statuses[3].status = svc::kMailStatusDeleted;
    CHECK(svc::unread_count(statuses) == 1, "unread_count counts the live mails without the read bit (0, 4, 6 and 2 give 1)");
    CHECK(svc::unread_count(std::vector<svc::Mail>{}) == 0, "unread_count of no mails is 0");

    svc::Mail same = full;
    CHECK(same == full, "equal mails compare equal");
    same.subject = "Another title";
    CHECK(!(same == full), "mails that differ in the subject are not equal");
    same = full;
    same.items[1].claimed = true;
    CHECK(!(same == full), "mails that differ in an attachment's claimed flag are not equal");
    same = full;
    same.items[0].item.persisted_health = 1.0f;
    CHECK(!(same == full), "mails that differ in an attachment's persisted health are not equal");
    same = full;
    same.expires_at_ms += 1;
    CHECK(!(same == full), "mails that differ in their expiry are not equal");
    svc::NewMail a = fresh, b = fresh;
    CHECK(a == b, "equal new mails compare equal");
    b.expires_in_ms = 0;
    CHECK(!(a == b), "new mails that differ in the duration are not equal");
    ch.reply_mails.clear();
    ch.reply_created = {};
}

/// Mail claim: the one call carries the attachments and the whole bags (items, wallet, jobs, recipes and warehouse, each replaced), and each answer of the service ends with the
/// status the caller needs to tell "nothing was stored" (Refused, NotFound) from "no answer" (Unavailable, Failed).
static void test_mail_claim_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("mail claim (ClaimMailItems)\n");
    svc::InventoryItem bag;
    bag.container = svc::ItemContainer::Resource1;
    bag.slot = 7;
    bag.item_record_id = 7001;
    bag.instance_guid = "0123456789abcdef0123456789abcdef";
    bag.quantity = 3;
    bag.quality = 4;
    bag.durability = 1.5f;
    bag.created_at_ms = 1'700'000'000'000ll;
    bag.persisted_health = 10.5f;
    bag.lock_expiration = 99;
    svc::WarehouseItem stored;
    stored.area = "Riverlands";
    stored.node_guid = 5;
    stored.container_guid = 6;
    stored.item = bag;
    stored.item.instance_guid = "fedcba9876543210fedcba9876543210";
    stored.item.slot = 2;
    svc::ProcessingJob job;
    job.job_guid = "aaaaaaaabbbbbbbbccccccccdddddddd";
    job.station_key = "0123456789abcdef";
    job.recipe_guid = 9;
    job.quantity = 2;
    job.duration_ms = 1000;
    const std::vector<svc::MailClaim> claims = {{"11111111222222223333333344444444", bag.instance_guid}, {"55555555666666667777777788888888", "99999999aaaaaaaabbbbbbbbcccccccc"}};
    ch.auth.clear();
    ch.reply_claimed = 2;
    const svc::MailClaimResult ok = s.claim_mail_items("char-a", claims, {bag}, {{1, 40}}, {job}, {11, 12}, {stored});
    CHECK(ok.status == svc::CallStatus::Ok && ok.claimed == 2 && !ok.replayed && ok.reason.empty() && ch.auth == "Bearer " + kToken && ch.claim_calls == 1,
          "claim_mail_items answers Ok with the count the service gave, carries the token, and is one call");
    const characterv1::ClaimMailItemsRequest& got = ch.got_claim;
    CHECK(got.character_id() == "char-a" && got.claims_size() == 2 && got.claims(0).mail_id() == claims[0].mail_id && got.claims(0).instance_guid() == claims[0].instance_guid &&
              got.claims(1).mail_id() == claims[1].mail_id && got.claims(1).instance_guid() == claims[1].instance_guid,
          "the request names the character and both attachments in order");
    const characterv1::SaveInventoryRequest& inv = got.inventory();
    CHECK(inv.items_size() == 1 && inv.items(0).container() == characterv1::ITEM_CONTAINER_RESOURCE1 && inv.items(0).slot() == 7 && inv.items(0).instance_guid() == bag.instance_guid &&
              inv.items(0).quantity() == 3 && inv.items(0).quality() == 4 && inv.items(0).created_at_ms() == bag.created_at_ms && inv.items(0).persisted_health() == 10.5f &&
              inv.items(0).lock_expiration() == 99,
          "the bags go whole: every field of the item");
    CHECK(inv.replace_wallet() && inv.wallet_size() == 1 && inv.wallet(0).currency_guid() == 1 && inv.wallet(0).amount() == 40 && inv.replace_processing_jobs() &&
              inv.processing_jobs_size() == 1 && inv.processing_jobs(0).job_guid() == job.job_guid && inv.replace_known_recipes() && inv.known_recipes_size() == 2 &&
              inv.replace_warehouse() && inv.warehouse_items_size() == 1 && inv.warehouse_items(0).area() == "Riverlands" && inv.warehouse_items(0).instance_guid() == stored.item.instance_guid,
          "the wallet, the jobs, the recipes and the warehouse are replaced in the same call");
    ch.reply_claimed = 0;
    ch.reply_replayed = true;
    const svc::MailClaimResult repeat = s.claim_mail_items("char-a", claims, {bag}, {}, {}, {}, {});
    CHECK(repeat.status == svc::CallStatus::Ok && repeat.replayed && repeat.claimed == 0, "a repeat the service had already stored is Ok and says so");
    ch.reply_replayed = false;
    struct Case {
        grpc::StatusCode code;
        svc::CallStatus want;
        const char* what;
    };
    for (const Case& c : {Case{grpc::StatusCode::ALREADY_EXISTS, svc::CallStatus::Refused, "AlreadyExists (claimed before with other bags)"},
                          Case{grpc::StatusCode::INVALID_ARGUMENT, svc::CallStatus::Refused, "InvalidArgument (bags the rules refuse)"},
                          Case{grpc::StatusCode::NOT_FOUND, svc::CallStatus::NotFound, "NotFound (not the character's mail)"},
                          Case{grpc::StatusCode::UNAVAILABLE, svc::CallStatus::Unavailable, "Unavailable (no answer)"},
                          Case{grpc::StatusCode::DEADLINE_EXCEEDED, svc::CallStatus::Unavailable, "DeadlineExceeded (no answer)"},
                          Case{grpc::StatusCode::INTERNAL, svc::CallStatus::Failed, "Internal (the store failed: no answer either)"},
                          Case{grpc::StatusCode::UNIMPLEMENTED, svc::CallStatus::Unsupported, "Unimplemented (a store that keeps no mails)"}}) {
        ch.claim_code = c.code;
        const svc::MailClaimResult r = s.claim_mail_items("char-a", claims, {bag}, {}, {}, {}, {});
        const std::string what = std::string("claim_mail_items: ") + c.what;
        CHECK(r.status == c.want && r.reason == "the claim is refused" && r.claimed == 0, what.c_str());
        // only AlreadyExists says "an attachment is claimed already": the world logs it and treats it as a refusal
        CHECK(r.claimed_before == (c.code == grpc::StatusCode::ALREADY_EXISTS), (what + (c.code == grpc::StatusCode::ALREADY_EXISTS ? " is marked claimed before" : " is not marked claimed before")).c_str());
    }
    ch.claim_code = grpc::StatusCode::OK;
}

/// Marketplace (migration 0030): the listing's save passes the character, the bags and the listing; a listing id the service already holds (an earlier try committed) answers
/// Ok, marked as already saved, for this call only; every other answer maps as the shared mapping does.
static void test_market_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("market listing save (migration 0030)\n");
    svc::MarketListing listing;
    listing.id = "11112222333344445555666677778888";
    listing.node = 108646121231993;
    listing.item.item_record_id = 6064630214426886486;
    listing.item.instance_guid = "0123456789abcdef0123456789abcdef";
    listing.item.quantity = 2;
    listing.item.quality = 3;
    listing.price_per_unit = 10000;
    listing.status = 0;
    listing.issue_date_ms = 1771000000123;
    listing.expiry_date_ms = 1771259200123;
    svc::InventoryItem kept;
    kept.item_record_id = 6064631131688402948;
    kept.instance_guid = "fedcba9876543210fedcba9876543210";
    kept.quantity = 1;
    kept.quality = 1;
    kept.created_at_ms = 1780000000124;
    const std::string seller = "bbec5c86eb101fe5f38c87f0fa22e7d0";
    const std::vector<svc::WalletEntry> purse = {{6064629132706054144ll, 500}};
    const auto save = [&] { return s.save_inventory_and_listing(seller, {kept}, purse, {}, {}, {}, listing); };

    ch.market_calls = 0;
    ch.market_code = grpc::StatusCode::OK;
    svc::MarketSaveResult ok = save();
    CHECK(ok.status == svc::CallStatus::Ok && !ok.already_saved && ch.market_calls == 1 && ch.got_market_character == seller && ch.got_market_listing == listing.id &&
              ch.got_market_items == 1,
          "the save passes the character, the bags and the listing, and answers Ok");
    ch.market_code = grpc::StatusCode::ALREADY_EXISTS;
    const svc::MarketSaveResult again = save();
    CHECK(again.status == svc::CallStatus::Ok && again.already_saved, "AlreadyExists (the service holds this listing already) is Ok, marked as already saved");
    CHECK(svc::map_grpc_status(grpc::Status(grpc::StatusCode::ALREADY_EXISTS, "")) == svc::CallStatus::Refused,
          "the shared mapping still reads AlreadyExists as a refusal, for every other call");
    ch.market_code = grpc::StatusCode::INVALID_ARGUMENT;
    const svc::MarketSaveResult refused = save();
    CHECK(refused.status == svc::CallStatus::Refused && !refused.already_saved && refused.reason == "the listing's answer", "InvalidArgument is a refusal, with the service's words");
    ch.market_code = grpc::StatusCode::NOT_FOUND;
    CHECK(save().status == svc::CallStatus::NotFound, "NotFound is NotFound");
    ch.market_code = grpc::StatusCode::UNAVAILABLE;
    CHECK(save().status == svc::CallStatus::Unavailable, "Unavailable is Unavailable");
    ch.market_code = grpc::StatusCode::INTERNAL;
    const svc::MarketSaveResult failed = save();
    CHECK(failed.status == svc::CallStatus::Failed && !failed.already_saved, "Internal is Failed");
    ch.market_code = grpc::StatusCode::OK;
}

/// Node citizenship: the bags and the account's citizenship go to the character service in ONE call, every part of the request as the caller made it; the answers map as the
/// shared mapping does (a refusal keeps the service's words, so the player can be told why).
static void test_citizenship_save_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("node citizenship save (bags and citizenship in one call)\n");
    svc::InventoryItem kept;
    kept.item_record_id = 6064631131688402948;
    kept.instance_guid = "fedcba9876543210fedcba9876543210";
    kept.quantity = 3;
    kept.quality = 2;
    kept.created_at_ms = 1780000000124;
    svc::ProcessingJob job;
    job.job_guid = "0123456789abcdef0123456789abcdef";
    job.station_key = "0123456789abcdef";
    job.recipe_guid = 6064630418886428338;
    job.quantity = 2;
    job.queued_at_ms = 1780000000000;
    job.started_at_ms = 1780000000001;
    job.duration_ms = 60000;
    job.client_txn = "fedcba9876543210fedcba9876543210";
    svc::WarehouseItem stored;
    stored.area = "area";
    stored.node_guid = 108646121231993;
    stored.container_guid = 42;
    stored.item.item_record_id = 6064631941172822016;
    stored.item.instance_guid = "00112233445566778899aabbccddeeff";
    stored.item.quantity = 5;
    stored.item.quality = 1;
    svc::Citizenship joined;
    joined.node_guid = 108646121231993;
    joined.primary_character_id = "bbec5c86eb101fe5f38c87f0fa22e7d0";
    joined.joined_ms = 1790000000000;
    joined.dues_due_ms = 1791209600000;
    joined.renounce_cooldown_until_ms = 17;
    const std::string who = "bbec5c86eb101fe5f38c87f0fa22e7d0";
    const std::vector<svc::WalletEntry> purse = {{6064629132706054144ll, 500}};
    const auto save = [&] { return s.save_inventory_and_citizenship(who, {kept}, purse, {job}, {7, 8}, {stored}, joined); };

    ch.citizenship_calls = 0;
    ch.citizenship_code = grpc::StatusCode::OK;
    const svc::CitizenshipSaveResult ok = save();
    const auto& got = ch.got_citizenship_save;
    CHECK(ok.status == svc::CallStatus::Ok && ch.citizenship_calls == 1 && got.character_id() == who, "one call names the character and answers Ok");
    CHECK(got.items_size() == 1 && got.items(0).instance_guid() == kept.instance_guid && got.items(0).quantity() == 3 && got.items(0).item_record_id() == kept.item_record_id,
          "the bags go with it: the stack with its record, guid and quantity");
    CHECK(got.wallet_size() == 1 && got.wallet(0).currency_guid() == purse[0].currency_guid && got.wallet(0).amount() == 500, "the purse goes with it");
    CHECK(got.processing_jobs_size() == 1 && got.processing_jobs(0).job_guid() == job.job_guid && got.processing_jobs(0).quantity() == 2 && got.processing_jobs(0).duration_ms() == 60000 &&
              got.known_recipes_size() == 2 && got.known_recipes(1) == 8 && got.warehouse_items_size() == 1 && got.warehouse_items(0).quantity() == 5 && got.warehouse_items(0).container_guid() == 42,
          "so do the jobs, the known recipes and the warehouse");
    CHECK(got.has_citizenship() && got.citizenship().node_guid() == joined.node_guid && got.citizenship().primary_character_id() == joined.primary_character_id &&
              got.citizenship().joined_ms() == joined.joined_ms && got.citizenship().dues_due_ms() == joined.dues_due_ms && got.citizenship().renounce_cooldown_until_ms() == 17,
          "and the citizenship, every field of it");
    // a storage container the character bought goes with the warehouse as a row that holds no item: the character service stores it in the same transaction as the purse
    svc::WarehouseItem chunk;
    chunk.area = "Items";
    chunk.container_guid = 6064631901618372609;
    chunk.container_only = true;
    const svc::CitizenshipSaveResult with_chunk = s.save_inventory_and_citizenship(who, {kept}, purse, {job}, {7, 8}, {stored, chunk}, joined);
    const auto& rows = ch.got_citizenship_save;
    CHECK(with_chunk.status == svc::CallStatus::Ok && rows.warehouse_items_size() == 2 && !rows.warehouse_items(0).container_only() && rows.warehouse_items(0).quantity() == 5 &&
              rows.warehouse_items(1).container_only() && rows.warehouse_items(1).area() == "Items" && rows.warehouse_items(1).node_guid() == 0 &&
              rows.warehouse_items(1).container_guid() == chunk.container_guid && rows.warehouse_items(1).instance_guid().empty() && rows.warehouse_items(1).quantity() == 0,
          "a bought storage container goes with it as a row that holds no item, and the item row beside it is as it was");
    // a material tab is a container of one town: the row names the town and the order of the rows is kept
    svc::WarehouseItem tab;
    tab.area = "Materials";
    tab.node_guid = 108646121231993;
    tab.container_guid = 6064631901460365316;
    tab.container_only = true;
    const svc::CitizenshipSaveResult with_tab = s.save_inventory_and_citizenship(who, {kept}, purse, {job}, {7, 8}, {stored, chunk, tab}, joined);
    CHECK(with_tab.status == svc::CallStatus::Ok && rows.warehouse_items_size() == 3 && rows.warehouse_items(1).area() == "Items" && rows.warehouse_items(2).container_only() &&
              rows.warehouse_items(2).area() == "Materials" && rows.warehouse_items(2).node_guid() == tab.node_guid && rows.warehouse_items(2).container_guid() == tab.container_guid &&
              rows.warehouse_items(2).instance_guid().empty() && rows.warehouse_items(2).quantity() == 0,
          "a bought material tab goes with it as a row that names its town and holds no item, after the chunk");
    // an empty citizenship (a renouncement with no cooldown) is still sent, as a citizenship that removes the row
    const svc::CitizenshipSaveResult empty = s.save_inventory_and_citizenship(who, {kept}, purse, {}, {}, {}, svc::Citizenship{});
    CHECK(empty.status == svc::CallStatus::Ok && ch.got_citizenship_save.has_citizenship() && ch.got_citizenship_save.citizenship().node_guid() == 0, "an empty citizenship is sent, not left out");
    ch.citizenship_code = grpc::StatusCode::INVALID_ARGUMENT;
    const svc::CitizenshipSaveResult refused = save();
    CHECK(refused.status == svc::CallStatus::Refused && refused.reason == "the citizenship's answer", "InvalidArgument is a refusal, with the service's words");
    ch.citizenship_code = grpc::StatusCode::NOT_FOUND;
    CHECK(save().status == svc::CallStatus::NotFound, "NotFound is NotFound");
    ch.citizenship_code = grpc::StatusCode::UNAVAILABLE;
    CHECK(save().status == svc::CallStatus::Unavailable, "Unavailable is Unavailable");
    ch.citizenship_code = grpc::StatusCode::UNIMPLEMENTED;
    CHECK(save().status == svc::CallStatus::Unsupported, "Unimplemented (a store that keeps no citizenship) is Unsupported");
    ch.citizenship_code = grpc::StatusCode::INTERNAL;
    CHECK(save().status == svc::CallStatus::Failed, "Internal is Failed");
    ch.citizenship_code = grpc::StatusCode::OK;
}

/// An action that also holds the bags (a join, the dues, a renounce, a deposit, a delivery, a shop's tax): the bags, the citizenship, the node's parts, the treasury and the
/// reputation row go in ONE call with the action's key, every part as the caller made it; the answers map so that the writer can tell a refusal, a stale node and an answer that
/// did not come.
static void test_node_action_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("node action save (bags, citizenship and node in one call)\n");
    svc::NodeCoupledRequest req;
    req.character_id = "bbec5c86eb101fe5f38c87f0fa22e7d0";
    req.action_key = "bbec5c86eb101fe5f38c87f0fa22e7d0-join-1790000000000-1";
    req.write_bags = true;
    svc::InventoryItem kept;
    kept.item_record_id = 6064631131688402948;
    kept.instance_guid = "fedcba9876543210fedcba9876543210";
    kept.quantity = 3;
    kept.quality = 2;
    req.items = {kept};
    req.wallet = {{6064629132706054144ll, 500}};
    req.known_recipes = {7, 8};
    req.set_citizenship = true;
    req.citizenship.node_guid = 108646121231993;
    req.citizenship.primary_character_id = req.character_id;
    req.citizenship.joined_ms = 1790000000000;
    req.citizenship.dues_due_ms = 1791209600000;
    req.node = 108646121231993;
    req.expected_version = 4;
    req.parts = svc::kNodeCore | svc::kNodePlots;
    req.state.treasury = 777;
    req.treasury_node = 108646121231993;
    req.treasury_delta = 12;
    req.set_reputation = true;
    req.reputation = svc::NodeReputation{108646121231993, 666.0, 1790000000500};
    req.set_progress = true;
    req.level = 12;
    req.leveling_type_guid = 108651085518458;
    req.xp = 98765;
    req.debt = 4;
    ch.node_calls = 0;
    ch.node_code = grpc::StatusCode::OK;
    ch.node_duplicate = true;
    const svc::NodeCoupledResult ok = s.save_inventory_and_node(req);
    const auto& got = ch.got_node_save;
    CHECK(ok.status == svc::CallStatus::Ok && ok.duplicate && ok.treasury == 1234 && ok.versions.size() == 1 && ok.versions[0].first == req.node && ok.versions[0].second == 9 && ch.node_calls == 1,
          "Ok with the key's answer: duplicate, the versions the call named, the treasury");
    CHECK(got.character_id() == req.character_id && got.action_key() == req.action_key && got.write_bags() && got.items_size() == 1 && got.items(0).instance_guid() == kept.instance_guid &&
              got.wallet_size() == 1 && got.wallet(0).amount() == 500 && got.known_recipes_size() == 2,
          "the character, the key and the bags go with it");
    CHECK(got.has_citizenship() && got.citizenship().node_guid() == req.node && got.citizenship().dues_due_ms() == req.citizenship.dues_due_ms, "the citizenship goes with it");
    CHECK(got.node_guid() == req.node && got.expected_version() == 4 && got.parts() == (svc::kNodeCore | svc::kNodePlots) && got.has_node_state() && got.node_state().treasury() == 777 &&
              got.node_state().node_guid() == req.node,
          "the node's save: the node, the version it was made from, the parts and the state");
    CHECK(got.treasury_node_guid() == req.node && got.treasury_delta() == 12 && got.has_reputation() && got.reputation().node_guid() == req.node && got.reputation().reputation() == 666.0 &&
              got.reputation().last_decay_ms() == 1790000000500,
          "the treasury's delta and the reputation row go with it");
    CHECK(got.has_progress() && got.progress().level() == 12 && got.progress().leveling_type_guid() == 108651085518458 && got.progress().xp() == 98765 && got.progress().debt() == 4,
          "the level and the experience row of the action's reward go with it");
    // a storage container the character bought goes with the bags as a row that holds no item
    svc::NodeCoupledRequest boxed = req;
    svc::WarehouseItem chunk;
    chunk.area = "Items";
    chunk.container_guid = 6064631901618372609;
    chunk.container_only = true;
    boxed.warehouse = {chunk};
    CHECK(s.save_inventory_and_node(boxed).status == svc::CallStatus::Ok && ch.got_node_save.warehouse_items_size() == 1 && ch.got_node_save.warehouse_items(0).container_only() &&
              ch.got_node_save.warehouse_items(0).area() == "Items" && ch.got_node_save.warehouse_items(0).container_guid() == chunk.container_guid &&
              ch.got_node_save.warehouse_items(0).instance_guid().empty() && ch.got_node_save.warehouse_items(0).quantity() == 0,
          "a bought storage container goes with the bags of a node action as a row that holds no item");
    // a call with only some parts leaves the others out
    svc::NodeCoupledRequest only;
    only.character_id = req.character_id;
    only.action_key = "k-1";
    only.set_citizenship = true;
    ch.node_duplicate = false;
    CHECK(s.save_inventory_and_node(only).status == svc::CallStatus::Ok && !ch.got_node_save.write_bags() && ch.got_node_save.items_size() == 0 && ch.got_node_save.node_guid() == 0 &&
              !ch.got_node_save.has_node_state() && ch.got_node_save.treasury_node_guid() == 0 && !ch.got_node_save.has_reputation() && !ch.got_node_save.has_progress() && ch.got_node_save.has_citizenship(),
          "a call that names only the citizenship carries no bags, no node, no treasury, no reputation and no experience");
    ch.node_code = grpc::StatusCode::INVALID_ARGUMENT;
    const svc::NodeCoupledResult refused = s.save_inventory_and_node(req);
    CHECK(refused.status == svc::CallStatus::Refused && refused.reason == "the node action's answer" && !refused.stale && !refused.ambiguous(), "InvalidArgument is a refusal, with the service's words, and settles it");
    ch.node_code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.save_inventory_and_node(req).status == svc::CallStatus::NotFound && !s.save_inventory_and_node(req).ambiguous(), "NotFound is NotFound and settles it");
    ch.node_code = grpc::StatusCode::FAILED_PRECONDITION;
    const svc::NodeCoupledResult stale = s.save_inventory_and_node(req);
    CHECK(stale.stale && !stale.ambiguous(), "FailedPrecondition is a node at another version: stale, and it settles it");
    ch.node_code = grpc::StatusCode::UNAVAILABLE;
    CHECK(s.save_inventory_and_node(req).status == svc::CallStatus::Unavailable && s.save_inventory_and_node(req).ambiguous(), "Unavailable did not answer: ask again with the same key");
    ch.node_code = grpc::StatusCode::DEADLINE_EXCEEDED;
    CHECK(s.save_inventory_and_node(req).ambiguous(), "a deadline that passed did not answer: ask again with the same key");
    ch.node_code = grpc::StatusCode::INTERNAL;
    CHECK(s.save_inventory_and_node(req).status == svc::CallStatus::Failed && s.save_inventory_and_node(req).ambiguous(), "Internal did not answer either");
    ch.node_code = grpc::StatusCode::UNIMPLEMENTED;
    CHECK(s.save_inventory_and_node(req).status == svc::CallStatus::Unsupported, "Unimplemented is Unsupported");
    ch.node_code = grpc::StatusCode::OK;
}

struct NodeStates final : nodestatev1::NodeStateService::Service {
    grpc::StatusCode code = grpc::StatusCode::OK;
    std::string auth;
    std::chrono::system_clock::time_point deadline;
    int calls = 0;
    nodestatev1::LoadNodesResponse to_load;
    nodestatev1::ListNodeVersionsResponse to_versions;
    nodestatev1::SaveNodeRequest got_save;
    nodestatev1::AddTreasuryRequest got_treasury;
    nodestatev1::ImportNodesRequest got_import;
    nodestatev1::RunVassalTaxesRequest got_tax;
    nodestatev1::RunVassalTaxesResponse to_tax;
    grpc::Status note(grpc::ServerContext* ctx) {
        ++calls;
        auth = auth_of(ctx);
        deadline = ctx->deadline();
        return code == grpc::StatusCode::OK ? grpc::Status::OK : grpc::Status(code, "the node state's answer");
    }
    grpc::Status LoadNodes(grpc::ServerContext* ctx, const nodestatev1::LoadNodesRequest*, nodestatev1::LoadNodesResponse* resp) override {
        const grpc::Status st = note(ctx);
        if (st.ok()) *resp = to_load;
        return st;
    }
    grpc::Status ListNodeVersions(grpc::ServerContext* ctx, const nodestatev1::ListNodeVersionsRequest*, nodestatev1::ListNodeVersionsResponse* resp) override {
        const grpc::Status st = note(ctx);
        if (st.ok()) *resp = to_versions;
        return st;
    }
    grpc::Status SaveNode(grpc::ServerContext* ctx, const nodestatev1::SaveNodeRequest* req, nodestatev1::SaveNodeResponse* resp) override {
        const grpc::Status st = note(ctx);
        got_save = *req;
        if (st.ok()) resp->set_new_version(req->expected_version() + 1);
        return st;
    }
    grpc::Status AddTreasury(grpc::ServerContext* ctx, const nodestatev1::AddTreasuryRequest* req, nodestatev1::AddTreasuryResponse* resp) override {
        const grpc::Status st = note(ctx);
        got_treasury = *req;
        if (st.ok()) {
            resp->set_new_version(9);
            resp->set_treasury(req->delta() * 10);
        }
        return st;
    }
    grpc::Status ImportNodes(grpc::ServerContext* ctx, const nodestatev1::ImportNodesRequest* req, nodestatev1::ImportNodesResponse* resp) override {
        const grpc::Status st = note(ctx);
        got_import = *req;
        if (st.ok()) resp->set_imported(req->nodes_size());
        return st;
    }
    grpc::Status RunVassalTaxes(grpc::ServerContext* ctx, const nodestatev1::RunVassalTaxesRequest* req, nodestatev1::RunVassalTaxesResponse* resp) override {
        const grpc::Status st = note(ctx);
        got_tax = *req;
        if (st.ok()) *resp = to_tax;
        return st;
    }
};

/// A node with every field of the service's form at a value of its own (no two the same), so that a field sent or read in the wrong place shows.
static svc::NodeState every_node_field() {
    svc::NodeState n;
    n.node = 108646121231993;
    n.version = 7;
    n.election_state = 3;
    n.phase_started_ms = 11;
    n.phase_ends_ms = 12;
    n.first = true;
    n.dues_disabled = true;
    n.dues_anchor_ms = 13;
    n.treasury = 14;
    n.stocked = true;
    n.buy_order_serial = 15;
    n.next_upkeep_ms = 16;
    n.next_income_ms = 17;
    n.mayor = {18, "00000000000000000000000000000a01", "Mara", 19};
    n.mayor_message = "hello";
    n.candidates = {{21, "00000000000000000000000000000b01", "Bob", 22}, {23, "00000000000000000000000000000c01", "Cy", 24}};
    n.ballots = {{{25, "00000000000000000000000000000c01", "Cy", 26}, {"00000000000000000000000000000b01", "00000000000000000000000000000a01"}}};
    n.taxes = {{"NodeTax.X", 0.5f, 29}};
    n.news = {{30, 31, "Mara", 32, 33, 34, 35}};
    n.stores = {{36, 37}};
    svc::NodeBuyOrderRow o;
    o.guid = {38, 39, 40, 41};
    o.commodity = 42;
    o.recipe = 43;
    o.reward = 44;
    o.created_ms = 45;
    o.expires_ms = 46;
    o.contribution_limit = 47;
    o.requested = 148;
    o.fulfilled = 49;
    o.reward_quantity = 50;
    o.node_cost = 51;
    o.materials = {{52, 53}, {54, 55}};
    o.given = {{"00000000000000000000000000000b01", 56, 57}};
    n.buy_orders = {o};
    svc::NodePlotRow p;
    p.plot = 58;
    p.building = 59;
    p.state = 3;
    p.phase_started_ms = 60;
    p.phase_ends_ms = 61;
    p.complete_ms = 62;
    p.built_ms = 63;
    p.given = {{64, 65}};
    p.ranks = {66, 67};
    p.exp_state = 4;
    p.exp_type = 1;
    p.exp_rank = 68;
    p.exp_started_ms = 69;
    p.exp_ends_ms = 70;
    p.exp_given = {{71, 72}};
    p.votes = {{73, true}, {74, false}};
    n.plots = {p};
    return n;
}

/// The node state service (aoc.nodestate.v1, served by the character process): every field of a node goes out of worldd and comes back as itself, the calls carry the service
/// token and their deadlines, and each gRPC answer is the status worldd treats it as (a stale save and an import into a database that holds nodes are told from the rest).
static void test_node_state_mapping(svc::GrpcServices& s, NodeStates& ns) {
    std::printf("node state (the nodes in Postgres)\n");
    const svc::NodeState rich = every_node_field();
    ns.calls = 0;
    ns.code = grpc::StatusCode::OK;
    const auto before = std::chrono::system_clock::now();
    const svc::NodeSaveResult saved = s.save_node(rich.node, 7, svc::kNodeTaxes | svc::kNodeNews, rich);
    const auto& r = ns.got_save;
    CHECK(saved.status == svc::CallStatus::Ok && saved.new_version == 8 && !saved.stale && ns.calls == 1, "SaveNode answers the new version");
    CHECK(r.node_guid() == rich.node && r.expected_version() == 7 && r.parts() == (svc::kNodeTaxes | svc::kNodeNews) && r.state().node_guid() == rich.node,
          "the request names the node, the version it was made from and the parts");
    CHECK(ns.auth == "Bearer " + kToken && ns.deadline > before && ns.deadline <= before + std::chrono::seconds(3), "the call carries the service token and a deadline");
    const auto& st = r.state();
    CHECK(st.version() == 7 && st.election_state() == 3 && st.phase_started_ms() == 11 && st.phase_ends_ms() == 12 && st.first() && st.dues_disabled() && st.dues_anchor_ms() == 13 &&
              st.treasury() == 14 && st.stocked() && st.buy_order_serial() == 15 && st.next_upkeep_ms() == 16 && st.next_income_ms() == 17,
          "the core's fields each go in their own field");
    CHECK(st.mayor().account() == 18 && st.mayor().character_id() == "00000000000000000000000000000a01" && st.mayor().name() == "Mara" && st.mayor().at_ms() == 19 && st.mayor_message() == "hello" &&
              st.candidates_size() == 2 && st.candidates(1).account() == 23 && st.candidates(1).at_ms() == 24 && st.ballots_size() == 1 && st.ballots(0).voter().account() == 25 &&
              st.ballots(0).ranked_size() == 2 && st.ballots(0).ranked(1) == "00000000000000000000000000000a01" && st.citizens_size() == 0,
          "the mayor, the candidates and the ballots do, and the citizens (the service's own) are not sent");
    CHECK(st.taxes(0).tag() == "NodeTax.X" && st.taxes(0).percent() == 0.5f && st.taxes(0).flat() == 29 && st.news(0).type() == 30 && st.news(0).at_ms() == 31 && st.news(0).mayor() == "Mara" &&
              st.news(0).plot() == 32 && st.news(0).building() == 33 && st.news(0).commission() == 34 && st.news(0).building_state() == 35 && st.stores(0).item_record_id() == 36 &&
              st.stores(0).quantity() == 37,
          "the taxes, the news and the stores do");
    const auto& o = st.buy_orders(0);
    CHECK(o.guid_a() == 38 && o.guid_b() == 39 && o.guid_c() == 40 && o.guid_d() == 41 && o.commodity() == 42 && o.recipe() == 43 && o.reward() == 44 && o.created_ms() == 45 && o.expires_ms() == 46 &&
              o.contribution_limit() == 47 && o.requested() == 148 && o.fulfilled() == 49 && o.reward_quantity() == 50 && o.node_cost() == 51 && o.materials_size() == 2 &&
              o.materials(1).item_record_id() == 54 && o.materials(1).quantity_per_unit() == 55 && o.given(0).character_id() == "00000000000000000000000000000b01" && o.given(0).units() == 56 &&
              o.given(0).since_ms() == 57,
          "a buy order's fields, its materials in order and its gifts do");
    const auto& p = st.plots(0);
    CHECK(p.plot() == 58 && p.building() == 59 && p.state() == 3 && p.phase_started_ms() == 60 && p.phase_ends_ms() == 61 && p.complete_ms() == 62 && p.built_ms() == 63 && p.given(0).item() == 64 &&
              p.given(0).quantity() == 65 && p.ranks_size() == 2 && p.ranks(1) == 67 && p.exp_state() == 4 && p.exp_type() == 1 && p.exp_rank() == 68 && p.exp_started_ms() == 69 &&
              p.exp_ends_ms() == 70 && p.exp_given(0).item() == 71 && p.exp_given(0).quantity() == 72 && p.votes_size() == 2 && p.votes(0).account() == 73 && p.votes(0).yes() && !p.votes(1).yes(),
          "a plot's fields, its gifts, ranks and votes do");

    // the whole node out through an import and back through a load is the node (the citizens come with the load only)
    const svc::NodeImportResult imported = s.import_nodes({rich});
    CHECK(imported.status == svc::CallStatus::Ok && imported.imported == 1 && !imported.not_empty && ns.got_import.nodes_size() == 1, "ImportNodes sends the nodes and answers how many");
    nodestatev1::NodeState& back = *ns.to_load.add_nodes();
    back = ns.got_import.nodes(0);
    auto* citizen = back.add_citizens();
    citizen->set_account(75);
    citizen->set_character_id("00000000000000000000000000000d01");
    citizen->set_name("Dee");
    citizen->set_at_ms(76);
    const svc::NodeLoadResult loaded = s.load_nodes();
    svc::NodeState expected = rich;
    expected.citizens = {{75, "00000000000000000000000000000d01", "Dee", 76}};
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.nodes.size() == 1 && loaded.nodes[0] == expected, "LoadNodes gives the node as it was sent, with its citizens");
    ns.to_versions.add_nodes()->set_node_guid(5);
    ns.to_versions.mutable_nodes(0)->set_version(6);
    const svc::NodeVersionsResult versions = s.list_node_versions();
    const std::pair<int64_t, int64_t> node_five_at_six(5, 6);
    CHECK(versions.status == svc::CallStatus::Ok && versions.versions.size() == 1 && versions.versions[0] == node_five_at_six, "ListNodeVersions gives the node and its version");
    const svc::NodeTreasuryResult treasury = s.add_treasury(5, -250);
    CHECK(treasury.status == svc::CallStatus::Ok && treasury.new_version == 9 && treasury.treasury == -2500 && ns.got_treasury.node_guid() == 5 && ns.got_treasury.delta() == -250,
          "AddTreasury sends the node and the delta and answers the version and the treasury");

    // the statuses: FailedPrecondition is a stale save, AlreadyExists an import into a database that holds nodes, the rest as everywhere
    ns.code = grpc::StatusCode::FAILED_PRECONDITION;
    const svc::NodeSaveResult stale = s.save_node(rich.node, 7, svc::kNodeCore, rich);
    CHECK(stale.status == svc::CallStatus::Failed && stale.stale && stale.reason == "the node state's answer", "FailedPrecondition is a stale save (and no other failure is)");
    ns.code = grpc::StatusCode::ALREADY_EXISTS;
    const svc::NodeImportResult not_empty = s.import_nodes({rich});
    CHECK(not_empty.status == svc::CallStatus::Refused && not_empty.not_empty, "AlreadyExists is an import into a database that holds nodes");
    ns.code = grpc::StatusCode::INVALID_ARGUMENT;
    const svc::NodeSaveResult refused = s.save_node(rich.node, 7, svc::kNodeCore, rich);
    CHECK(refused.status == svc::CallStatus::Refused && !refused.stale, "InvalidArgument is a refusal");
    ns.code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.save_node(rich.node, 7, svc::kNodeCore, rich).status == svc::CallStatus::NotFound && s.add_treasury(5, 1).status == svc::CallStatus::NotFound, "NotFound is NotFound");
    ns.code = grpc::StatusCode::UNAVAILABLE;
    CHECK(s.load_nodes().status == svc::CallStatus::Unavailable && s.list_node_versions().status == svc::CallStatus::Unavailable, "Unavailable is Unavailable");
    ns.code = grpc::StatusCode::UNIMPLEMENTED;
    CHECK(s.load_nodes().status == svc::CallStatus::Unsupported, "Unimplemented (a character service that keeps no node state) is Unsupported");
    ns.code = grpc::StatusCode::OK;
}

/// The vassal tax (migration 0046): the request goes out with every value in its own field, the answer comes back with each of its values, and each gRPC status is the status worldd
/// treats it as (an unreachable service is not an answer, a refusal is, and a character service that keeps none of it is Unsupported).
static void test_vassal_tax_mapping(svc::GrpcServices& s, NodeStates& ns) {
    std::printf("vassal tax (the node state service's RunVassalTaxes)\n");
    ns.calls = 0;
    ns.code = grpc::StatusCode::OK;
    nodestatev1::RunVassalTaxesResponse& answer = ns.to_tax;
    answer.Clear();
    answer.set_started(1);
    answer.set_restarted(2);
    answer.set_pulled(3);
    answer.set_removed(4);
    nodestatev1::VassalTaxState* quiet = answer.add_states();
    quiet->set_node_guid(11);
    quiet->set_lord_guid(12);
    quiet->set_due_ms(13);
    nodestatev1::VassalTaxState* paid = answer.add_states();
    paid->set_node_guid(21);
    paid->set_lord_guid(22);
    paid->set_due_ms(23);
    paid->set_due(true);
    paid->set_amount(24);
    paid->set_node_treasury(25);
    paid->set_node_version(26);
    paid->set_lord_treasury(27);
    paid->set_lord_version(28);
    svc::VassalTaxRequest request;
    request.now_ms = 1'800'000'000'000;
    request.period_ms = 2'628'288'000;
    request.rate_ppm = 100'000;
    request.links = {{7, 8}, {9, 0}};
    const auto before = std::chrono::system_clock::now();
    const svc::VassalTaxResult r = s.run_vassal_taxes(request);
    CHECK(r.status == svc::CallStatus::Ok && ns.calls == 1, "RunVassalTaxes is answered");
    CHECK(ns.got_tax.now_ms() == 1'800'000'000'000 && ns.got_tax.period_ms() == 2'628'288'000 && ns.got_tax.rate_ppm() == 100'000 && ns.got_tax.links_size() == 2 &&
              ns.got_tax.links(0).node_guid() == 7 && ns.got_tax.links(0).lord_guid() == 8 && ns.got_tax.links(1).node_guid() == 9 && ns.got_tax.links(1).lord_guid() == 0,
          "the request carries the clock, the period, the share and the links, each in its own field (a node with no lord has lord 0)");
    CHECK(ns.auth == "Bearer " + kToken && ns.deadline > before && ns.deadline <= before + std::chrono::seconds(3), "the call carries the service token and a deadline");
    CHECK(r.started == 1 && r.restarted == 2 && r.pulled == 3 && r.removed == 4 && r.states.size() == 2, "the answer's counts and its states come back");
    CHECK(r.states.size() == 2 && r.states[0].node == 11 && r.states[0].lord == 12 && r.states[0].due_ms == 13 && !r.states[0].due && r.states[0].amount == 0,
          "a vassal that was not due: its due time and nothing paid");
    CHECK(r.states.size() == 2 && r.states[1].node == 21 && r.states[1].lord == 22 && r.states[1].due_ms == 23 && r.states[1].due && r.states[1].amount == 24 && r.states[1].node_treasury == 25 &&
              r.states[1].node_version == 26 && r.states[1].lord_treasury == 27 && r.states[1].lord_version == 28,
          "a vassal that paid: the amount, both treasuries and both versions each in its own field");
    ns.code = grpc::StatusCode::INVALID_ARGUMENT;
    CHECK(s.run_vassal_taxes(request).status == svc::CallStatus::Refused, "InvalidArgument is a refusal");
    ns.code = grpc::StatusCode::UNAVAILABLE;
    CHECK(s.run_vassal_taxes(request).status == svc::CallStatus::Unavailable, "Unavailable is Unavailable");
    ns.code = grpc::StatusCode::INTERNAL;
    CHECK(s.run_vassal_taxes(request).status == svc::CallStatus::Failed, "Internal is Failed");
    ns.code = grpc::StatusCode::UNIMPLEMENTED;
    CHECK(s.run_vassal_taxes(request).status == svc::CallStatus::Unsupported, "Unimplemented (a character service that does not run the tax) is Unsupported");
    ns.code = grpc::StatusCode::OK;
}

/// Mail (migration 0027): the unread count at the login comes with the character load (GetCharacter with the items).
static void test_unread_mail_count_at_login(svc::GrpcServices& s, Characters& ch) {
    std::printf("mail unread count at login\n");
    ch.reply_unread_mail_count = 3;
    const auto loaded = s.get_character("char-a");
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.character.unread_mail_count == 3, "GetCharacter maps the unread mail count for the login");
    ch.reply_unread_mail_count = 0;
    CHECK(s.get_character("char-a").character.unread_mail_count == 0, "a character with no unread mail carries 0");
}

/// Buffs that stay through a logout (migration 0038): the kept effects ride in the one SaveInventory call with the bags (replaced whole, in the same transaction), the other calls
/// that write the bags carry none, and GetCharacter brings them back with every field.
static void test_kept_effects_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("kept effects (migration 0038)\n");
    svc::InventoryItem bag;
    bag.container = svc::ItemContainer::Backpack;
    bag.slot = 4;
    bag.item_record_id = 7001;
    bag.instance_guid = "0123456789abcdef0123456789abcdef";
    bag.quantity = 3;
    bag.quality = 4;
    bag.created_at_ms = 1'700'000'000'000ll;
    svc::SavedEffect scroll;
    scroll.effect_guid = 6064630560632275141ll;
    scroll.stacks = 1;
    scroll.end_ms = 1'800'000'900'000ll;
    scroll.duration_ms = 10'800'000;
    scroll.mods = {{109183598614140ll, 26.0}, {108986356618873ll, 0.1}};
    scroll.item_record_id = 6064630417664311553ll;
    scroll.item_quality = 1;
    svc::SavedEffect drink;
    drink.effect_guid = 6064632587121328241ll;
    drink.stacks = 2;
    drink.end_ms = 1'800'000'600'000ll;
    drink.duration_ms = 3'600'000;
    drink.next_tick_ms = 0;   // a tick due at once is not "no tick"
    drink.mods = {{6064629302956786184ll, 296.0}};
    drink.item_record_id = 6064632586725298067ll;
    drink.item_quality = 6;
    drink.pvp_force = true;
    ch.inventory_calls = 0;
    ch.auth.clear();
    const std::vector<svc::WarehouseItem> stored;
    CHECK(s.save_inventory("char-a", {bag}, {{1, 40}}, {}, {11}, stored, {scroll, drink}) == svc::CallStatus::Ok && ch.inventory_calls == 1 && ch.auth == "Bearer " + kToken,
          "save_inventory with the kept effects is one call, with the token, and answers Ok");
    const characterv1::SaveInventoryRequest& got = ch.got_inventory;
    CHECK(got.id() == "char-a" && got.items_size() == 1 && got.replace_wallet() && got.replace_known_recipes() && got.replace_warehouse() && got.replace_effects() && got.effects_size() == 2,
          "it carries the character, the bags, and the kept effects with their replace flag, in the same request");
    if (got.effects_size() == 2) {
        const auto& a = got.effects(0);
        const auto& b = got.effects(1);
        CHECK(a.effect_guid() == scroll.effect_guid && a.stacks() == 1 && a.end_ms() == scroll.end_ms && a.duration_ms() == 10'800'000 && !a.has_next_tick_ms() && a.mods_size() == 2 &&
                  a.mods(0).stat_guid() == 109183598614140ll && a.mods(0).value() == 26.0 && a.mods(1).value() == 0.1 && a.item_record_id() == scroll.item_record_id && a.item_quality() == 1 &&
                  !a.pvp_force(),
              "the scroll's row: the record, the stacks, the end and the length, no tick, the two mods exactly, the item and its quality");
        CHECK(b.effect_guid() == drink.effect_guid && b.stacks() == 2 && b.has_next_tick_ms() && b.next_tick_ms() == 0 && b.mods_size() == 1 && b.mods(0).value() == 296.0 &&
                  b.item_quality() == 6 && b.pvp_force(),
              "the drink's row: a tick due at once is carried as 0, not left out, and the pvp flag goes");
    }
    CHECK(s.save_inventory("char-a", {bag}, {{1, 40}}, {}, {11}, stored, {}) == svc::CallStatus::Ok && ch.got_inventory.replace_effects() && ch.got_inventory.effects_size() == 0,
          "an empty list is sent with the flag (it removes the character's rows: the buffs ended)");
    CHECK(s.save_inventory("char-a", {bag}, {{1, 40}}, {}, {11}, stored) == svc::CallStatus::Ok && !ch.got_inventory.replace_effects() && ch.got_inventory.effects_size() == 0,
          "the call without the effects leaves them alone (no flag)");
    ch.inventory_code = grpc::StatusCode::INVALID_ARGUMENT;
    CHECK(s.save_inventory("char-a", {bag}, {{1, 40}}, {}, {11}, stored, {scroll}) == svc::CallStatus::Refused, "a refusal of the bags or the effects is a refusal");
    ch.inventory_code = grpc::StatusCode::UNIMPLEMENTED;
    CHECK(s.save_inventory("char-a", {bag}, {{1, 40}}, {}, {11}, stored, {scroll}) == svc::CallStatus::Unsupported, "a store that keeps no effects is Unsupported");
    ch.inventory_code = grpc::StatusCode::OK;
    // the claim and the Marketplace save write the bags and leave the effects alone
    ch.claim_code = grpc::StatusCode::OK;
    s.claim_mail_items("char-a", {{"11111111222222223333333344444444", bag.instance_guid}}, {bag}, {{1, 40}}, {}, {}, {});
    CHECK(!ch.got_claim.inventory().replace_effects() && ch.got_claim.inventory().effects_size() == 0, "a mail claim carries no kept effect and no flag");
    // the load
    ch.reply_effects = {scroll, drink};
    const auto loaded = s.get_character("char-a");
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.character.effects.size() == 2 && loaded.character.effects[0] == scroll && loaded.character.effects[1] == drink,
          "GetCharacter maps the kept effects back, every field, in order (a tick of 0 stays 0, and none stays none)");
    ch.reply_effects.clear();
    CHECK(s.get_character("char-a").character.effects.empty(), "a character with none carries none");
}

/// Storage clerks, jobs for bought tabs (migration 0041): the job of a material tab rides on the tab's own row (a row that holds no item) in every call that carries the warehouse, and
/// GetCharacter brings it back with the bought container.
static void test_tab_job_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("the job of a bought tab (migration 0041)\n");
    constexpr int64_t kMining = 6064632287122489388ll, kGeneral = 6064632287053611020ll;
    svc::InventoryItem bag;
    bag.container = svc::ItemContainer::Backpack;
    bag.slot = 4;
    bag.item_record_id = 7001;
    bag.instance_guid = "0123456789abcdef0123456789abcdef";
    bag.quantity = 3;
    bag.quality = 4;
    bag.created_at_ms = 1'700'000'000'000ll;
    svc::WarehouseItem chunk;
    chunk.area = "Items";
    chunk.container_guid = 6064631901618372609ll;
    chunk.container_only = true;
    svc::WarehouseItem mining;
    mining.area = "Materials";
    mining.node_guid = 108646121231993ll;
    mining.container_guid = 6064631901460365316ll;
    mining.container_only = true;
    mining.specialization_guid = kMining;
    svc::WarehouseItem plain = mining;
    plain.container_guid = 6064631901547462661ll;
    plain.specialization_guid = 0;
    svc::WarehouseItem coal;
    coal.area = "Materials";
    coal.node_guid = 108646121231993ll;
    coal.container_guid = 6064631901460365316ll;
    coal.item.slot = 3;
    coal.item.item_record_id = 109162169652923ll;
    coal.item.instance_guid = "00112233445566778899aabbccddeeff";
    coal.item.quantity = 7;
    coal.item.quality = 1;
    coal.specialization_guid = kMining;   // (an item row names no job: nothing of it goes out)
    ch.inventory_calls = 0;
    CHECK(s.save_inventory("char-a", {bag}, {{1, 40}}, {}, {11}, {coal, chunk, mining, plain}, {}) == svc::CallStatus::Ok && ch.inventory_calls == 1, "a save with the tabs is one call");
    const characterv1::SaveInventoryRequest& got = ch.got_inventory;
    CHECK(got.warehouse_items_size() == 4 && !got.warehouse_items(0).container_only() && got.warehouse_items(0).specialization_guid() == 0 && got.warehouse_items(0).quantity() == 7,
          "an item row goes as it was and carries no job");
    CHECK(got.warehouse_items(1).container_only() && got.warehouse_items(1).specialization_guid() == 0, "a bought chunk goes with no job");
    CHECK(got.warehouse_items(2).container_only() && got.warehouse_items(2).area() == "Materials" && got.warehouse_items(2).container_guid() == mining.container_guid &&
              got.warehouse_items(2).specialization_guid() == kMining,
          "a bought tab goes with its job");
    CHECK(got.warehouse_items(3).container_only() && got.warehouse_items(3).container_guid() == plain.container_guid && got.warehouse_items(3).specialization_guid() == 0,
          "and a bought tab that has none goes with none");
    // the calls that replace the warehouse beside the bags carry the job the same way
    const svc::Citizenship none;
    CHECK(s.save_inventory_and_citizenship("char-a", {bag}, {{1, 40}}, {}, {11}, {chunk, mining}, none).status == svc::CallStatus::Ok && ch.got_citizenship_save.warehouse_items_size() == 2 &&
              ch.got_citizenship_save.warehouse_items(1).specialization_guid() == kMining,
          "a save with the citizenship carries the job of the tab");
    // the load
    svc::WarehouseContainer a, b, c3;
    a.area = "Items";
    a.container_guid = chunk.container_guid;
    b.area = "Materials";
    b.node_guid = mining.node_guid;
    b.container_guid = mining.container_guid;
    b.specialization_guid = kMining;
    c3 = b;
    c3.node_guid = 108646610851452ll;
    c3.specialization_guid = kGeneral;
    ch.reply_containers = {a, b, c3};
    const auto loaded = s.get_character("char-a");
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.character.warehouse_containers.size() == 3 && loaded.character.warehouse_containers[0] == a &&
              loaded.character.warehouse_containers[1] == b && loaded.character.warehouse_containers[2] == c3,
          "GetCharacter maps the bought containers back, in order, each tab with its job");
    CHECK(loaded.character.warehouse_containers[1].specialization_guid == kMining && loaded.character.warehouse_containers[2].specialization_guid == kGeneral &&
              loaded.character.warehouse_containers[0].specialization_guid == 0,
          "the same tab of two towns keeps a job of its own");
    ch.reply_containers.clear();
    CHECK(s.get_character("char-a").character.warehouse_containers.empty(), "a character with none carries none");
}

/// Storage clerks, jobs for the free base tab (migration 0041): the free tab's job rides on a row of its own (container_only and free_tab, which a bought container's row never has) in every
/// call that carries the warehouse, and GetCharacter brings it back in a list of its own, never among the bought containers.
static void test_free_tab_job_mapping(svc::GrpcServices& s, Characters& ch) {
    std::printf("the job of a free tab (migration 0041)\n");
    constexpr int64_t kMining = 6064632287122489388ll, kFishing = 6064632287152963634ll;
    svc::InventoryItem bag;
    bag.container = svc::ItemContainer::Backpack;
    bag.slot = 4;
    bag.item_record_id = 7001;
    bag.instance_guid = "0123456789abcdef0123456789abcdef";
    bag.quantity = 3;
    bag.quality = 4;
    bag.created_at_ms = 1'700'000'000'000ll;
    svc::WarehouseItem bought;   // a bought tab, with a job
    bought.area = "Materials";
    bought.node_guid = 108646121231993ll;
    bought.container_guid = 6064631901460365316ll;
    bought.container_only = true;
    bought.specialization_guid = kMining;
    svc::WarehouseItem free_tab = bought;   // Joeva's free base tab: Mining
    free_tab.container_guid = 6064631957531525120ll;
    free_tab.free_tab = true;
    svc::WarehouseItem other_free = free_tab;   // Halcyon's: Fishing
    other_free.node_guid = 108646610851452ll;
    other_free.specialization_guid = kFishing;
    ch.inventory_calls = 0;
    CHECK(s.save_inventory("char-a", {bag}, {{1, 40}}, {}, {11}, {bought, free_tab, other_free}, {}) == svc::CallStatus::Ok && ch.inventory_calls == 1, "a save with the free tabs' jobs is one call");
    const characterv1::SaveInventoryRequest& got = ch.got_inventory;
    CHECK(got.warehouse_items_size() == 3 && got.warehouse_items(0).container_only() && !got.warehouse_items(0).free_tab() && got.warehouse_items(0).specialization_guid() == kMining,
          "a bought tab goes as a container with its job and no free-tab flag");
    CHECK(got.warehouse_items(1).container_only() && got.warehouse_items(1).free_tab() && got.warehouse_items(1).area() == "Materials" && got.warehouse_items(1).node_guid() == free_tab.node_guid &&
              got.warehouse_items(1).container_guid() == free_tab.container_guid && got.warehouse_items(1).specialization_guid() == kMining &&
              got.warehouse_items(2).free_tab() && got.warehouse_items(2).node_guid() == other_free.node_guid && got.warehouse_items(2).specialization_guid() == kFishing,
          "a free tab's job goes on a row of its own with the flag, the town, the tab and the job");
    const svc::Citizenship none;
    CHECK(s.save_inventory_and_citizenship("char-a", {bag}, {{1, 40}}, {}, {11}, {free_tab}, none).status == svc::CallStatus::Ok && ch.got_citizenship_save.warehouse_items_size() == 1 &&
              ch.got_citizenship_save.warehouse_items(0).free_tab() && ch.got_citizenship_save.warehouse_items(0).specialization_guid() == kMining,
          "a save with the citizenship carries it the same way");
    // the load: its own list
    svc::WarehouseContainer container;
    container.area = "Materials";
    container.node_guid = bought.node_guid;
    container.container_guid = bought.container_guid;
    container.specialization_guid = kMining;
    svc::WarehouseFreeTabJob a, b;
    a.node_guid = free_tab.node_guid;
    a.container_guid = free_tab.container_guid;
    a.specialization_guid = kMining;
    b = a;
    b.node_guid = other_free.node_guid;
    b.specialization_guid = kFishing;
    ch.reply_containers = {container};
    ch.reply_free_jobs = {a, b};
    const auto loaded = s.get_character("char-a");
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.character.warehouse_free_tab_jobs.size() == 2 && loaded.character.warehouse_free_tab_jobs[0] == a && loaded.character.warehouse_free_tab_jobs[1] == b,
          "GetCharacter maps the free tabs' jobs back, in order, each with its town, tab and job");
    CHECK(loaded.character.warehouse_containers.size() == 1 && loaded.character.warehouse_containers[0] == container,
          "and the free tabs are not among the bought containers");
    ch.reply_containers.clear();
    ch.reply_free_jobs.clear();
    const auto none_left = s.get_character("char-a");
    CHECK(none_left.character.warehouse_free_tab_jobs.empty() && none_left.character.warehouse_containers.empty(), "a character with none carries none");
}

int main() {
    Gateway gw;
    Characters ch;
    Mesh mesh;
    NodeStates node_states;
    int port = 0;
    grpc::ServerBuilder b;
    b.AddListeningPort("127.0.0.1:0", grpc::InsecureServerCredentials(), &port);
    b.RegisterService(&gw);
    b.RegisterService(&ch);
    b.RegisterService(&mesh);
    b.RegisterService(&node_states);
    auto server = b.BuildAndStart();
    CHECK(server && port > 0, "fake services listen");
    if (!server) return 1;
    const std::string addr = "127.0.0.1:" + std::to_string(port);
    svc::GrpcServices s({addr, addr, addr}, kToken, std::chrono::seconds(2));

    std::printf("gateway\n");
    const auto before = std::chrono::system_clock::now();
    auto r = s.redeem_ticket("0123456789abcdef0123456789abcdef", "bbec5c86eb101fe5f38c87f0fa22e7d0", 7);
    CHECK(r.status == svc::CallStatus::Ok && r.account_id == 3 && r.character_id == "bbec5c86eb101fe5f38c87f0fa22e7d0",
          "RedeemTicket returns the account and character");
    CHECK(gw.auth == "Bearer " + kToken, "the call carries the service token");
    CHECK(gw.ticket == "0123456789abcdef0123456789abcdef" && gw.server == 7, "ticket and server id are sent");
    CHECK(gw.deadline > before && gw.deadline <= before + std::chrono::seconds(3), "the call has a 2 s deadline");
    gw.code = grpc::StatusCode::PERMISSION_DENIED;
    CHECK(s.redeem_ticket("x", "y", 7).status == svc::CallStatus::Refused, "PermissionDenied -> Refused");
    gw.code = grpc::StatusCode::ALREADY_EXISTS;
    CHECK(s.redeem_ticket("x", "y", 7).status == svc::CallStatus::Refused, "AlreadyExists (a guild name another guild has) -> Refused");
    gw.code = grpc::StatusCode::UNAUTHENTICATED;
    CHECK(s.redeem_ticket("x", "y", 7).status == svc::CallStatus::Failed,
          "Unauthenticated (a wrong service token) -> Failed");
// C-O-A x Cyb

    std::printf("character\n");
    auto c = s.get_character("bbec5c86eb101fe5f38c87f0fa22e7d0");
    CHECK(c.status == svc::CallStatus::Ok && c.character.name == "cyb" && c.character.account_id == 3 &&
          c.character.race_id == 6 && c.character.gender_id == 1 && c.character.class_id == 7 && c.character.archetype_id == 17754 &&
          c.character.class_name == "Bard" && c.character.level == 5 && c.character.last_region == "Riverlands",
          "GetCharacter maps the record");
    CHECK(c.character.has_position && c.character.position.x == 1.5 && c.character.position.y == -2.5 &&
          c.character.position.yaw == 90.0f,
          "with its position");
    ch.with_position = false;
    CHECK(!s.get_character("x").character.has_position, "no position until the first save");
    ch.code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.get_character("x").status == svc::CallStatus::NotFound, "NotFound -> NotFound");
    CHECK(ch.auth == "Bearer " + kToken, "it carries the token too");

    std::printf("professions (Gathering stage 2)\n");
    ch.code = grpc::StatusCode::OK;
    CHECK(s.get_character("x").character.professions.empty(), "a character record with no professions maps to none");
    ch.reply_professions = {{108752769996425, 2, 25, 250000}, {108752769996426, 0, 9, 32400}};
    {
        const auto pc = s.get_character("x");
        CHECK(pc.status == svc::CallStatus::Ok && pc.character.professions.size() == 2 &&
                  pc.character.professions[0] == (svc::ProfessionState{108752769996425, 2, 25, 250000}) &&
                  pc.character.professions[1] == (svc::ProfessionState{108752769996426, 0, 9, 32400}),
              "GetCharacter maps the professions: guid, certification tier, level and XP, in order");
    }
    {
        svc::Progress p;
        p.level = 12;
        p.professions = {{108752769996425, 3, 40, 640000}, {108752770061963, 1, 11, 48400}};
        CHECK(s.save_progress("bbec5c86eb101fe5f38c87f0fa22e7d0", p) == svc::CallStatus::Ok && ch.progress_calls == 1 && ch.got_level == 12 &&
                  ch.got_professions.size() == 2 && ch.got_professions[0].guid == 108752769996425 && ch.got_professions[0].tier == 3 &&
                  ch.got_professions[0].level == 40 && ch.got_professions[0].xp == 640000 && ch.got_professions[1].guid == 108752770061963 &&
                  ch.got_professions[1].tier == 1 && ch.got_professions[1].level == 11 && ch.got_professions[1].xp == 48400,
              "SaveProgress sends the professions, each with its tier, level and XP");
        svc::Progress none;
        none.level = 3;
        CHECK(s.save_progress("x", none) == svc::CallStatus::Ok && ch.got_professions.empty(), "a save without professions sends none");
        svc::Progress a = p, b = p;
        CHECK(a == b, "equal progress with equal professions");
        b.professions[1].xp += 1;
        CHECK(!(a == b), "progress that differs in a profession's XP is not equal (the saver skips a save only when nothing changed)");
    }
    ch.reply_professions.clear();
    ch.progress_calls = 0;

    std::printf("ignored names (social step 6)\n");
    CHECK(s.get_character("x").character.ignored_character_names.empty() && s.get_character("x").character.ignored_guild_names.empty(),
          "a character record with no ignored names maps to none");
    const std::vector<std::string> players = {"Brannoc", "Mirelle", "Tavish"}, guilds = {"Sandal Makers"};
    ch.reply_ignored_characters = players;
    ch.reply_ignored_guilds = guilds;
    {
        const auto ic = s.get_character("x");
        CHECK(ic.status == svc::CallStatus::Ok && ic.character.ignored_character_names == players && ic.character.ignored_guild_names == guilds,
              "GetCharacter maps the ignored players and guilds, each list in order");
    }
    {
        svc::Progress p;
        p.level = 3;
        p.replace_ignored_names = true;
        p.ignored_character_names = players;
        p.ignored_guild_names = guilds;
        CHECK(s.save_progress("x", p) == svc::CallStatus::Ok && ch.got_replace_ignored && ch.got_ignored_characters == players && ch.got_ignored_guilds == guilds,
              "SaveProgress sends replace_ignored_names and both lists, each in order");
        svc::Progress none;
        none.level = 3;
        CHECK(s.save_progress("x", none) == svc::CallStatus::Ok && !ch.got_replace_ignored && ch.got_ignored_characters.empty() && ch.got_ignored_guilds.empty(),
              "a save that does not replace the names sends neither the flag nor a name");
        svc::Progress emptied;
        emptied.replace_ignored_names = true;
        CHECK(s.save_progress("x", emptied) == svc::CallStatus::Ok && ch.got_replace_ignored && ch.got_ignored_characters.empty() && ch.got_ignored_guilds.empty(),
              "an empty replacement sends the flag alone");
        svc::Progress a = p, b = p;
        CHECK(a == b, "equal progress with equal ignored names");
        b.ignored_character_names.push_back("Dorrin");
        CHECK(!(a == b), "progress that differs in an ignored player is not equal (the saver skips a save only when nothing changed)");
        b = p;
        b.ignored_guild_names.clear();
        CHECK(!(a == b), "progress that differs in an ignored guild is not equal");
        b = p;
        b.replace_ignored_names = false;
        CHECK(!(a == b), "progress that differs in replace_ignored_names is not equal");
    }
    ch.reply_ignored_characters.clear();
    ch.reply_ignored_guilds.clear();
    ch.progress_calls = 0;

    test_friends_mapping(s, ch);
    test_name_lookup(s, ch);
    test_mail_mapping(s, ch);
    test_mail_claim_mapping(s, ch);
    test_unread_mail_count_at_login(s, ch);
    test_citizenship_save_mapping(s, ch);
    test_node_action_mapping(s, ch);
    test_node_state_mapping(s, node_states);
    test_vassal_tax_mapping(s, node_states);
    test_market_mapping(s, ch);
    test_kept_effects_mapping(s, ch);
    test_tab_job_mapping(s, ch);
    test_free_tab_job_mapping(s, ch);

    std::printf("world crates (migration 0043)\n");
    {
        svc::DropWorldCrateRequest drop_req;
        drop_req.character_id = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        drop_req.crate.crate_guid = "11111111111111111111111111111111";
        drop_req.crate.item_record_id = 6064631958674472962ll;
        drop_req.crate.crate_record_id = 6064630928155803648ll;
        drop_req.crate.quality = 25;
        drop_req.crate.durability = 100.0f;
        drop_req.crate.created_at_ms = 1771000000000ll;
        drop_req.crate.origin_node_id = 6064630123456789000ll;
        drop_req.crate.dropper_character_id = drop_req.character_id;
        drop_req.crate.dropper_guid = drop_req.character_id;
        drop_req.crate.x = 123.5;
        drop_req.crate.y = -456.25;
        drop_req.crate.z = 78.75;
        drop_req.crate.yaw = 90.5f;
        drop_req.crate.dropped_at_ms = 1772000000000ll;
        drop_req.crate.public_at_ms = 1772000010000ll;
        drop_req.crate.expires_at_ms = 1772216000000ll;
        drop_req.bags.replace_effects = true;
        ch.crate_drop_replayed = true;
        const auto dr = s.drop_world_crate(drop_req);
        CHECK(dr.status == svc::CallStatus::Ok && dr.replayed && ch.got_drop_char == drop_req.character_id &&
                  ch.got_drop_crate.crate_guid() == drop_req.crate.crate_guid &&
                  ch.got_drop_crate.crate_record_id() == drop_req.crate.crate_record_id &&
                  ch.got_drop_crate.public_at_ms() == drop_req.crate.public_at_ms &&
                  ch.got_drop_replace_effects,
              "DropWorldCrate maps crate fields, effects flag, and replayed response");

        svc::PickupWorldCrateRequest pickup_req;
        pickup_req.character_id = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
        pickup_req.crate_guid = drop_req.crate.crate_guid;
        pickup_req.now_ms = 1772000015000ll;
        ch.crate_pickup_outcome = characterv1::WORLD_CRATE_PICKUP_OUTCOME_OK;
        const auto pr = s.pickup_world_crate(pickup_req);
        CHECK(pr.status == svc::CallStatus::Ok && pr.outcome == svc::WorldCratePickupOutcome::Ok &&
                  pr.crate.crate_guid == drop_req.crate.crate_guid &&
                  pr.crate.quality == 25 && ch.got_pickup_now_ms == 1772000015000ll,
              "PickupWorldCrate maps OK outcome and preserved crate fields");

        ch.crate_pickup_outcome = characterv1::WORLD_CRATE_PICKUP_OUTCOME_LOCKED_TO_DROPPER;
        CHECK(s.pickup_world_crate(pickup_req).outcome == svc::WorldCratePickupOutcome::LockedToDropper,
              "PickupWorldCrate maps LOCKED_TO_DROPPER outcome");

        ch.reply_world_crates = {ch.got_drop_crate};
        const auto lr = s.list_world_crates(1772000005000ll);
        CHECK(lr.status == svc::CallStatus::Ok && lr.crates.size() == 1 &&
                  lr.crates[0].crate_guid == drop_req.crate.crate_guid && ch.got_list_now_ms == 1772000005000ll,
              "ListWorldCrates maps active crates and timestamp");

        ch.reply_expired_crates = {drop_req.crate.crate_guid};
        const auto er = s.expire_world_crates(1772216000001ll);
        CHECK(er.status == svc::CallStatus::Ok && er.expired_crate_guids.size() == 1 &&
                  er.expired_crate_guids[0] == drop_req.crate.crate_guid && ch.got_expire_now_ms == 1772216000001ll,
              "ExpireWorldCrates maps expired crate guids and timestamp");

        ch.crate_code = grpc::StatusCode::UNAVAILABLE;
        CHECK(s.drop_world_crate(drop_req).status == svc::CallStatus::Unavailable, "DropWorldCrate Unavailable -> Unavailable");
        ch.crate_code = grpc::StatusCode::OK;
    }

    std::printf("guild wars (migration 0047)\n");
    {
        svc::DeclareGuildWarRequest dreq;
        dreq.character_id = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
        dreq.war.war_guid = "99990000000000000000000000000001";
        dreq.war.war_record_id = 6064634127369637112ll;
        dreq.war.war_type = 1;
        dreq.war.declaring_guild_id = "11111111111111111111111111111111";
        dreq.war.target_guild_id = "22222222222222222222222222222222";
        dreq.war.declaring_guild_name = "Alpha";
        dreq.war.target_guild_name = "Beta";
        dreq.war.current_phase = 0;
        dreq.war.date_started_ms = 1771500000000ll;
        dreq.war.date_phase_started_ms = 1771500000000ll;
        dreq.war.phase_duration_ms = 300000ll;
        dreq.war.kill_cap = 100;
        dreq.consumed_at_ms = 1771500000000ll;
        dreq.charge_recovery_ms = 86400000ll;
        dreq.max_charges = 3;
        dreq.max_active_wars = 3;
        dreq.update_inventory = true;
        dreq.bags.replace_effects = true;
        ch.war_replayed = true;
        const auto dres = s.declare_guild_war(dreq);
        CHECK(dres.status == svc::CallStatus::Ok && dres.replayed && dres.war == dreq.war &&
                  ch.got_war_declare.character_id() == dreq.character_id &&
                  ch.got_war_declare.update_inventory() && ch.got_war_declare.inventory().replace_effects(),
              "DeclareGuildWar maps war state, bags, token, and replayed flag");

        ch.war_code = grpc::StatusCode::FAILED_PRECONDITION;
        ch.war_err = "declaration charges exhausted";
        const auto dres_cap = s.declare_guild_war(dreq);
        CHECK(dres_cap.status == svc::CallStatus::Refused &&
                  dres_cap.refusal == svc::DeclareGuildWarRefusal::ChargesExhausted,
              "DeclareGuildWar maps charges exhausted refusal");

        ch.war_err = "active war cap reached";
        CHECK(s.declare_guild_war(dreq).refusal == svc::DeclareGuildWarRefusal::ActiveCap,
              "DeclareGuildWar maps active war cap refusal");

        ch.war_code = grpc::StatusCode::ALREADY_EXISTS;
        CHECK(s.declare_guild_war(dreq).refusal == svc::DeclareGuildWarRefusal::AlreadyActive,
              "DeclareGuildWar maps ALREADY_EXISTS -> AlreadyActive");

        ch.war_code = grpc::StatusCode::OK;

        svc::UpdateGuildWarStateRequest ureq;
        ureq.war_guid = dreq.war.war_guid;
        ureq.current_phase = 1;
        ureq.date_phase_started_ms = 1771500300000ll;
        ureq.phase_duration_ms = 7200000ll;
        ureq.declaring_score = 3;
        ureq.target_score = 1;
        const auto ures = s.update_guild_war_state(ureq);
        CHECK(ures.status == svc::CallStatus::Ok && ures.updated && ch.got_war_state.current_phase() == 1 &&
                  ch.got_war_state.phase_duration_ms() == 7200000ll,
              "UpdateGuildWarState maps phase transition and scores");

        svc::FlushGuildWarStatsRequest sreq;
        sreq.war_guid = dreq.war.war_guid;
        sreq.declaring_score = 5;
        sreq.declaring_phase_score = 5;
        sreq.stats.push_back({dreq.war.war_guid, dreq.character_id, dreq.war.declaring_guild_id, "Hero",
                              5, 1, 2, 12500, 3200, 900, 5});
        const auto sres = s.flush_guild_war_stats(sreq);
        CHECK(sres.status == svc::CallStatus::Ok && sres.updated && ch.got_war_flush.stats_size() == 1 &&
                  ch.got_war_flush.stats(0).damage_done() == 12500 &&
                  ch.got_war_flush.stats(0).victory_points() == 5,
              "FlushGuildWarStats maps player combat stats and scores");

        svc::FinishGuildWarRequest freq;
        freq.war_guid = dreq.war.war_guid;
        freq.end_reason = 4;
        freq.date_ended_ms = 1771500600000ll;
        freq.surrendering_guild_id = dreq.war.declaring_guild_id;
        freq.declaring_score = 5;
        freq.target_score = 2;
        freq.final_stats = sreq.stats;
        const auto fres = s.finish_guild_war(freq);
        CHECK(fres.status == svc::CallStatus::Ok && fres.transitioned &&
                  fres.war.winner_guild_id == dreq.war.target_guild_id &&
                  ch.got_war_finish.end_reason() == 4 && ch.got_war_finish.final_stats_size() == 1,
              "FinishGuildWar maps surrender, final stats, and winner");

        ch.reply_war_list = characterv1::ListGuildWarsResponse{};
        auto* lw = ch.reply_war_list.add_wars();
        lw->set_war_guid(dreq.war.war_guid);
        lw->set_war_record_id(dreq.war.war_record_id);
        lw->set_declaring_guild_id(dreq.war.declaring_guild_id);
        lw->set_target_guild_id(dreq.war.target_guild_id);
        auto* lc = ch.reply_war_list.add_charges();
        lc->set_guild_id(dreq.war.declaring_guild_id);
        lc->set_consumed_at_ms(dreq.consumed_at_ms);
        lc->set_war_guid(dreq.war.war_guid);
        auto* ls = ch.reply_war_list.add_player_stats();
        ls->set_war_guid(dreq.war.war_guid);
        ls->set_character_id(dreq.character_id);
        ls->set_victory_points(5);
        auto* lo = ch.reply_war_list.add_org_stats();
        lo->set_guild_id(dreq.war.target_guild_id);
        lo->set_guild_name("Beta");
        lo->set_wins(1);
        ch.reply_war_list.add_missing_guild_ids("33333333333333333333333333333333");
        const auto lres = s.list_guild_wars(1771500700000ll, 86400000ll, dreq.war.declaring_guild_id, true);
        CHECK(lres.status == svc::CallStatus::Ok && lres.wars.size() == 1 && lres.charges.size() == 1 &&
                  lres.player_stats.size() == 1 && lres.org_stats.size() == 1 &&
                  lres.org_stats[0].wins == 1 && lres.missing_guild_ids.size() == 1 &&
                  ch.got_war_list.include_history(),
              "ListGuildWars maps wars, rolling charges, player stats, org stats, and missing guild IDs");

        ch.war_code = grpc::StatusCode::UNIMPLEMENTED;
        CHECK(s.list_guild_wars(1771500700000ll).status == svc::CallStatus::Unsupported,
              "ListGuildWars Unimplemented -> Unsupported");
        ch.war_code = grpc::StatusCode::OK;

        // S3: history pagination, player stats, org leaderboard, charge removal
        ch.reply_war_history = characterv1::ListGuildWarHistoryResponse{};
        auto* hw = ch.reply_war_history.add_wars();
        hw->set_war_guid(dreq.war.war_guid);
        hw->set_war_record_id(dreq.war.war_record_id);
        hw->set_war_type(1);
        hw->set_declaring_guild_id(dreq.war.declaring_guild_id);
        hw->set_target_guild_id(dreq.war.target_guild_id);
        hw->set_declaring_guild_name("Alpha");
        hw->set_target_guild_name("Beta");
        hw->set_end_reason(3);
        hw->set_date_ended_ms(1771500900000ll);
        hw->set_winner_guild_id(dreq.war.declaring_guild_id);
        ch.reply_war_history.set_total_count(14);
        svc::ListGuildWarHistoryRequest hreq;
        hreq.guild_id = dreq.war.declaring_guild_id;
        hreq.war_type = 1;
        hreq.limit = 10;
        hreq.offset = 10;
        const auto hres = s.list_guild_war_history(hreq);
        CHECK(hres.status == svc::CallStatus::Ok && hres.total_count == 14 && hres.wars.size() == 1 &&
                  hres.wars[0].war_guid == dreq.war.war_guid && hres.wars[0].end_reason == 3 &&
                  ch.got_war_history.guild_id() == hreq.guild_id && ch.got_war_history.limit() == 10 &&
                  ch.got_war_history.offset() == 10,
              "ListGuildWarHistory maps pagination request, history rows, and total_count");

        ch.reply_war_player_stats = characterv1::GetGuildWarPlayerStatsResponse{};
        ch.reply_war_player_stats.set_found(true);
        auto* ps = ch.reply_war_player_stats.mutable_stats();
        ps->set_war_guid(dreq.war.war_guid);
        ps->set_character_id(dreq.character_id);
        ps->set_guild_id(dreq.war.declaring_guild_id);
        ps->set_character_name("Hero");
        ps->set_killing_blows(7);
        ps->set_deaths(2);
        ps->set_assists(4);
        ps->set_damage_done(55000);
        ps->set_damage_taken(12000);
        ps->set_healing_done(8800);
        ps->set_victory_points(7);
        const auto psres = s.get_guild_war_player_stats(dreq.war.war_guid, dreq.character_id);
        CHECK(psres.status == svc::CallStatus::Ok && psres.found &&
                  psres.stats.killing_blows == 7 && psres.stats.assists == 4 && psres.stats.deaths == 2 &&
                  psres.stats.damage_done == 55000 && psres.stats.damage_taken == 12000 &&
                  psres.stats.healing_done == 8800 && psres.stats.victory_points == 7 &&
                  ch.got_war_player_stats.war_guid() == dreq.war.war_guid &&
                  ch.got_war_player_stats.character_id() == dreq.character_id,
              "GetGuildWarPlayerStats maps all 7 combat counters");
        ch.reply_war_player_stats = characterv1::GetGuildWarPlayerStatsResponse{};
        ch.reply_war_player_stats.set_found(false);
        const auto psmiss = s.get_guild_war_player_stats(dreq.war.war_guid, "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
        CHECK(psmiss.status == svc::CallStatus::Ok && !psmiss.found,
              "GetGuildWarPlayerStats maps clean miss");

        ch.reply_war_org_stats = characterv1::ListGuildOrgWarStatsResponse{};
        auto* os = ch.reply_war_org_stats.add_stats();
        os->set_guild_id(dreq.war.declaring_guild_id);
        os->set_guild_name("Alpha");
        os->set_wins(3);
        os->set_losses(1);
        os->set_ties(2);
        const auto osres = s.list_guild_org_war_stats(1, 200);
        CHECK(osres.status == svc::CallStatus::Ok && osres.stats.size() == 1 &&
                  osres.stats[0].guild_name == "Alpha" && osres.stats[0].wins == 3 &&
                  osres.stats[0].losses == 1 && osres.stats[0].ties == 2 &&
                  ch.got_war_org_stats.war_type() == 1 && ch.got_war_org_stats.limit() == 200,
              "ListGuildOrgWarStats maps leaderboard entries and limit");

        ch.reply_war_remove_charges = characterv1::RemoveGuildWarChargesResponse{};
        ch.reply_war_remove_charges.set_removed_count(2);
        auto* remc = ch.reply_war_remove_charges.add_remaining_charges();
        remc->set_guild_id(dreq.war.declaring_guild_id);
        remc->set_consumed_at_ms(1771500950000ll);
        remc->set_war_guid(dreq.war.war_guid);
        svc::RemoveGuildWarChargesRequest rreq;
        rreq.guild_id = dreq.war.declaring_guild_id;
        rreq.count = 2;
        rreq.now_ms = 1771501000000ll;
        rreq.charge_recovery_ms = 86400000ll;
        const auto rres = s.remove_guild_war_charges(rreq);
        CHECK(rres.status == svc::CallStatus::Ok && rres.removed_count == 2 &&
                  rres.remaining_charges.size() == 1 &&
                  rres.remaining_charges[0].consumed_at_ms == 1771500950000ll &&
                  ch.got_war_remove_charges.guild_id() == rreq.guild_id &&
                  ch.got_war_remove_charges.count() == 2,
              "RemoveGuildWarCharges maps removed count and remaining active charges");

        ch.war_code = grpc::StatusCode::INVALID_ARGUMENT;
        CHECK(s.list_guild_war_history(hreq).status == svc::CallStatus::Refused &&
                  s.get_guild_war_player_stats(dreq.war.war_guid, dreq.character_id).status == svc::CallStatus::Refused &&
                  s.list_guild_org_war_stats(1, 50).status == svc::CallStatus::Refused &&
                  s.remove_guild_war_charges(rreq).status == svc::CallStatus::Refused,
              "S3 guild war RPCs map InvalidArgument -> Refused");
        ch.war_code = grpc::StatusCode::UNAVAILABLE;
        CHECK(s.list_guild_war_history(hreq).status == svc::CallStatus::Unavailable &&
                  s.remove_guild_war_charges(rreq).status == svc::CallStatus::Unavailable,
              "S3 guild war RPCs map Unavailable -> Unavailable");
        ch.war_code = grpc::StatusCode::UNIMPLEMENTED;
        CHECK(s.list_guild_war_history(hreq).status == svc::CallStatus::Unsupported &&
                  s.get_guild_war_player_stats(dreq.war.war_guid, dreq.character_id).status == svc::CallStatus::Unsupported &&
                  s.list_guild_org_war_stats(1, 50).status == svc::CallStatus::Unsupported &&
                  s.remove_guild_war_charges(rreq).status == svc::CallStatus::Unsupported,
              "S3 guild war RPCs map Unimplemented -> Unsupported");
        ch.war_code = grpc::StatusCode::OK;
    }

    std::printf("save_position (plan A6)\n");
    ch.auth.clear();
    CHECK(s.save_position("bbec5c86eb101fe5f38c87f0fa22e7d0", {-777664.5, 616578.6875, 15952.0498046875, 90.9f}) == svc::CallStatus::Ok,
          "SaveCharacterState with a position: Ok");
    CHECK(ch.saved.calls == 1 && ch.saved.id == "bbec5c86eb101fe5f38c87f0fa22e7d0" && ch.saved.has_position && ch.saved.x == -777664.5 &&
              ch.saved.y == 616578.6875 && ch.saved.z == 15952.0498046875 && ch.saved.yaw == 90.9f,
          "the request has the id and x, y, z (doubles) and the yaw (float) as given");
    CHECK(ch.saved.last_region.empty() && ch.saved.level == 0,
          "last_region and level are left unset: the service keeps them (character.proto)");
    CHECK(ch.auth == "Bearer " + kToken, "the save carries the service token");
    ch.save_code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.save_position("x", {}) == svc::CallStatus::NotFound, "NotFound -> NotFound");
    ch.save_code = grpc::StatusCode::INVALID_ARGUMENT;
    CHECK(s.save_position("x", {}) == svc::CallStatus::Refused, "InvalidArgument (a position the store rejects) -> Refused");
    ch.save_code = grpc::StatusCode::UNAVAILABLE;
    CHECK(s.save_position("x", {}) == svc::CallStatus::Unavailable, "Unavailable -> Unavailable (worth retrying)");
    ch.save_code = grpc::StatusCode::OK;
    ch.code = grpc::StatusCode::OK;
    {
        // the save has a deadline of its own, shorter than the other calls' 5 s (the saver's worker is waited for when worldd stops):
        // 200 ms here; the default is 2 s
        svc::GrpcServices impatient({addr, addr, addr}, kToken, std::chrono::seconds(3), std::chrono::milliseconds(200));
        ch.save_delay = std::chrono::milliseconds(1200);
        const auto begin = std::chrono::steady_clock::now();
        const svc::CallStatus status = impatient.save_position("x", {});
        const auto took = std::chrono::steady_clock::now() - begin;
        CHECK(status == svc::CallStatus::Unavailable && took < std::chrono::milliseconds(900),
              "a save to a service that hangs gives up at its own deadline (Unavailable, retried by the saver), not at the 3 s of the other calls");
        ch.save_delay = std::chrono::milliseconds(0);
        CHECK(impatient.save_position("x", {}) == svc::CallStatus::Ok && impatient.get_character("x").status == svc::CallStatus::Ok,
              "(a service that answers is saved to, and the other calls keep their own deadline)");
    }
// (C | O | A | C Y B)

    std::printf("mesh\n");
    auto reg = s.register_server("127.0.0.1:7777", {});
    CHECK(reg.status == svc::CallStatus::Ok && reg.server_id == 7 && reg.heartbeat_interval_ms == 5000 &&
          mesh.address == "127.0.0.1:7777",
          "Register returns the server id and heartbeat interval");
    CHECK(s.heartbeat(7) == svc::CallStatus::Ok && mesh.heartbeat_id == 7, "Heartbeat");
    mesh.heartbeat_code = grpc::StatusCode::NOT_FOUND;
    CHECK(s.heartbeat(7) == svc::CallStatus::NotFound, "Heartbeat NotFound: mesh forgot the server");
    CHECK(mesh.auth == "Bearer " + kToken, "mesh calls carry the token");

    std::printf("status mapping and failures\n");
    CHECK(svc::map_grpc_status(grpc::Status(grpc::StatusCode::DEADLINE_EXCEEDED, "")) == svc::CallStatus::Unavailable &&
          svc::map_grpc_status(grpc::Status(grpc::StatusCode::UNAVAILABLE, "")) == svc::CallStatus::Unavailable &&
          svc::map_grpc_status(grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "")) == svc::CallStatus::Refused &&
          svc::map_grpc_status(grpc::Status(grpc::StatusCode::UNIMPLEMENTED, "")) == svc::CallStatus::Unsupported &&
          svc::map_grpc_status(grpc::Status(grpc::StatusCode::INTERNAL, "")) == svc::CallStatus::Failed,
          "deadline and unavailable retry; invalid argument is a refusal; unimplemented is unsupported; internal fails");
    svc::GrpcServices down({"127.0.0.1:1", "127.0.0.1:1", "127.0.0.1:1"}, kToken, std::chrono::milliseconds(300));
    CHECK(down.redeem_ticket("x", "y", 1).status == svc::CallStatus::Unavailable, "an unreachable service -> Unavailable");
    server->Shutdown();

    std::printf("service token file\n");
    std::string err;
    const std::string path = "test_worldd_services.token";
    { std::ofstream(path) << "  " << kToken << "\r\n"; }
    const auto tok = svc::load_service_token(path, &err);
    CHECK(tok && *tok == kToken, "loads 64 hex digits, ignoring whitespace");
    { std::ofstream(path) << "ABC"; }
    CHECK(!svc::load_service_token(path, &err) && err.find("ABC") == std::string::npos,
          "refuses anything else, without quoting the file");
    std::remove(path.c_str());
    CHECK(!svc::load_service_token(path, &err) && err.find("services.ps1") != std::string::npos,
          "a missing file names the script that creates it");

    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
