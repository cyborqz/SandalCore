// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  svc/grpc_services.cpp
// ============================================================================
#include "svc/grpc_services.h"
#include "svc/quest_log_proto.h"
#include "svc/service_token.h"
#include "aoc/character/v1/character.grpc.pb.h"
#include "aoc/gateway/v1/gateway.grpc.pb.h"
#include "aoc/mesh/v1/mesh.grpc.pb.h"
#include "aoc/nodestate/v1/nodestate.grpc.pb.h"
#include <grpcpp/grpcpp.h>

namespace aoc { namespace worldd { namespace svc {

namespace characterv1 = ::aoc::character::v1;
namespace gatewayv1 = ::aoc::gateway::v1;
namespace meshv1 = ::aoc::mesh::v1;
namespace nodestatev1 = ::aoc::nodestate::v1;

struct GrpcServices::Stubs {
    std::unique_ptr<gatewayv1::GatewayService::Stub> gateway;
    std::unique_ptr<characterv1::CharacterService::Stub> character;
    std::unique_ptr<meshv1::MeshService::Stub> mesh;
    std::unique_ptr<nodestatev1::NodeStateService::Stub> nodestate;   // (served by the character process)
};

namespace {

/// A row of the warehouse list as the character service takes it: an item with its place, or (container_only) a bought container with no item, or (container_only and free_tab) the job of a
/// town's free tab.
void fill_warehouse_row(characterv1::WarehouseItem& p, const WarehouseItem& w) {
    p.set_area(w.area);
    p.set_node_guid(w.node_guid);
    p.set_container_guid(w.container_guid);
    if (w.container_only) {
        p.set_container_only(true);
        p.set_specialization_guid(w.specialization_guid);
        if (w.free_tab) p.set_free_tab(true);
        return;
    }
    p.set_slot(w.item.slot);
    p.set_item_record_id(w.item.item_record_id);
    p.set_instance_guid(w.item.instance_guid);
    p.set_quantity(w.item.quantity);
    p.set_quality(w.item.quality);
    p.set_durability(w.item.durability);
    p.set_created_at_ms(w.item.created_at_ms);
    if (w.item.persisted_health) p.set_persisted_health(*w.item.persisted_health);
    if (w.item.persisted_mana) p.set_persisted_mana(*w.item.persisted_mana);
    p.set_lock_expiration(w.item.lock_expiration);
    p.set_origin_node_id(w.item.origin_node_id);
    for (const ItemCustomData& d : w.item.custom_data) {
        auto* out = p.add_custom_data();
        out->set_type(d.type);
        out->set_text(d.text);
    }
}

std::shared_ptr<grpc::Channel> channel(const std::string& address) {
    grpc::ChannelArguments args;
    // Come back quickly after a service restarts (gRPC's default backoff
    // grows to 120 s).
    args.SetInt(GRPC_ARG_INITIAL_RECONNECT_BACKOFF_MS, 200);
    args.SetInt(GRPC_ARG_MIN_RECONNECT_BACKOFF_MS, 200);
    args.SetInt(GRPC_ARG_MAX_RECONNECT_BACKOFF_MS, 5000);
    return grpc::CreateCustomChannel(address, grpc::InsecureChannelCredentials(), args);
}

/// Social, step 9: a guild as GetCharacter and GetCharacterByName send it, mapped to worldd's own form.
Guild guild_of(const characterv1::Guild& g) {
    Guild out;
    out.id = g.id();
    out.name = g.name();
    out.version = g.version();
    for (const auto& r : g.ranks()) out.ranks.push_back({r.name(), r.permissions()});
    out.level = g.level();
    out.experience = g.experience();
    out.capacity = g.capacity();
    out.level_cap = g.level_cap();
    for (const auto& m : g.members()) {
        GuildMember row;
        row.character_id = m.character_id();
        row.name = m.name();
        row.rank = m.rank();
        row.level = m.level();
        row.class_id = m.class_id();
        row.joined_ms = m.joined_ms();
        row.last_online_ms = m.last_online_ms();
        out.members.push_back(std::move(row));
    }
    out.self_rank = g.self_rank();
    out.cooldown_until_ms = g.cooldown_until_ms();
    return out;
}

/// Mail (migration 0027): one attachment as the character service sends it, mapped to worldd's form. An attachment has no place in the bags yet: the container
/// and slot are the defaults and are not used until a claim moves the item.
MailItem mail_item_of(const characterv1::MailItem& i) {
    MailItem out;
    out.item.container = ItemContainer::Backpack;
    out.item.slot = 0;
    out.item.item_record_id = i.item_record_id();
    out.item.instance_guid = i.instance_guid();
    out.item.quantity = i.quantity();
    out.item.quality = i.quality();
    out.item.durability = i.durability();
    out.item.created_at_ms = i.created_at_ms();
    if (i.has_persisted_health()) out.item.persisted_health = i.persisted_health();
    if (i.has_persisted_mana()) out.item.persisted_mana = i.persisted_mana();
    out.item.lock_expiration = i.lock_expiration();
    out.claimed = i.claimed();
    return out;
}

/// Mail (migration 0027): a mail as the character service sends it, with its attachments in the mail's order.
Mail mail_of(const characterv1::Mail& m) {
    Mail out;
    out.id = m.id();
    out.sender = m.sender();
    out.subject = m.subject();
    out.body = m.body();
    out.status = m.status();
    out.issued_at_ms = m.issued_at_ms();
    out.expires_at_ms = m.expires_at_ms();
    for (const auto& i : m.items()) out.items.push_back(mail_item_of(i));
    out.money = m.money_copper();
    out.money_claimed = m.money_claimed();
    return out;
}

/// Mail (migration 0027): one attachment as a save or a create sends it. Its container and slot stay unset: the attachment has no place until a claim moves it
/// into the bags.
void set_mail_item(characterv1::MailItem* p, const MailItem& it) {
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

/// Mail (migration 0027): one mail as SaveMail sends it.
void set_mail(characterv1::Mail* m, const Mail& mail) {
    m->set_id(mail.id);
    m->set_sender(mail.sender);
    m->set_subject(mail.subject);
    m->set_body(mail.body);
    m->set_status(mail.status);
    m->set_issued_at_ms(mail.issued_at_ms);
    m->set_expires_at_ms(mail.expires_at_ms);
    for (const MailItem& it : mail.items) set_mail_item(m->add_items(), it);
}

/// Marketplace (migration 0030): one item as the bags send it.
void set_item(characterv1::Item* p, const InventoryItem& it) {
    switch (it.container) {
    case ItemContainer::Backpack: p->set_container(characterv1::ITEM_CONTAINER_BACKPACK); break;
    case ItemContainer::Equipment: p->set_container(characterv1::ITEM_CONTAINER_EQUIPMENT); break;
    case ItemContainer::Quest: p->set_container(characterv1::ITEM_CONTAINER_QUEST); break;
    case ItemContainer::Resource0: p->set_container(characterv1::ITEM_CONTAINER_RESOURCE0); break;
    case ItemContainer::Resource1: p->set_container(characterv1::ITEM_CONTAINER_RESOURCE1); break;
    case ItemContainer::Resource2: p->set_container(characterv1::ITEM_CONTAINER_RESOURCE2); break;
    }
    p->set_slot(it.slot);
    p->set_item_record_id(it.item_record_id);
    p->set_instance_guid(it.instance_guid);
    p->set_quantity(it.quantity);
    p->set_quality(it.quality);
    p->set_durability(it.durability);
    p->set_created_at_ms(it.created_at_ms);
    if (it.persisted_health) p->set_persisted_health(*it.persisted_health);
    if (it.persisted_mana) p->set_persisted_mana(*it.persisted_mana);
    p->set_lock_expiration(it.lock_expiration);
    p->set_origin_node_id(it.origin_node_id);
    for (const ItemCustomData& d : it.custom_data) {
        auto* out = p->add_custom_data();
        out->set_type(d.type);
        out->set_text(d.text);
    }
}

/// Marketplace: one listing as the save and the read carry it.
MarketListing market_listing_of(const characterv1::MarketListing& l) {
    MarketListing out;
    out.id = l.id();
    out.seller_id = l.seller_id();
    out.seller_name = l.seller_name();
    out.node = l.market_node();
    const characterv1::Item& item = l.item();
    out.item.item_record_id = item.item_record_id();
    out.item.instance_guid = item.instance_guid();
    out.item.quantity = item.quantity();
    out.item.quality = item.quality();
    out.item.durability = item.durability();
    out.item.created_at_ms = item.created_at_ms();
    if (item.has_persisted_health()) out.item.persisted_health = item.persisted_health();
    if (item.has_persisted_mana()) out.item.persisted_mana = item.persisted_mana();
    out.item.lock_expiration = item.lock_expiration();
    out.item.origin_node_id = item.origin_node_id();
    for (const auto& d : item.custom_data()) {
        if (d.type() <= 255u) out.item.custom_data.push_back({static_cast<uint8_t>(d.type()), d.text()});
    }
    out.price_per_unit = l.price_per_unit();
    out.status = l.status();
    out.issue_date_ms = l.issue_date_ms();
    out.expiry_date_ms = l.expiry_date_ms();
    return out;
}

void set_market_listing(characterv1::MarketListing* p, const MarketListing& l) {
    p->set_id(l.id);
    p->set_market_node(l.node);
    set_item(p->mutable_item(), l.item);
    p->set_price_per_unit(l.price_per_unit);
    p->set_status(l.status);
    p->set_issue_date_ms(l.issue_date_ms);
    p->set_expiry_date_ms(l.expiry_date_ms);
}

}  // namespace

CallStatus map_grpc_status(const grpc::Status& s) {
    switch (s.error_code()) {
    case grpc::StatusCode::OK: return CallStatus::Ok;
    case grpc::StatusCode::PERMISSION_DENIED:
    case grpc::StatusCode::ALREADY_EXISTS:   // (a guild name another guild has)
    case grpc::StatusCode::INVALID_ARGUMENT: return CallStatus::Refused;
    case grpc::StatusCode::NOT_FOUND: return CallStatus::NotFound;
    case grpc::StatusCode::UNIMPLEMENTED: return CallStatus::Unsupported;   // (the service keeps none of this call)
    case grpc::StatusCode::UNAVAILABLE:
    case grpc::StatusCode::DEADLINE_EXCEEDED:
    case grpc::StatusCode::CANCELLED:
    case grpc::StatusCode::RESOURCE_EXHAUSTED: return CallStatus::Unavailable;
    default: return CallStatus::Failed;
    }
}

GrpcServices::GrpcServices(const Addresses& addresses, std::string token,
                           std::chrono::milliseconds timeout, std::chrono::milliseconds save_timeout)
    : stubs_(std::make_unique<Stubs>()), token_(std::move(token)), timeout_(timeout), save_timeout_(save_timeout) {
    stubs_->gateway = gatewayv1::GatewayService::NewStub(channel(addresses.gateway));
    stubs_->character = characterv1::CharacterService::NewStub(channel(addresses.character));
    stubs_->mesh = meshv1::MeshService::NewStub(channel(addresses.mesh));
    stubs_->nodestate = nodestatev1::NodeStateService::NewStub(channel(addresses.character));
}

GrpcServices::~GrpcServices() = default;

void GrpcServices::prepare(grpc::ClientContext& ctx, std::chrono::milliseconds timeout) const {
    ctx.set_deadline(std::chrono::system_clock::now() + timeout);
    ctx.AddMetadata(kAuthorizationMetadata, "Bearer " + token_);
}

RedeemResult GrpcServices::redeem_ticket(const std::string& ticket, const std::string& character_id,
                                         uint32_t server_id) {
    grpc::ClientContext ctx;
    prepare(ctx);
    gatewayv1::RedeemTicketRequest req;
    req.set_ticket(ticket);
    req.set_character_id(character_id);
    req.set_server_id(server_id);
    gatewayv1::RedeemTicketResponse resp;
    RedeemResult r;
    r.status = map_grpc_status(stubs_->gateway->RedeemTicket(&ctx, req, &resp));
    if (r.status == CallStatus::Ok) {
        r.account_id = resp.account_id();
        r.character_id = resp.character_id();
    }
    return r;
}
// (C.O.A) (Cyb)

CharacterResult GrpcServices::get_character_by_name(const std::string& name) {
    grpc::ClientContext ctx;
    prepare(ctx);
    characterv1::GetCharacterByNameRequest req;
    req.set_name(name);
    characterv1::GetCharacterByNameResponse resp;
    CharacterResult r;
    r.status = map_grpc_status(stubs_->character->GetCharacterByName(&ctx, req, &resp));
    if (r.status != CallStatus::Ok) return r;
    const auto& c = resp.character();
    r.character.id = c.id();
    r.character.account_id = c.account_id();
    r.character.name = c.name();
    r.character.race_id = c.race_id();
    r.character.gender_id = c.gender_id();
    r.character.class_id = c.class_id();
    r.character.archetype_id = c.archetype_id();
    r.character.class_name = c.class_name();
    r.character.level = c.level();
    if (c.has_guild()) r.character.guild = guild_of(c.guild());   // social, step 9
    return r;
}
CharacterResult GrpcServices::get_character(const std::string& id) {
    grpc::ClientContext ctx;
    prepare(ctx);
    characterv1::GetCharacterRequest req;
    req.set_id(id);
    req.set_include_items(true);   // plan B2: worldd plays the character, so it needs its items
    characterv1::GetCharacterResponse resp;
    CharacterResult r;
    r.status = map_grpc_status(stubs_->character->GetCharacter(&ctx, req, &resp));
    if (r.status != CallStatus::Ok) return r;
    const auto& c = resp.character();
    r.character.id = c.id();
    r.character.account_id = c.account_id();
    r.character.name = c.name();
    r.character.race_id = c.race_id();
    r.character.gender_id = c.gender_id();
    r.character.class_id = c.class_id();
    r.character.archetype_id = c.archetype_id();
    r.character.class_name = c.class_name();
    r.character.appearance_json = c.appearance_json();
    r.character.level = c.level();
    if (c.has_guild()) r.character.guild = guild_of(c.guild());   // social, step 9
    r.character.unread_mail_count = c.unread_mail_count();   // mail (migration 0027)
    r.character.has_position = c.has_position();
    if (c.has_position()) {
        r.character.position = {c.position().x(), c.position().y(), c.position().z(), c.position().yaw()};
    }
    r.character.last_region = c.last_region();
    for (const auto& item : c.items()) {
        InventoryItem it;
        switch (item.container()) {
        case characterv1::ITEM_CONTAINER_BACKPACK: it.container = ItemContainer::Backpack; break;
        case characterv1::ITEM_CONTAINER_EQUIPMENT: it.container = ItemContainer::Equipment; break;
        case characterv1::ITEM_CONTAINER_QUEST: it.container = ItemContainer::Quest; break;
        case characterv1::ITEM_CONTAINER_RESOURCE0: it.container = ItemContainer::Resource0; break;
        case characterv1::ITEM_CONTAINER_RESOURCE1: it.container = ItemContainer::Resource1; break;
        case characterv1::ITEM_CONTAINER_RESOURCE2: it.container = ItemContainer::Resource2; break;
        default:
            // an item in a storage this worldd has never heard of: the whole record is not one it can play
            r.status = CallStatus::Failed;
            r.character.items.clear();
            return r;
        }
        it.slot = item.slot();
        it.item_record_id = item.item_record_id();
        it.instance_guid = item.instance_guid();
        it.quantity = item.quantity();
        it.quality = item.quality();
        it.durability = item.durability();
        it.created_at_ms = item.created_at_ms();
        if (item.has_persisted_health()) it.persisted_health = item.persisted_health();
        if (item.has_persisted_mana()) it.persisted_mana = item.persisted_mana();
        it.lock_expiration = item.lock_expiration();
        it.origin_node_id = item.origin_node_id();
        for (const auto& d : item.custom_data()) {
            if (d.type() <= 255u) it.custom_data.push_back({static_cast<uint8_t>(d.type()), d.text()});
        }
        r.character.items.push_back(std::move(it));
    }
    for (const auto& w : c.wallet()) r.character.wallet.push_back({w.currency_guid(), w.amount()});
    for (const auto& j : c.processing_jobs()) {
        ProcessingJob job;
        job.job_guid = j.job_guid();
        job.station_key = j.station_key();
        job.recipe_guid = j.recipe_guid();
        job.sub_recipe_guid = j.sub_recipe_guid();
        job.quantity = j.quantity();
        job.queued_at_ms = j.queued_at_ms();
        job.started_at_ms = j.started_at_ms();
        job.duration_ms = j.duration_ms();
        job.client_txn = j.client_txn();
        job.rating_xp = j.rating_xp();
        job.rating_quantity = j.rating_quantity();
        job.rating_rarity = j.rating_rarity();
        for (const auto& res : j.resources()) {
            JobResource jr;
            jr.record_id = res.record_id();
            for (const auto& ra : res.rarities()) jr.rarities.push_back({ra.rarity(), ra.count(), ra.from_warehouse()});
            job.resources.push_back(std::move(jr));
        }
        r.character.processing_jobs.push_back(std::move(job));
    }
    for (const int64_t recipe : c.known_recipes()) r.character.known_recipes.push_back(recipe);
    for (const int64_t id : c.completed_ftues()) r.character.completed_ftues.push_back(id);
    // Node citizenship: contributed by MrJambix in #19.
    if (c.has_citizenship()) {
        const characterv1::Citizenship& cz = c.citizenship();
        r.character.citizenship = Citizenship{cz.node_guid(), cz.primary_character_id(), cz.joined_ms(), cz.dues_due_ms(), cz.renounce_cooldown_until_ms()};
    }
    for (const characterv1::NodeReputation& n : c.node_reputation()) r.character.node_reputation.push_back(NodeReputation{n.node_guid(), n.reputation(), n.last_decay_ms()});
    for (const auto& w : c.warehouse_items()) {
        WarehouseItem wi;
        wi.area = w.area();
        wi.node_guid = w.node_guid();
        wi.container_guid = w.container_guid();
        wi.item.slot = w.slot();
        wi.item.item_record_id = w.item_record_id();
        wi.item.instance_guid = w.instance_guid();
        wi.item.quantity = w.quantity();
        wi.item.quality = w.quality();
        wi.item.durability = w.durability();
        wi.item.created_at_ms = w.created_at_ms();
        if (w.has_persisted_health()) wi.item.persisted_health = w.persisted_health();
        if (w.has_persisted_mana()) wi.item.persisted_mana = w.persisted_mana();
        wi.item.lock_expiration = w.lock_expiration();
        wi.item.origin_node_id = w.origin_node_id();
        for (const auto& d : w.custom_data()) {
            if (d.type() <= 255u) wi.item.custom_data.push_back({static_cast<uint8_t>(d.type()), d.text()});
        }
        r.character.warehouse_items.push_back(std::move(wi));
    }
    for (const auto& w : c.warehouse_containers()) {
        WarehouseContainer bought;
        bought.area = w.area();
        bought.node_guid = w.node_guid();
        bought.container_guid = w.container_guid();
        bought.specialization_guid = w.specialization_guid();
        r.character.warehouse_containers.push_back(std::move(bought));
    }
    for (const auto& j : c.warehouse_free_tab_jobs()) {
        WarehouseFreeTabJob job;
        job.node_guid = j.node_guid();
        job.container_guid = j.container_guid();
        job.specialization_guid = j.specialization_guid();
        r.character.warehouse_free_tab_jobs.push_back(std::move(job));
    }
    for (const auto& e : c.effects()) {
        SavedEffect effect;
        effect.effect_guid = e.effect_guid();
        effect.stacks = e.stacks();
        effect.end_ms = e.end_ms();
        effect.duration_ms = e.duration_ms();
        if (e.has_next_tick_ms()) effect.next_tick_ms = e.next_tick_ms();
        for (const auto& m : e.mods()) effect.mods.push_back({m.stat_guid(), m.value()});
        effect.item_record_id = e.item_record_id();
        effect.item_quality = e.item_quality();
        effect.pvp_force = e.pvp_force();
        r.character.effects.push_back(std::move(effect));
    }
    for (const int32_t n : c.attunements()) r.character.attunements.push_back(n);
    r.character.home_attunement = c.home_attunement();
    r.character.home_last_used_ms = c.home_last_used_ms();
    for (const std::string& n : c.ignored_character_names()) r.character.ignored_character_names.push_back(n);
    for (const std::string& n : c.ignored_guild_names()) r.character.ignored_guild_names.push_back(n);
    for (const auto& f : c.friends()) {
        Friend x;
        x.guid = f.guid();
        x.name = f.name();
        x.level = f.level();
        x.class_id = f.class_id();
        x.sub_archetype = f.sub_archetype();
        x.guild_name = f.guild_name();
        x.still_friend = f.still_friend();
        r.character.friends.push_back(std::move(x));
    }
    for (const auto& q : c.friend_requests()) {
        FriendRequest x;
        x.sender_guid = q.sender_guid();
        x.sender_name = q.sender_name();
        x.recipient_guid = q.recipient_guid();
        x.expires_at_ms = q.expires_at_ms();
        r.character.friend_requests.push_back(std::move(x));
    }
    if (c.has_pvp()) {   // PvP (migration 0025)
        // PvP: contributed by MrJambix in #23.
        r.character.corruption = c.pvp().corruption();
        r.character.blight = c.pvp().blight();
    }
    for (const auto& e : c.experience()) {
        Experience x;
        x.leveling_type_guid = e.leveling_type_guid();
        x.xp = e.xp();
        x.debt = e.debt();
        r.character.experience.push_back(x);
    }
    for (const auto& t : c.skill_ranks()) {
        TreeRanks tr;
        tr.tree_guid = t.tree_guid();
        tr.rank_guids.assign(t.rank_guids().begin(), t.rank_guids().end());
        r.character.skill_ranks.push_back(std::move(tr));
    }
    for (const auto& p : c.professions()) {
        ProfessionState x;
        x.profession_guid = p.profession_guid();
        x.certification_tier = p.certification_tier();
        x.level = p.level();
        x.xp = p.xp();
        r.character.professions.push_back(x);
    }
    for (const auto& a : c.action_bar()) {
        ActionbarSlot s;
        s.bank = a.bank();
        s.slot = a.slot();
        s.use_type = a.use_type();
        s.instigator = a.instigator();
        s.ability_id = a.ability_id();
        s.skill_rank_id = a.skill_rank_id();
        s.pet_command_id = a.pet_command_id();
        s.item_record_id = a.item_record_id();
        s.item_guid = a.item_guid();
        s.item_rarity = a.item_rarity();
        s.item_quality = a.item_quality();
        s.combo_button = a.combo_button();
        r.character.action_bar.push_back(std::move(s));
    }
    // Nodes 1, stage 2: the account's other characters, for the node window's relationships (a failure leaves the list empty: the join lists this character alone)
    if (r.character.account_id != 0) {
        grpc::ClientContext list_ctx;
        prepare(list_ctx);
        characterv1::ListCharactersRequest list_req;
        list_req.set_account_id(r.character.account_id);
        characterv1::ListCharactersResponse list_resp;
        if (stubs_->character->ListCharacters(&list_ctx, list_req, &list_resp).ok()) {
            for (const auto& other : list_resp.characters()) r.character.account_characters.push_back({other.id(), other.name(), other.level()});   // #19 (MrJambix)
        }
    }
    return r;
}
// CoA and C:Y:B

CallStatus GrpcServices::save_progress(const std::string& id, const Progress& progress) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveProgressRequest req;
    req.set_id(id);
    req.set_level(progress.level);
    req.set_class_id(progress.class_id);
    for (const Experience& e : progress.experience) {
        auto* p = req.add_experience();
        p->set_leveling_type_guid(e.leveling_type_guid);
        p->set_xp(e.xp);
        p->set_debt(e.debt);
    }
    req.set_replace_skill_ranks(progress.replace_skill_ranks);
    for (const TreeRanks& t : progress.skill_ranks) {
        auto* p = req.add_skill_ranks();
        p->set_tree_guid(t.tree_guid);
        for (const int64_t r : t.rank_guids) p->add_rank_guids(r);
    }
    for (const ProfessionState& pr : progress.professions) {
        auto* p = req.add_professions();
        p->set_profession_guid(pr.profession_guid);
        p->set_certification_tier(pr.certification_tier);
        p->set_level(pr.level);
        p->set_xp(pr.xp);
    }
    req.set_replace_action_bar(progress.replace_action_bar);
    for (const ActionbarSlot& a : progress.action_bar) {
        auto* p = req.add_action_bar();
        p->set_bank(a.bank);
        p->set_slot(a.slot);
        p->set_use_type(a.use_type);
        p->set_instigator(a.instigator);
        p->set_ability_id(a.ability_id);
        p->set_skill_rank_id(a.skill_rank_id);
        p->set_pet_command_id(a.pet_command_id);
        p->set_item_record_id(a.item_record_id);
        p->set_item_guid(a.item_guid);
        p->set_item_rarity(a.item_rarity);
        p->set_item_quality(a.item_quality);
        p->set_combo_button(a.combo_button);
    }
    req.set_replace_completed_ftues(progress.replace_completed_ftues);
    for (const int64_t id : progress.completed_ftues) req.add_completed_ftues(id);
    // Node citizenship: contributed by MrJambix in #19.
    if (progress.replace_citizenship) {
        req.set_replace_citizenship(true);
        const Citizenship& cz = progress.citizenship;
        if (cz.node_guid != 0 || cz.renounce_cooldown_until_ms != 0) {   // none: unset, and the row goes
            auto* out = req.mutable_citizenship();
            out->set_node_guid(cz.node_guid);
            out->set_primary_character_id(cz.primary_character_id);
            out->set_joined_ms(cz.joined_ms);
            out->set_dues_due_ms(cz.dues_due_ms);
            out->set_renounce_cooldown_until_ms(cz.renounce_cooldown_until_ms);
        }
    }
    if (progress.replace_node_reputation) {
        req.set_replace_node_reputation(true);
        for (const NodeReputation& n : progress.node_reputation) {
            auto* out = req.add_node_reputation();
            out->set_node_guid(n.node_guid);
            out->set_reputation(n.reputation);
            out->set_last_decay_ms(n.last_decay_ms);
        }
    }
    req.set_replace_attunements(progress.replace_attunements);
    for (const int32_t n : progress.attunements) req.add_attunements(n);
    req.set_home_attunement(progress.home_attunement);
    req.set_home_last_used_ms(progress.home_last_used_ms);
    req.set_replace_ignored_names(progress.replace_ignored_names);
    for (const std::string& n : progress.ignored_character_names) req.add_ignored_character_names(n);
    for (const std::string& n : progress.ignored_guild_names) req.add_ignored_guild_names(n);
    req.set_replace_friends(progress.replace_friends);
    for (const Friend& f : progress.friends) {
        auto* p = req.add_friends();
        p->set_guid(f.guid);
        p->set_name(f.name);
        p->set_level(f.level);
        p->set_class_id(f.class_id);
        p->set_sub_archetype(f.sub_archetype);
        p->set_guild_name(f.guild_name);
        p->set_still_friend(f.still_friend);
    }
    req.set_replace_friend_requests(progress.replace_friend_requests);
    for (const FriendRequest& q : progress.friend_requests) {
        auto* p = req.add_friend_requests();
        p->set_sender_guid(q.sender_guid);
        p->set_sender_name(q.sender_name);
        p->set_recipient_guid(q.recipient_guid);
        p->set_expires_at_ms(q.expires_at_ms);
    }
    if (progress.replace_pvp) {   // PvP (migration 0025): both 0 sends no state (no row)
        // PvP: contributed by MrJambix in #23.
        req.set_replace_pvp(true);
        if (progress.corruption != 0 || progress.blight != 0) {
            req.mutable_pvp()->set_corruption(progress.corruption);
            req.mutable_pvp()->set_blight(progress.blight);
        }
    }
    characterv1::SaveProgressResponse resp;
    return map_grpc_status(stubs_->character->SaveProgress(&ctx, req, &resp));
}

CallStatus GrpcServices::save_guild(const Guild& guild) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveGuildRequest req;
    auto* g = req.mutable_guild();
    g->set_id(guild.id);
    g->set_name(guild.name);
    g->set_version(guild.version);
    for (const GuildRank& r : guild.ranks) {
        auto* p = g->add_ranks();
        p->set_name(r.name);
        p->set_permissions(r.permissions);
    }
    g->set_level(guild.level);
    g->set_experience(guild.experience);
    g->set_capacity(guild.capacity);
    g->set_level_cap(guild.level_cap);
    for (const GuildMember& m : guild.members) {
        auto* p = g->add_members();
        p->set_character_id(m.character_id);
        p->set_name(m.name);
        p->set_rank(m.rank);
        p->set_joined_ms(m.joined_ms);
        p->set_last_online_ms(m.last_online_ms);
    }
    characterv1::SaveGuildResponse resp;
    req.set_disband(guild.disband);
    return map_grpc_status(stubs_->character->SaveGuild(&ctx, req, &resp));
}

CallStatus GrpcServices::save_guild_cooldown(const std::string& character_id, int64_t until_ms) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveGuildCooldownRequest req;
    req.set_character_id(character_id);
    req.set_until_ms(until_ms);
    characterv1::SaveGuildCooldownResponse resp;
    return map_grpc_status(stubs_->character->SaveGuildCooldown(&ctx, req, &resp));
}

MailsResult GrpcServices::load_mails(const std::string& character_id) {
    grpc::ClientContext ctx;
    prepare(ctx);
    characterv1::GetMailsRequest req;
    req.set_character_id(character_id);
    characterv1::GetMailsResponse resp;
    const grpc::Status s = stubs_->character->GetMails(&ctx, req, &resp);
    MailsResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    for (const auto& m : resp.mails()) r.mails.push_back(mail_of(m));
    return r;
}

MailSaveResult GrpcServices::save_mail(const std::string& character_id, const Mail& mail) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveMailRequest req;
    req.set_character_id(character_id);
    set_mail(req.mutable_mail(), mail);
    characterv1::SaveMailResponse resp;
    const grpc::Status s = stubs_->character->SaveMail(&ctx, req, &resp);
    MailSaveResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) r.reason = s.error_message();
    return r;
}

MailResult GrpcServices::create_mail(const std::string& character_id, const NewMail& mail) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::CreateMailRequest req;
    req.set_character_id(character_id);
    req.set_sender(mail.sender);
    req.set_subject(mail.subject);
    req.set_body(mail.body);
    req.set_expires_in_ms(mail.expires_in_ms);
    for (const MailItem& it : mail.items) set_mail_item(req.add_items(), it);
    characterv1::CreateMailResponse resp;
    const grpc::Status s = stubs_->character->CreateMail(&ctx, req, &resp);
    MailResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    if (resp.has_mail()) r.mail = mail_of(resp.mail());
    return r;
}

MarketSaveResult GrpcServices::save_inventory_and_listing(const std::string& character_id, const std::vector<InventoryItem>& items,
                                                          const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                                          const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse,
                                                          const MarketListing& listing) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveInventoryAndListingRequest req;
    req.set_character_id(character_id);
    for (const InventoryItem& it : items) set_item(req.add_items(), it);
    for (const WalletEntry& e : wallet) {
        auto* w = req.add_wallet();
        w->set_currency_guid(e.currency_guid);
        w->set_amount(e.amount);
    }
    for (const ProcessingJob& job : jobs) {
        auto* j = req.add_processing_jobs();
        j->set_job_guid(job.job_guid);
        j->set_station_key(job.station_key);
        j->set_recipe_guid(job.recipe_guid);
        j->set_sub_recipe_guid(job.sub_recipe_guid);
        j->set_quantity(job.quantity);
        j->set_queued_at_ms(job.queued_at_ms);
        j->set_started_at_ms(job.started_at_ms);
        j->set_duration_ms(job.duration_ms);
        j->set_client_txn(job.client_txn);
        j->set_rating_xp(job.rating_xp);
        j->set_rating_quantity(job.rating_quantity);
        j->set_rating_rarity(job.rating_rarity);
        for (const JobResource& res : job.resources) {
            auto* r = j->add_resources();
            r->set_record_id(res.record_id);
            for (const JobRarity& ra : res.rarities) {
                auto* rr = r->add_rarities();
                rr->set_rarity(ra.rarity);
                rr->set_count(ra.count);
                rr->set_from_warehouse(ra.from_warehouse);
            }
        }
    }
    for (const int64_t recipe : known_recipes) req.add_known_recipes(recipe);
    for (const WarehouseItem& w : warehouse) fill_warehouse_row(*req.add_warehouse_items(), w);
    set_market_listing(req.mutable_listing(), listing);
    characterv1::SaveInventoryAndListingResponse resp;
    MarketSaveResult r;
    const grpc::Status s = stubs_->character->SaveInventoryAndListing(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (s.error_code() == grpc::StatusCode::ALREADY_EXISTS) {
        // this call's own reading of AlreadyExists (the shared mapping keeps it a refusal): the service holds the listing already, so an earlier try of the same save
        // committed and this one wrote nothing
        r.status = CallStatus::Ok;
        r.already_saved = true;
    }
    if (r.status != CallStatus::Ok) r.reason = s.error_message();
    return r;
}

namespace {

/// The character's bags, wallet, processing jobs, known recipes and warehouse in a request that has the fields of SaveInventoryAndCitizenshipRequest (items, wallet,
/// processing_jobs, known_recipes, warehouse_items).
template <class Request>
void set_bags(Request& req, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
              const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) {
    for (const InventoryItem& it : items) set_item(req.add_items(), it);
    for (const WalletEntry& e : wallet) {
        auto* w = req.add_wallet();
        w->set_currency_guid(e.currency_guid);
        w->set_amount(e.amount);
    }
    for (const ProcessingJob& job : jobs) {
        auto* j = req.add_processing_jobs();
        j->set_job_guid(job.job_guid);
        j->set_station_key(job.station_key);
        j->set_recipe_guid(job.recipe_guid);
        j->set_sub_recipe_guid(job.sub_recipe_guid);
        j->set_quantity(job.quantity);
        j->set_queued_at_ms(job.queued_at_ms);
        j->set_started_at_ms(job.started_at_ms);
        j->set_duration_ms(job.duration_ms);
        j->set_client_txn(job.client_txn);
        j->set_rating_xp(job.rating_xp);
        j->set_rating_quantity(job.rating_quantity);
        j->set_rating_rarity(job.rating_rarity);
        for (const JobResource& res : job.resources) {
            auto* r = j->add_resources();
            r->set_record_id(res.record_id);
            for (const JobRarity& ra : res.rarities) {
                auto* rr = r->add_rarities();
                rr->set_rarity(ra.rarity);
                rr->set_count(ra.count);
                rr->set_from_warehouse(ra.from_warehouse);
            }
        }
    }
    for (const int64_t recipe : known_recipes) req.add_known_recipes(recipe);
    for (const WarehouseItem& w : warehouse) fill_warehouse_row(*req.add_warehouse_items(), w);
}

void set_citizenship_of(characterv1::Citizenship* c, const Citizenship& citizenship) {
    c->set_node_guid(citizenship.node_guid);
    c->set_primary_character_id(citizenship.primary_character_id);
    c->set_joined_ms(citizenship.joined_ms);
    c->set_dues_due_ms(citizenship.dues_due_ms);
    c->set_renounce_cooldown_until_ms(citizenship.renounce_cooldown_until_ms);
}

}  // namespace

CitizenshipSaveResult GrpcServices::save_inventory_and_citizenship(const std::string& character_id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet,
                                                                   const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes,
                                                                   const std::vector<WarehouseItem>& warehouse, const Citizenship& citizenship) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveInventoryAndCitizenshipRequest req;
    req.set_character_id(character_id);
    set_bags(req, items, wallet, jobs, known_recipes, warehouse);
    set_citizenship_of(req.mutable_citizenship(), citizenship);
    characterv1::SaveInventoryAndCitizenshipResponse resp;
    CitizenshipSaveResult r;
    const grpc::Status s = stubs_->character->SaveInventoryAndCitizenship(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) r.reason = s.error_message();
    return r;
}

QuestSaveResult GrpcServices::save_inventory_and_quests(const std::string& character_id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet,
                                                        const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse,
                                                        const QuestXp* xp, const SavedQuestLog& log, const QuestSaveExtra* extra) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveInventoryAndQuestsRequest req;
    req.set_character_id(character_id);
    set_bags(req, items, wallet, jobs, known_recipes, warehouse);
    if (xp) {
        auto* p = req.mutable_progress();
        p->set_level(xp->level);
        p->set_leveling_type_guid(xp->leveling_type_guid);
        p->set_xp(xp->xp);
        p->set_debt(xp->debt);
    }
    fill_quest_log(req.mutable_quest_log(), log);
    if (extra && extra->set_reputation) {
        auto* rep = req.mutable_reputation();
        rep->set_node_guid(extra->reputation.node_guid);
        rep->set_reputation(extra->reputation.reputation);
        rep->set_last_decay_ms(extra->reputation.last_decay_ms);
    }
    if (extra && extra->mayoral) {
        auto* m = req.mutable_mayoral();
        m->set_node_guid(extra->node);
        m->set_instance_guid(extra->instance);
        m->set_done_ms(extra->done_ms);
    }
    characterv1::SaveInventoryAndQuestsResponse resp;
    QuestSaveResult r;
    const grpc::Status s = stubs_->character->SaveInventoryAndQuests(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) r.reason = s.error_message();
    r.log_stored = r.status == CallStatus::Ok;
    return r;
}

// ---- the node state service (aoc.nodestate.v1, served by the character process): svc/node_state.h
namespace {

void set_person(nodestatev1::ElectionPerson* out, const NodePerson& p) {
    out->set_account(p.account);
    out->set_character_id(p.character_id);
    out->set_name(p.name);
    out->set_at_ms(p.at_ms);
}

NodePerson person_of(const nodestatev1::ElectionPerson& p) { return NodePerson{p.account(), p.character_id(), p.name(), p.at_ms()}; }

/// A node as the SaveNode and ImportNodes requests carry it: every part but the citizens (the service reads those from the account citizenship).
void set_node_state(nodestatev1::NodeState* out, const NodeState& s) {
    out->set_node_guid(s.node);
    out->set_version(s.version);
    out->set_election_state(s.election_state);
    out->set_phase_started_ms(s.phase_started_ms);
    out->set_phase_ends_ms(s.phase_ends_ms);
    out->set_first(s.first);
    out->set_dues_disabled(s.dues_disabled);
    out->set_dues_anchor_ms(s.dues_anchor_ms);
    out->set_treasury(s.treasury);
    out->set_stocked(s.stocked);
    out->set_buy_order_serial(s.buy_order_serial);
    out->set_next_upkeep_ms(s.next_upkeep_ms);
    out->set_next_income_ms(s.next_income_ms);
    set_person(out->mutable_mayor(), s.mayor);
    out->set_mayor_message(s.mayor_message);
    for (const NodePerson& c : s.candidates) set_person(out->add_candidates(), c);
    for (const NodeBallot& b : s.ballots) {
        auto* ballot = out->add_ballots();
        set_person(ballot->mutable_voter(), b.voter);
        for (const std::string& id : b.ranked) ballot->add_ranked(id);
    }
    for (const NodeTaxRate& t : s.taxes) {
        auto* rate = out->add_taxes();
        rate->set_tag(t.tag);
        rate->set_percent(t.percent);
        rate->set_flat(t.flat);
    }
    for (const NodeNewsRow& w : s.news) {
        auto* row = out->add_news();
        row->set_type(w.type);
        row->set_at_ms(w.at_ms);
        row->set_mayor(w.mayor);
        row->set_plot(w.plot);
        row->set_building(w.building);
        row->set_commission(w.commission);
        row->set_building_state(w.building_state);
    }
    for (const NodeStoreRow& r : s.stores) {
        auto* row = out->add_stores();
        row->set_item_record_id(r.item);
        row->set_quantity(r.quantity);
    }
    for (const NodeBuyOrderRow& o : s.buy_orders) {
        auto* order = out->add_buy_orders();
        order->set_guid_a(o.guid[0]);
        order->set_guid_b(o.guid[1]);
        order->set_guid_c(o.guid[2]);
        order->set_guid_d(o.guid[3]);
        order->set_commodity(o.commodity);
        order->set_recipe(o.recipe);
        order->set_reward(o.reward);
        order->set_created_ms(o.created_ms);
        order->set_expires_ms(o.expires_ms);
        order->set_contribution_limit(o.contribution_limit);
        order->set_requested(o.requested);
        order->set_fulfilled(o.fulfilled);
        order->set_reward_quantity(o.reward_quantity);
        order->set_node_cost(o.node_cost);
        for (const NodeOrderMaterial& m : o.materials) {
            auto* material = order->add_materials();
            material->set_item_record_id(m.item);
            material->set_quantity_per_unit(m.per_unit);
        }
        for (const NodeOrderGiven& g : o.given) {
            auto* given = order->add_given();
            given->set_character_id(g.character_id);
            given->set_units(g.units);
            given->set_since_ms(g.since_ms);
        }
    }
    for (const NodePlotRow& p : s.plots) {
        auto* plot = out->add_plots();
        plot->set_plot(p.plot);
        plot->set_building(p.building);
        plot->set_state(p.state);
        plot->set_phase_started_ms(p.phase_started_ms);
        plot->set_phase_ends_ms(p.phase_ends_ms);
        plot->set_complete_ms(p.complete_ms);
        plot->set_built_ms(p.built_ms);
        for (const NodeItemQty& q : p.given) {
            auto* item = plot->add_given();
            item->set_item(q.item);
            item->set_quantity(q.quantity);
        }
        for (const int64_t rank : p.ranks) plot->add_ranks(rank);
        plot->set_exp_state(p.exp_state);
        plot->set_exp_type(p.exp_type);
        plot->set_exp_rank(p.exp_rank);
        plot->set_exp_started_ms(p.exp_started_ms);
        plot->set_exp_ends_ms(p.exp_ends_ms);
        for (const NodeItemQty& q : p.exp_given) {
            auto* item = plot->add_exp_given();
            item->set_item(q.item);
            item->set_quantity(q.quantity);
        }
        for (const NodePlotVote& v : p.votes) {
            auto* vote = plot->add_votes();
            vote->set_account(v.account);
            vote->set_yes(v.yes);
        }
    }
    auto* hand = out->mutable_commission_hand();
    hand->set_drawn(s.commission_hand.drawn);
    hand->set_last_reroll_ms(s.commission_hand.last_reroll_ms);
    for (const int64_t record : s.commission_hand.hand) hand->add_hand(record);
    for (const NodeMayoralCommissionRow& c : s.commissions) {
        auto* row = out->add_commissions();
        row->set_guid_a(c.guid[0]);
        row->set_guid_b(c.guid[1]);
        row->set_guid_c(c.guid[2]);
        row->set_guid_d(c.guid[3]);
        row->set_commission(c.commission);
        row->set_bought_ms(c.bought_ms);
        row->set_expires_ms(c.expires_ms);
        row->set_ended_ms(c.ended_ms);
        row->set_completed(c.completed);
        for (const std::string& id : c.done) row->add_done(id);
    }
}

NodeState node_state_of(const nodestatev1::NodeState& n) {
    NodeState s;
    s.node = n.node_guid();
    s.version = n.version();
    s.election_state = n.election_state();
    s.phase_started_ms = n.phase_started_ms();
    s.phase_ends_ms = n.phase_ends_ms();
    s.first = n.first();
    s.dues_disabled = n.dues_disabled();
    s.dues_anchor_ms = n.dues_anchor_ms();
    s.treasury = n.treasury();
    s.stocked = n.stocked();
    s.buy_order_serial = n.buy_order_serial();
    s.next_upkeep_ms = n.next_upkeep_ms();
    s.next_income_ms = n.next_income_ms();
    if (n.has_mayor()) s.mayor = person_of(n.mayor());
    s.mayor_message = n.mayor_message();
    for (const auto& c : n.candidates()) s.candidates.push_back(person_of(c));
    for (const auto& b : n.ballots()) {
        NodeBallot ballot;
        ballot.voter = person_of(b.voter());
        for (const std::string& id : b.ranked()) ballot.ranked.push_back(id);
        s.ballots.push_back(std::move(ballot));
    }
    for (const auto& c : n.citizens()) s.citizens.push_back(person_of(c));
    for (const auto& t : n.taxes()) s.taxes.push_back(NodeTaxRate{t.tag(), t.percent(), t.flat()});
    for (const auto& w : n.news()) s.news.push_back(NodeNewsRow{w.type(), w.at_ms(), w.mayor(), w.plot(), w.building(), w.commission(), w.building_state()});
    for (const auto& r : n.stores()) s.stores.push_back(NodeStoreRow{r.item_record_id(), r.quantity()});
    for (const auto& o : n.buy_orders()) {
        NodeBuyOrderRow row;
        row.guid = {o.guid_a(), o.guid_b(), o.guid_c(), o.guid_d()};
        row.commodity = o.commodity();
        row.recipe = o.recipe();
        row.reward = o.reward();
        row.created_ms = o.created_ms();
        row.expires_ms = o.expires_ms();
        row.contribution_limit = o.contribution_limit();
        row.requested = o.requested();
        row.fulfilled = o.fulfilled();
        row.reward_quantity = o.reward_quantity();
        row.node_cost = o.node_cost();
        for (const auto& m : o.materials()) row.materials.push_back(NodeOrderMaterial{m.item_record_id(), m.quantity_per_unit()});
        for (const auto& g : o.given()) row.given.push_back(NodeOrderGiven{g.character_id(), g.units(), g.since_ms()});
        s.buy_orders.push_back(std::move(row));
    }
    for (const auto& p : n.plots()) {
        NodePlotRow row;
        row.plot = p.plot();
        row.building = p.building();
        row.state = p.state();
        row.phase_started_ms = p.phase_started_ms();
        row.phase_ends_ms = p.phase_ends_ms();
        row.complete_ms = p.complete_ms();
        row.built_ms = p.built_ms();
        for (const auto& q : p.given()) row.given.push_back(NodeItemQty{q.item(), q.quantity()});
        for (const int64_t rank : p.ranks()) row.ranks.push_back(rank);
        row.exp_state = p.exp_state();
        row.exp_type = p.exp_type();
        row.exp_rank = p.exp_rank();
        row.exp_started_ms = p.exp_started_ms();
        row.exp_ends_ms = p.exp_ends_ms();
        for (const auto& q : p.exp_given()) row.exp_given.push_back(NodeItemQty{q.item(), q.quantity()});
        for (const auto& v : p.votes()) row.votes.push_back(NodePlotVote{v.account(), v.yes()});
        s.plots.push_back(std::move(row));
    }
    if (n.has_commission_hand()) {
        s.commission_hand.drawn = n.commission_hand().drawn();
        s.commission_hand.last_reroll_ms = n.commission_hand().last_reroll_ms();
        for (const int64_t record : n.commission_hand().hand()) s.commission_hand.hand.push_back(record);
    }
    for (const auto& c : n.commissions()) {
        NodeMayoralCommissionRow row;
        row.guid = {c.guid_a(), c.guid_b(), c.guid_c(), c.guid_d()};
        row.commission = c.commission();
        row.bought_ms = c.bought_ms();
        row.expires_ms = c.expires_ms();
        row.ended_ms = c.ended_ms();
        row.completed = c.completed();
        for (const std::string& id : c.done()) row.done.push_back(id);
        s.commissions.push_back(std::move(row));
    }
    return s;
}

}  // namespace

NodeLoadResult GrpcServices::load_nodes() {
    grpc::ClientContext ctx;
    prepare(ctx);
    nodestatev1::LoadNodesRequest req;
    nodestatev1::LoadNodesResponse resp;
    NodeLoadResult r;
    const grpc::Status s = stubs_->nodestate->LoadNodes(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    for (const auto& n : resp.nodes()) r.nodes.push_back(node_state_of(n));
    return r;
}

NodeVersionsResult GrpcServices::list_node_versions() {
    grpc::ClientContext ctx;
    prepare(ctx);
    nodestatev1::ListNodeVersionsRequest req;
    nodestatev1::ListNodeVersionsResponse resp;
    NodeVersionsResult r;
    const grpc::Status s = stubs_->nodestate->ListNodeVersions(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    for (const auto& v : resp.nodes()) r.versions.emplace_back(v.node_guid(), v.version());
    return r;
}

NodeSaveResult GrpcServices::save_node(int64_t node, int64_t expected_version, uint32_t parts, const NodeState& state) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    nodestatev1::SaveNodeRequest req;
    req.set_node_guid(node);
    req.set_expected_version(expected_version);
    req.set_parts(parts);
    set_node_state(req.mutable_state(), state);
    req.mutable_state()->set_node_guid(node);
    nodestatev1::SaveNodeResponse resp;
    NodeSaveResult r;
    const grpc::Status s = stubs_->nodestate->SaveNode(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status == CallStatus::Ok) {
        r.new_version = resp.new_version();
    } else {
        r.reason = s.error_message();
        r.stale = s.error_code() == grpc::StatusCode::FAILED_PRECONDITION;   // (the service answers it for a node at another version, and for nothing else)
    }
    return r;
}

NodeTreasuryResult GrpcServices::add_treasury(int64_t node, int64_t delta) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    nodestatev1::AddTreasuryRequest req;
    req.set_node_guid(node);
    req.set_delta(delta);
    nodestatev1::AddTreasuryResponse resp;
    NodeTreasuryResult r;
    const grpc::Status s = stubs_->nodestate->AddTreasury(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status == CallStatus::Ok) {
        r.new_version = resp.new_version();
        r.treasury = resp.treasury();
    } else {
        r.reason = s.error_message();
    }
    return r;
}

NodeCoupledResult GrpcServices::save_inventory_and_node(const NodeCoupledRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveInventoryAndNodeRequest req;
    req.set_character_id(request.character_id);
    req.set_action_key(request.action_key);
    req.set_write_bags(request.write_bags);
    if (request.write_bags) set_bags(req, request.items, request.wallet, request.jobs, request.known_recipes, request.warehouse);
    if (request.set_citizenship) set_citizenship_of(req.mutable_citizenship(), request.citizenship);
    if (request.node != 0) {
        req.set_node_guid(request.node);
        req.set_expected_version(request.expected_version);
        req.set_parts(request.parts);
        set_node_state(req.mutable_node_state(), request.state);
        req.mutable_node_state()->set_node_guid(request.node);
    }
    if (request.treasury_node != 0) {
        req.set_treasury_node_guid(request.treasury_node);
        req.set_treasury_delta(request.treasury_delta);
    }
    if (request.set_reputation) {
        auto* rep = req.mutable_reputation();
        rep->set_node_guid(request.reputation.node_guid);
        rep->set_reputation(request.reputation.reputation);
        rep->set_last_decay_ms(request.reputation.last_decay_ms);
    }
    if (request.set_progress) {
        auto* p = req.mutable_progress();
        p->set_level(request.level);
        p->set_leveling_type_guid(request.leveling_type_guid);
        p->set_xp(request.xp);
        p->set_debt(request.debt);
    }
    characterv1::SaveInventoryAndNodeResponse resp;
    NodeCoupledResult r;
    const grpc::Status s = stubs_->character->SaveInventoryAndNode(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status == CallStatus::Ok) {
        r.duplicate = resp.duplicate();
        r.treasury = resp.treasury();
        for (const nodestatev1::NodeVersion& v : resp.versions()) r.versions.emplace_back(v.node_guid(), v.version());
    } else {
        r.reason = s.error_message();
        r.stale = s.error_code() == grpc::StatusCode::FAILED_PRECONDITION;   // (a node at another version: the one answer the service gives that code for)
    }
    return r;
}

VassalTaxResult GrpcServices::run_vassal_taxes(const VassalTaxRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    nodestatev1::RunVassalTaxesRequest req;
    req.set_now_ms(request.now_ms);
    req.set_period_ms(request.period_ms);
    req.set_rate_ppm(request.rate_ppm);
    req.set_force_due(request.force_due);
    for (const VassalLink& l : request.links) {
        nodestatev1::VassalLink* out = req.add_links();
        out->set_node_guid(l.node);
        out->set_lord_guid(l.lord);
    }
    nodestatev1::RunVassalTaxesResponse resp;
    VassalTaxResult r;
    const grpc::Status s = stubs_->nodestate->RunVassalTaxes(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    for (const nodestatev1::VassalTaxState& st : resp.states()) {
        VassalTaxState out;
        out.node = st.node_guid();
        out.lord = st.lord_guid();
        out.due_ms = st.due_ms();
        out.due = st.due();
        out.amount = st.amount();
        out.node_treasury = st.node_treasury();
        out.node_version = st.node_version();
        out.lord_treasury = st.lord_treasury();
        out.lord_version = st.lord_version();
        r.states.push_back(out);
    }
    r.started = resp.started();
    r.restarted = resp.restarted();
    r.pulled = resp.pulled();
    r.removed = resp.removed();
    return r;
}

NodeImportResult GrpcServices::import_nodes(const std::vector<NodeState>& nodes) {
    grpc::ClientContext ctx;
    prepare(ctx);
    nodestatev1::ImportNodesRequest req;
    for (const NodeState& n : nodes) set_node_state(req.add_nodes(), n);
    nodestatev1::ImportNodesResponse resp;
    NodeImportResult r;
    const grpc::Status s = stubs_->nodestate->ImportNodes(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status == CallStatus::Ok) {
        r.imported = resp.imported();
    } else {
        r.reason = s.error_message();
        r.not_empty = s.error_code() == grpc::StatusCode::ALREADY_EXISTS;
    }
    return r;
}

MarketListingsResult GrpcServices::list_market_listings() {
    grpc::ClientContext ctx;
    prepare(ctx);
    characterv1::ListMarketListingsRequest req;
    characterv1::ListMarketListingsResponse resp;
    MarketListingsResult r;
    const grpc::Status s = stubs_->character->ListMarketListings(&ctx, req, &resp);
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    for (const auto& l : resp.listings()) r.listings.push_back(market_listing_of(l));
    for (const auto& t : resp.node_taxes()) r.node_taxes.push_back(NodeMarketTax{t.node(), t.rate(), t.collected_copper()});
    for (const auto& s : resp.storefronts()) r.storefronts.push_back(StorefrontText{s.node(), s.seller_id(), s.description()});
    for (const auto& h : resp.node_headers()) r.node_headers.push_back(NodeHeaderRaises{h.node(), h.raises()});
    return r;
}

CallStatus GrpcServices::save_position(const std::string& id, const Position& position) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveCharacterStateRequest req;
    req.set_id(id);
    auto* p = req.mutable_position();   // last_region and level stay unset: the service leaves them unchanged
    p->set_x(position.x);
    p->set_y(position.y);
    p->set_z(position.z);
    p->set_yaw(position.yaw);
    characterv1::SaveCharacterStateResponse resp;
    return map_grpc_status(stubs_->character->SaveCharacterState(&ctx, req, &resp));
}

CallStatus GrpcServices::save_inventory(const std::string& id, const std::vector<InventoryItem>& items) { return save_inventory(id, items, {}, /*with_wallet=*/false); }

CallStatus GrpcServices::save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet) {
    return save_inventory(id, items, wallet, /*with_wallet=*/true);
}

CallStatus GrpcServices::save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs) {
    return save_inventory(id, items, wallet, /*with_wallet=*/true, &jobs);
}

CallStatus GrpcServices::save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                        const std::vector<int64_t>& known_recipes) {
    return save_inventory(id, items, wallet, /*with_wallet=*/true, &jobs, &known_recipes);
}

CallStatus GrpcServices::save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                        const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) {
    return save_inventory(id, items, wallet, /*with_wallet=*/true, &jobs, &known_recipes, &warehouse);
}

CallStatus GrpcServices::save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                        const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse, const std::vector<SavedEffect>& effects) {
    return save_inventory(id, items, wallet, /*with_wallet=*/true, &jobs, &known_recipes, &warehouse, &effects);
}

namespace {

/// What SaveInventory and ClaimMailItems both send of the bags: the items and, when given, the wallet, the processing jobs, the known recipes, the warehouse and the kept effects (only
/// SaveInventory gives these: a claim or a Marketplace step leaves them as they are), each replaced whole.
void fill_inventory_request(characterv1::SaveInventoryRequest& req, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, bool with_wallet,
                            const std::vector<ProcessingJob>* jobs, const std::vector<int64_t>* known_recipes, const std::vector<WarehouseItem>* warehouse,
                            const std::vector<SavedEffect>* effects = nullptr) {
    if (effects) {
        req.set_replace_effects(true);
        for (const SavedEffect& e : *effects) {
            auto* p = req.add_effects();
            p->set_effect_guid(e.effect_guid);
            p->set_stacks(e.stacks);
            p->set_end_ms(e.end_ms);
            p->set_duration_ms(e.duration_ms);
            if (e.next_tick_ms) p->set_next_tick_ms(*e.next_tick_ms);
            for (const SavedEffectMod& m : e.mods) {
                auto* mod = p->add_mods();
                mod->set_stat_guid(m.stat_guid);
                mod->set_value(m.value);
            }
            p->set_item_record_id(e.item_record_id);
            p->set_item_quality(e.item_quality);
            p->set_pvp_force(e.pvp_force);
        }
    }
    if (warehouse) {
        req.set_replace_warehouse(true);
        for (const WarehouseItem& w : *warehouse) fill_warehouse_row(*req.add_warehouse_items(), w);
    }
    if (known_recipes) {
        req.set_replace_known_recipes(true);
        for (const int64_t recipe : *known_recipes) req.add_known_recipes(recipe);
    }
    if (jobs) {
        req.set_replace_processing_jobs(true);
        for (const ProcessingJob& job : *jobs) {
            auto* j = req.add_processing_jobs();
            j->set_job_guid(job.job_guid);
            j->set_station_key(job.station_key);
            j->set_recipe_guid(job.recipe_guid);
            j->set_sub_recipe_guid(job.sub_recipe_guid);
            j->set_quantity(job.quantity);
            j->set_queued_at_ms(job.queued_at_ms);
            j->set_started_at_ms(job.started_at_ms);
            j->set_duration_ms(job.duration_ms);
            j->set_client_txn(job.client_txn);
            j->set_rating_xp(job.rating_xp);
            j->set_rating_quantity(job.rating_quantity);
            j->set_rating_rarity(job.rating_rarity);
            for (const JobResource& res : job.resources) {
                auto* r = j->add_resources();
                r->set_record_id(res.record_id);
                for (const JobRarity& ra : res.rarities) {
                    auto* rr = r->add_rarities();
                    rr->set_rarity(ra.rarity);
                    rr->set_count(ra.count);
                    rr->set_from_warehouse(ra.from_warehouse);
                }
            }
        }
    }
    if (with_wallet) {
        req.set_replace_wallet(true);
        for (const WalletEntry& w : wallet) {
            auto* e = req.add_wallet();
            e->set_currency_guid(w.currency_guid);
            e->set_amount(w.amount);
        }
    }
    for (const InventoryItem& it : items) {
        auto* p = req.add_items();
        switch (it.container) {
        case ItemContainer::Backpack: p->set_container(characterv1::ITEM_CONTAINER_BACKPACK); break;
        case ItemContainer::Equipment: p->set_container(characterv1::ITEM_CONTAINER_EQUIPMENT); break;
        case ItemContainer::Quest: p->set_container(characterv1::ITEM_CONTAINER_QUEST); break;
        case ItemContainer::Resource0: p->set_container(characterv1::ITEM_CONTAINER_RESOURCE0); break;
        case ItemContainer::Resource1: p->set_container(characterv1::ITEM_CONTAINER_RESOURCE1); break;
        case ItemContainer::Resource2: p->set_container(characterv1::ITEM_CONTAINER_RESOURCE2); break;
        }
        p->set_slot(it.slot);
        p->set_item_record_id(it.item_record_id);
        p->set_instance_guid(it.instance_guid);
        p->set_quantity(it.quantity);
        p->set_quality(it.quality);
        p->set_durability(it.durability);
        p->set_created_at_ms(it.created_at_ms);
        if (it.persisted_health) p->set_persisted_health(*it.persisted_health);
        if (it.persisted_mana) p->set_persisted_mana(*it.persisted_mana);
        p->set_lock_expiration(it.lock_expiration);
        p->set_origin_node_id(it.origin_node_id);
        for (const ItemCustomData& d : it.custom_data) {
            auto* out = p->add_custom_data();
            out->set_type(d.type);
            out->set_text(d.text);
        }
    }
}

}  // namespace

CallStatus GrpcServices::save_inventory(const std::string& id, const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, bool with_wallet, const std::vector<ProcessingJob>* jobs,
                                        const std::vector<int64_t>* known_recipes, const std::vector<WarehouseItem>* warehouse, const std::vector<SavedEffect>* effects) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SaveInventoryRequest req;
    req.set_id(id);
    fill_inventory_request(req, items, wallet, with_wallet, jobs, known_recipes, warehouse, effects);
    characterv1::SaveInventoryResponse resp;
    return map_grpc_status(stubs_->character->SaveInventory(&ctx, req, &resp));
}

MailClaimResult GrpcServices::claim_mail_items(const std::string& character_id, const std::vector<MailClaim>& claims, const std::vector<InventoryItem>& items,
                                               const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs, const std::vector<int64_t>& known_recipes,
                                               const std::vector<WarehouseItem>& warehouse) {
    return claim_mail(character_id, claims, {}, items, wallet, jobs, known_recipes, warehouse);
}

MailClaimResult GrpcServices::claim_mail(const std::string& character_id, const std::vector<MailClaim>& claims, const std::vector<MoneyClaim>& money_mails,
                                         const std::vector<InventoryItem>& items, const std::vector<WalletEntry>& wallet, const std::vector<ProcessingJob>& jobs,
                                         const std::vector<int64_t>& known_recipes, const std::vector<WarehouseItem>& warehouse) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::ClaimMailItemsRequest req;
    req.set_character_id(character_id);
    for (const MailClaim& claim : claims) {
        auto* c = req.add_claims();
        c->set_mail_id(claim.mail_id);
        c->set_instance_guid(claim.instance_guid);
    }
    for (const MoneyClaim& money : money_mails) {
        req.add_money_mail_ids(money.mail_id);
        req.add_money_expected_copper(money.copper);
    }
    fill_inventory_request(*req.mutable_inventory(), items, wallet, /*with_wallet=*/true, &jobs, &known_recipes, &warehouse);
    characterv1::ClaimMailItemsResponse resp;
    const grpc::Status s = stubs_->character->ClaimMailItems(&ctx, req, &resp);
    MailClaimResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        r.claimed_before = s.error_code() == grpc::StatusCode::ALREADY_EXISTS;
        return r;
    }
    r.claimed = resp.claimed();
    r.replayed = resp.replayed();
    return r;
}

namespace {

/// Marketplace sales (migration 0031): the outcome a step answers with, in worldd's own form.
MarketOutcome market_outcome_of(characterv1::MarketOutcome o) {
    switch (o) {
    case characterv1::MARKET_OUTCOME_DONE: return MarketOutcome::Done;
    case characterv1::MARKET_OUTCOME_REPLAYED: return MarketOutcome::Replayed;
    case characterv1::MARKET_OUTCOME_LISTING_GONE: return MarketOutcome::ListingGone;
    case characterv1::MARKET_OUTCOME_LISTING_EXPIRED: return MarketOutcome::ListingExpired;
    case characterv1::MARKET_OUTCOME_QUANTITY: return MarketOutcome::Quantity;
    case characterv1::MARKET_OUTCOME_PRICE_CHANGED: return MarketOutcome::PriceChanged;
    case characterv1::MARKET_OUTCOME_RATE_CHANGED: return MarketOutcome::RateChanged;
    case characterv1::MARKET_OUTCOME_OWN_LISTING: return MarketOutcome::OwnListing;
    case characterv1::MARKET_OUTCOME_NOT_EXPIRED: return MarketOutcome::NotExpired;
    default: break;
    }
    return MarketOutcome::Unspecified;
}

}  // namespace

BuyResult GrpcServices::buy_listing(const BuyRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::BuyListingRequest req;
    req.set_purchase_id(request.purchase_id);
    req.set_character_id(request.character_id);
    req.set_listing_id(request.listing_id);
    req.set_quantity(request.quantity);
    req.set_price_per_unit(request.price_per_unit);
    req.set_tax_rate(request.tax_rate);
    req.set_tax(request.tax);
    req.set_item_name(request.item_name);
    fill_inventory_request(*req.mutable_inventory(), request.bags.items, request.bags.wallet, /*with_wallet=*/true, &request.bags.jobs, &request.bags.known_recipes,
                           &request.bags.warehouse);
    characterv1::BuyListingResponse resp;
    const grpc::Status s = stubs_->character->BuyListing(&ctx, req, &resp);
    BuyResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.outcome = market_outcome_of(resp.outcome());
    r.available = resp.available();
    r.seller_id = resp.seller_id();
    if (resp.has_seller_mail()) r.seller_mail = mail_of(resp.seller_mail());
    return r;
}

RemoveResult GrpcServices::remove_listing(const RemoveRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::RemoveListingRequest req;
    req.set_character_id(request.character_id);
    req.set_listing_id(request.listing_id);
    req.set_expected_quantity(request.expected_quantity);
    fill_inventory_request(*req.mutable_inventory(), request.bags.items, request.bags.wallet, /*with_wallet=*/true, &request.bags.jobs, &request.bags.known_recipes,
                           &request.bags.warehouse);
    characterv1::RemoveListingResponse resp;
    const grpc::Status s = stubs_->character->RemoveListing(&ctx, req, &resp);
    RemoveResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.outcome = market_outcome_of(resp.outcome());
    r.available = resp.available();
    return r;
}

ExpireResult GrpcServices::expire_listing(const std::string& listing_id, const std::string& item_name) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::ExpireListingRequest req;
    req.set_listing_id(listing_id);
    req.set_item_name(item_name);
    characterv1::ExpireListingResponse resp;
    const grpc::Status s = stubs_->character->ExpireListing(&ctx, req, &resp);
    ExpireResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.outcome = market_outcome_of(resp.outcome());
    r.seller_id = resp.seller_id();
    if (resp.has_seller_mail()) r.seller_mail = mail_of(resp.seller_mail());
    return r;
}

CommitTradeResult GrpcServices::commit_player_trade(const CommitTradeRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::CommitPlayerTradeRequest req;
    req.set_trade_id(request.trade_id);
    auto fill_side = [](characterv1::SaveInventoryRequest& dst, const TradeSideSnapshot& src) {
        dst.set_id(src.character_id);
        fill_inventory_request(dst, src.items, src.wallet, /*with_wallet=*/true, &src.jobs, &src.known_recipes, &src.warehouse);
    };
    fill_side(*req.mutable_side_a(), request.side_a);
    fill_side(*req.mutable_side_b(), request.side_b);
    req.set_copper_a_to_b(request.copper_a_to_b);
    req.set_copper_b_to_a(request.copper_b_to_a);
    req.set_items_a_to_b(request.items_a_to_b);
    req.set_items_b_to_a(request.items_b_to_a);
    req.set_committed_at_ms(request.committed_at_ms);
    characterv1::CommitPlayerTradeResponse resp;
    const grpc::Status s = stubs_->character->CommitPlayerTrade(&ctx, req, &resp);
    CommitTradeResult r;
    r.status = (s.error_code() == grpc::StatusCode::FAILED_PRECONDITION) ? CallStatus::Refused : map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.replayed = resp.replayed();
    return r;
}

namespace {

void fill_world_crate(characterv1::WorldCrate& dst, const WorldCrate& src) {
    dst.set_crate_guid(src.crate_guid);
    dst.set_item_record_id(src.item_record_id);
    dst.set_crate_record_id(src.crate_record_id);
    dst.set_quality(src.quality);
    dst.set_durability(src.durability);
    dst.set_created_at_ms(src.created_at_ms);
    dst.set_origin_node_id(src.origin_node_id);
    dst.set_dropper_character_id(src.dropper_character_id);
    dst.set_dropper_guid(src.dropper_guid);
    dst.set_x(src.x);
    dst.set_y(src.y);
    dst.set_z(src.z);
    dst.set_yaw(src.yaw);
    dst.set_dropped_at_ms(src.dropped_at_ms);
    dst.set_public_at_ms(src.public_at_ms);
    dst.set_expires_at_ms(src.expires_at_ms);
    for (const ItemCustomData& d : src.custom_data) {
        auto* out = dst.add_custom_data();
        out->set_type(d.type);
        out->set_text(d.text);
    }
}

WorldCrate world_crate_of(const characterv1::WorldCrate& src) {
    WorldCrate c;
    c.crate_guid = src.crate_guid();
    c.item_record_id = src.item_record_id();
    c.crate_record_id = src.crate_record_id();
    c.quality = src.quality();
    c.durability = src.durability();
    c.created_at_ms = src.created_at_ms();
    c.origin_node_id = src.origin_node_id();
    c.dropper_character_id = src.dropper_character_id();
    c.dropper_guid = src.dropper_guid();
    c.x = src.x();
    c.y = src.y();
    c.z = src.z();
    c.yaw = src.yaw();
    c.dropped_at_ms = src.dropped_at_ms();
    c.public_at_ms = src.public_at_ms();
    c.expires_at_ms = src.expires_at_ms();
    for (const auto& d : src.custom_data()) {
        if (d.type() <= 255u) c.custom_data.push_back({static_cast<uint8_t>(d.type()), d.text()});
    }
    return c;
}

WorldCratePickupOutcome crate_pickup_outcome_of(characterv1::WorldCratePickupOutcome o) {
    switch (o) {
    case characterv1::WORLD_CRATE_PICKUP_OUTCOME_OK: return WorldCratePickupOutcome::Ok;
    case characterv1::WORLD_CRATE_PICKUP_OUTCOME_NOT_FOUND: return WorldCratePickupOutcome::NotFound;
    case characterv1::WORLD_CRATE_PICKUP_OUTCOME_LOCKED_TO_DROPPER: return WorldCratePickupOutcome::LockedToDropper;
    case characterv1::WORLD_CRATE_PICKUP_OUTCOME_EXPIRED: return WorldCratePickupOutcome::Expired;
    case characterv1::WORLD_CRATE_PICKUP_OUTCOME_CONFLICT: return WorldCratePickupOutcome::Conflict;
    default: return WorldCratePickupOutcome::Unspecified;
    }
}

void fill_personal_crate_content(characterv1::PersonalCrateContent& dst, const PersonalCrateContent& src) {
    dst.set_slot(src.slot);
    dst.set_dest_x(src.dest_x);
    dst.set_dest_y(src.dest_y);
    dst.set_item_record_id(src.item_record_id);
    dst.set_instance_guid(src.instance_guid);
    dst.set_quantity(src.quantity);
    dst.set_quality(src.quality);
    dst.set_durability(src.durability);
    dst.set_created_at_ms(src.created_at_ms);
    dst.set_origin_node_id(src.origin_node_id);
    for (const ItemCustomData& d : src.custom_data) {
        auto* p = dst.add_custom_data();
        p->set_type(d.type);
        p->set_text(d.text);
    }
}

PersonalCrateContent personal_crate_content_of(const characterv1::PersonalCrateContent& src) {
    PersonalCrateContent c;
    c.slot = src.slot();
    c.dest_x = src.dest_x();
    c.dest_y = src.dest_y();
    c.item_record_id = src.item_record_id();
    c.instance_guid = src.instance_guid();
    c.quantity = src.quantity();
    c.quality = src.quality();
    c.durability = src.durability();
    c.created_at_ms = src.created_at_ms();
    c.origin_node_id = src.origin_node_id();
    for (const auto& d : src.custom_data()) {
        if (d.type() <= 255u) c.custom_data.push_back({static_cast<uint8_t>(d.type()), d.text()});
    }
    return c;
}

WorldCrateCrackOutcome crate_crack_outcome_of(characterv1::WorldCrateCrackOutcome o) {
    switch (o) {
    case characterv1::WORLD_CRATE_CRACK_OUTCOME_OK: return WorldCrateCrackOutcome::Ok;
    case characterv1::WORLD_CRATE_CRACK_OUTCOME_NOT_FOUND: return WorldCrateCrackOutcome::NotFound;
    case characterv1::WORLD_CRATE_CRACK_OUTCOME_LOCKED_TO_DROPPER: return WorldCrateCrackOutcome::LockedToDropper;
    case characterv1::WORLD_CRATE_CRACK_OUTCOME_EXPIRED: return WorldCrateCrackOutcome::Expired;
    default: return WorldCrateCrackOutcome::Unspecified;
    }
}

}  // namespace

DropWorldCrateResult GrpcServices::drop_world_crate(const DropWorldCrateRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::DropWorldCrateRequest req;
    req.set_character_id(request.character_id);
    fill_world_crate(*req.mutable_crate(), request.crate);
    fill_inventory_request(*req.mutable_inventory(), request.bags.items, request.bags.wallet, /*with_wallet=*/true,
                           &request.bags.jobs, &request.bags.known_recipes, &request.bags.warehouse,
                           request.bags.replace_effects ? &request.bags.effects : nullptr);
    characterv1::DropWorldCrateResponse resp;
    const grpc::Status s = stubs_->character->DropWorldCrate(&ctx, req, &resp);
    DropWorldCrateResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.replayed = resp.replayed();
    return r;
}

PickupWorldCrateResult GrpcServices::pickup_world_crate(const PickupWorldCrateRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::PickupWorldCrateRequest req;
    req.set_character_id(request.character_id);
    req.set_crate_guid(request.crate_guid);
    req.set_now_ms(request.now_ms);
    fill_inventory_request(*req.mutable_inventory(), request.bags.items, request.bags.wallet, /*with_wallet=*/true,
                           &request.bags.jobs, &request.bags.known_recipes, &request.bags.warehouse,
                           request.bags.replace_effects ? &request.bags.effects : nullptr);
    characterv1::PickupWorldCrateResponse resp;
    const grpc::Status s = stubs_->character->PickupWorldCrate(&ctx, req, &resp);
    PickupWorldCrateResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.outcome = crate_pickup_outcome_of(resp.outcome());
    if (resp.has_crate()) r.crate = world_crate_of(resp.crate());
    return r;
}

ListWorldCratesResult GrpcServices::list_world_crates(int64_t now_ms) {
    grpc::ClientContext ctx;
    prepare(ctx);
    characterv1::ListWorldCratesRequest req;
    req.set_now_ms(now_ms);
    characterv1::ListWorldCratesResponse resp;
    const grpc::Status s = stubs_->character->ListWorldCrates(&ctx, req, &resp);
    ListWorldCratesResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.crates.reserve(static_cast<size_t>(resp.crates_size()));
    for (const auto& c : resp.crates()) r.crates.push_back(world_crate_of(c));
    return r;
}

ExpireWorldCratesResult GrpcServices::expire_world_crates(int64_t now_ms) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::ExpireWorldCratesRequest req;
    req.set_now_ms(now_ms);
    characterv1::ExpireWorldCratesResponse resp;
    const grpc::Status s = stubs_->character->ExpireWorldCrates(&ctx, req, &resp);
    ExpireWorldCratesResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.expired_crate_guids.reserve(static_cast<size_t>(resp.expired_crate_guids_size()));
    for (const std::string& g : resp.expired_crate_guids()) r.expired_crate_guids.push_back(g);
    return r;
}

FetchPersonalCrateResult GrpcServices::fetch_personal_crate(const std::string& crate_guid) {
    grpc::ClientContext ctx;
    prepare(ctx);
    characterv1::FetchPersonalCrateRequest req;
    req.set_crate_guid(crate_guid);
    characterv1::FetchPersonalCrateResponse resp;
    const grpc::Status s = stubs_->character->FetchPersonalCrate(&ctx, req, &resp);
    FetchPersonalCrateResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.contents.reserve(static_cast<size_t>(resp.contents_size()));
    for (const auto& c : resp.contents()) r.contents.push_back(personal_crate_content_of(c));
    return r;
}

PackPersonalCrateResult GrpcServices::pack_personal_crate(const PackPersonalCrateRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::PackPersonalCrateRequest req;
    req.set_character_id(request.character_id);
    req.set_crate_guid(request.crate_guid);
    for (const PersonalCrateContent& c : request.contents) {
        fill_personal_crate_content(*req.add_contents(), c);
    }
    fill_inventory_request(*req.mutable_inventory(), request.bags.items, request.bags.wallet, /*with_wallet=*/true,
                           &request.bags.jobs, &request.bags.known_recipes, &request.bags.warehouse,
                           request.bags.replace_effects ? &request.bags.effects : nullptr);
    characterv1::PackPersonalCrateResponse resp;
    const grpc::Status s = stubs_->character->PackPersonalCrate(&ctx, req, &resp);
    PackPersonalCrateResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.replayed = resp.replayed();
    return r;
}

UnpackPersonalCrateResult GrpcServices::unpack_personal_crate(const UnpackPersonalCrateRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::UnpackPersonalCrateRequest req;
    req.set_character_id(request.character_id);
    req.set_crate_guid(request.crate_guid);
    fill_inventory_request(*req.mutable_inventory(), request.bags.items, request.bags.wallet, /*with_wallet=*/true,
                           &request.bags.jobs, &request.bags.known_recipes, &request.bags.warehouse,
                           request.bags.replace_effects ? &request.bags.effects : nullptr);
    characterv1::UnpackPersonalCrateResponse resp;
    const grpc::Status s = stubs_->character->UnpackPersonalCrate(&ctx, req, &resp);
    UnpackPersonalCrateResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.replayed = resp.replayed();
    r.contents.reserve(static_cast<size_t>(resp.contents_size()));
    for (const auto& c : resp.contents()) r.contents.push_back(personal_crate_content_of(c));
    return r;
}

CrackWorldCrateResult GrpcServices::crack_world_crate(const CrackWorldCrateRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::CrackWorldCrateRequest req;
    req.set_crate_guid(request.crate_guid);
    req.set_now_ms(request.now_ms);
    characterv1::CrackWorldCrateResponse resp;
    const grpc::Status s = stubs_->character->CrackWorldCrate(&ctx, req, &resp);
    CrackWorldCrateResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.outcome = crate_crack_outcome_of(resp.outcome());
    if (resp.has_crate()) r.crate = world_crate_of(resp.crate());
    r.contents.reserve(static_cast<size_t>(resp.contents_size()));
    for (const auto& c : resp.contents()) r.contents.push_back(personal_crate_content_of(c));
    return r;
}

StorefrontResult GrpcServices::set_storefront(const StorefrontRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::SetStorefrontDescriptionRequest req;
    req.set_character_id(request.character_id);
    req.set_node(request.node);
    req.set_description(request.description);
    characterv1::SetStorefrontDescriptionResponse resp;
    const grpc::Status s = stubs_->character->SetStorefrontDescription(&ctx, req, &resp);
    StorefrontResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    switch (resp.outcome()) {
    case characterv1::STOREFRONT_OUTCOME_DONE: r.outcome = StorefrontOutcome::Done; break;
    case characterv1::STOREFRONT_OUTCOME_UNCHANGED: r.outcome = StorefrontOutcome::Unchanged; break;
    case characterv1::STOREFRONT_OUTCOME_NO_LISTING: r.outcome = StorefrontOutcome::NoListing; break;
    default: r.outcome = StorefrontOutcome::Unspecified; break;
    }
    r.description = resp.description();
    r.header_raises = resp.header_raises();
    return r;
}

CharacterApi::CommodityTurnInsResult GrpcServices::get_commodity_turnins(int32_t window_days, int64_t node_guid) {
    grpc::ClientContext ctx;
    prepare(ctx);
    characterv1::GetCommodityTurnInsRequest req;
    req.set_window_days(window_days);
    req.set_node_guid(node_guid);
    characterv1::GetCommodityTurnInsResponse resp;
    CommodityTurnInsResult r;
    r.status = map_grpc_status(stubs_->character->GetCommodityTurnIns(&ctx, req, &resp));
    if (r.status == CallStatus::Ok) {
        r.counts.reserve(static_cast<size_t>(resp.counts_size()));
        for (const auto& c : resp.counts()) {
            r.counts.push_back({c.node_guid(), c.item_record_id(), c.count()});
        }
    }
    return r;
}

CharacterApi::RecordCommodityTurnInResult GrpcServices::record_commodity_turnin(int64_t node_guid, int64_t item_record_id, int32_t delta, int64_t recorded_at_ms, int32_t window_days) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::RecordCommodityTurnInRequest req;
    req.set_node_guid(node_guid);
    req.set_item_record_id(item_record_id);
    req.set_delta(delta);
    req.set_recorded_at_ms(recorded_at_ms);
    req.set_window_days(window_days);
    characterv1::RecordCommodityTurnInResponse resp;
    RecordCommodityTurnInResult r;
    r.status = map_grpc_status(stubs_->character->RecordCommodityTurnIn(&ctx, req, &resp));
    if (r.status == CallStatus::Ok) r.total_count = resp.total_count();
    return r;
}
// ~ Cyb - C O A ~

namespace {

void fill_guild_war_state(characterv1::GuildWarState& out, const GuildWarRecord& w) {
    out.set_war_guid(w.war_guid);
    out.set_war_record_id(w.war_record_id);
    out.set_war_type(w.war_type);
    out.set_declaring_guild_id(w.declaring_guild_id);
    out.set_target_guild_id(w.target_guild_id);
    out.set_declaring_guild_name(w.declaring_guild_name);
    out.set_target_guild_name(w.target_guild_name);
    out.set_current_phase(w.current_phase);
    out.set_date_started_ms(w.date_started_ms);
    out.set_date_ended_ms(w.date_ended_ms);
    out.set_date_phase_started_ms(w.date_phase_started_ms);
    out.set_phase_duration_ms(w.phase_duration_ms);
    out.set_declaring_score(w.declaring_score);
    out.set_declaring_phase_score(w.declaring_phase_score);
    out.set_target_score(w.target_score);
    out.set_target_phase_score(w.target_phase_score);
    out.set_kill_cap(w.kill_cap);
    out.set_end_reason(w.end_reason);
    out.set_surrendering_guild_id(w.surrendering_guild_id);
    out.set_winner_guild_id(w.winner_guild_id);
}

GuildWarRecord guild_war_of(const characterv1::GuildWarState& w) {
    GuildWarRecord out;
    out.war_guid = w.war_guid();
    out.war_record_id = w.war_record_id();
    out.war_type = w.war_type();
    out.declaring_guild_id = w.declaring_guild_id();
    out.target_guild_id = w.target_guild_id();
    out.declaring_guild_name = w.declaring_guild_name();
    out.target_guild_name = w.target_guild_name();
    out.current_phase = w.current_phase();
    out.date_started_ms = w.date_started_ms();
    out.date_ended_ms = w.date_ended_ms();
    out.date_phase_started_ms = w.date_phase_started_ms();
    out.phase_duration_ms = w.phase_duration_ms();
    out.declaring_score = w.declaring_score();
    out.declaring_phase_score = w.declaring_phase_score();
    out.target_score = w.target_score();
    out.target_phase_score = w.target_phase_score();
    out.kill_cap = w.kill_cap();
    out.end_reason = w.end_reason();
    out.surrendering_guild_id = w.surrendering_guild_id();
    out.winner_guild_id = w.winner_guild_id();
    return out;
}

void fill_war_player_stat(characterv1::GuildWarPlayerStat& out, const GuildWarPlayerStatRecord& st) {
    out.set_war_guid(st.war_guid);
    out.set_character_id(st.character_id);
    out.set_guild_id(st.guild_id);
    out.set_character_name(st.character_name);
    out.set_killing_blows(st.killing_blows);
    out.set_deaths(st.deaths);
    out.set_assists(st.assists);
    out.set_damage_done(st.damage_done);
    out.set_damage_taken(st.damage_taken);
    out.set_healing_done(st.healing_done);
    out.set_victory_points(st.victory_points);
}

GuildWarPlayerStatRecord war_player_stat_of(const characterv1::GuildWarPlayerStat& st) {
    GuildWarPlayerStatRecord out;
    out.war_guid = st.war_guid();
    out.character_id = st.character_id();
    out.guild_id = st.guild_id();
    out.character_name = st.character_name();
    out.killing_blows = st.killing_blows();
    out.deaths = st.deaths();
    out.assists = st.assists();
    out.damage_done = st.damage_done();
    out.damage_taken = st.damage_taken();
    out.healing_done = st.healing_done();
    out.victory_points = st.victory_points();
    return out;
}

}  // namespace

DeclareGuildWarResult GrpcServices::declare_guild_war(const DeclareGuildWarRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::DeclareGuildWarRequest req;
    req.set_character_id(request.character_id);
    fill_guild_war_state(*req.mutable_war(), request.war);
    req.set_consumed_at_ms(request.consumed_at_ms);
    req.set_charge_recovery_ms(request.charge_recovery_ms);
    req.set_max_charges(request.max_charges);
    req.set_max_active_wars(request.max_active_wars);
    req.set_update_inventory(request.update_inventory);
    if (request.update_inventory) {
        req.mutable_inventory()->set_id(request.character_id);
        fill_inventory_request(*req.mutable_inventory(), request.bags.items, request.bags.wallet, /*with_wallet=*/true,
                               &request.bags.jobs, &request.bags.known_recipes, &request.bags.warehouse,
                               request.bags.replace_effects ? &request.bags.effects : nullptr);
    }
    characterv1::DeclareGuildWarResponse resp;
    const grpc::Status s = stubs_->character->DeclareGuildWar(&ctx, req, &resp);
    DeclareGuildWarResult r;
    r.status = (s.error_code() == grpc::StatusCode::FAILED_PRECONDITION) ? CallStatus::Refused : map_grpc_status(s);
    if (r.status == CallStatus::Ok) {
        r.replayed = resp.replayed();
        if (resp.has_war()) r.war = guild_war_of(resp.war());
        return r;
    }
    r.reason = s.error_message();
    switch (s.error_code()) {
    case grpc::StatusCode::PERMISSION_DENIED:
        r.refusal = DeclareGuildWarRefusal::PermissionDenied;
        break;
    case grpc::StatusCode::ALREADY_EXISTS:
        r.refusal = DeclareGuildWarRefusal::AlreadyActive;
        break;
    case grpc::StatusCode::NOT_FOUND:
        r.refusal = DeclareGuildWarRefusal::NotFound;
        break;
    case grpc::StatusCode::FAILED_PRECONDITION:
        if (r.reason.find("charges exhausted") != std::string::npos) r.refusal = DeclareGuildWarRefusal::ChargesExhausted;
        else if (r.reason.find("active war cap") != std::string::npos) r.refusal = DeclareGuildWarRefusal::ActiveCap;
        else r.refusal = DeclareGuildWarRefusal::Other;
        break;
    case grpc::StatusCode::INVALID_ARGUMENT:
        r.refusal = DeclareGuildWarRefusal::Other;
        break;
    default:
        break;
    }
    return r;
}

UpdateGuildWarStateResult GrpcServices::update_guild_war_state(const UpdateGuildWarStateRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::UpdateGuildWarStateRequest req;
    req.set_war_guid(request.war_guid);
    req.set_current_phase(request.current_phase);
    req.set_date_phase_started_ms(request.date_phase_started_ms);
    req.set_phase_duration_ms(request.phase_duration_ms);
    req.set_declaring_score(request.declaring_score);
    req.set_declaring_phase_score(request.declaring_phase_score);
    req.set_target_score(request.target_score);
    req.set_target_phase_score(request.target_phase_score);
    characterv1::UpdateGuildWarStateResponse resp;
    const grpc::Status s = stubs_->character->UpdateGuildWarState(&ctx, req, &resp);
    UpdateGuildWarStateResult r;
    r.status = map_grpc_status(s);
    if (r.status == CallStatus::Ok) r.updated = resp.updated();
    else r.reason = s.error_message();
    return r;
}

FlushGuildWarStatsResult GrpcServices::flush_guild_war_stats(const FlushGuildWarStatsRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::FlushGuildWarStatsRequest req;
    req.set_war_guid(request.war_guid);
    req.set_declaring_score(request.declaring_score);
    req.set_declaring_phase_score(request.declaring_phase_score);
    req.set_target_score(request.target_score);
    req.set_target_phase_score(request.target_phase_score);
    for (const auto& st : request.stats) fill_war_player_stat(*req.add_stats(), st);
    characterv1::FlushGuildWarStatsResponse resp;
    const grpc::Status s = stubs_->character->FlushGuildWarStats(&ctx, req, &resp);
    FlushGuildWarStatsResult r;
    r.status = map_grpc_status(s);
    if (r.status == CallStatus::Ok) r.updated = resp.updated();
    else r.reason = s.error_message();
    return r;
}

FinishGuildWarResult GrpcServices::finish_guild_war(const FinishGuildWarRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::FinishGuildWarRequest req;
    req.set_war_guid(request.war_guid);
    req.set_end_reason(request.end_reason);
    req.set_date_ended_ms(request.date_ended_ms);
    req.set_surrendering_guild_id(request.surrendering_guild_id);
    req.set_declaring_score(request.declaring_score);
    req.set_declaring_phase_score(request.declaring_phase_score);
    req.set_target_score(request.target_score);
    req.set_target_phase_score(request.target_phase_score);
    for (const auto& st : request.final_stats) fill_war_player_stat(*req.add_final_stats(), st);
    characterv1::FinishGuildWarResponse resp;
    const grpc::Status s = stubs_->character->FinishGuildWar(&ctx, req, &resp);
    FinishGuildWarResult r;
    r.status = map_grpc_status(s);
    if (r.status == CallStatus::Ok) {
        r.transitioned = resp.transitioned();
        if (resp.has_war()) r.war = guild_war_of(resp.war());
    } else {
        r.reason = s.error_message();
    }
    return r;
}

ListGuildWarsResult GrpcServices::list_guild_wars(int64_t now_ms, int64_t charge_recovery_ms,
                                                                const std::string& guild_id, bool include_history) {
    grpc::ClientContext ctx;
    prepare(ctx, timeout_);
    characterv1::ListGuildWarsRequest req;
    req.set_now_ms(now_ms);
    req.set_charge_recovery_ms(charge_recovery_ms);
    req.set_guild_id(guild_id);
    req.set_include_history(include_history);
    characterv1::ListGuildWarsResponse resp;
    const grpc::Status s = stubs_->character->ListGuildWars(&ctx, req, &resp);
    ListGuildWarsResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    for (const auto& w : resp.wars()) r.wars.push_back(guild_war_of(w));
    for (const auto& ch : resp.charges()) r.charges.push_back({ch.guild_id(), ch.consumed_at_ms(), ch.war_guid()});
    for (const auto& st : resp.player_stats()) r.player_stats.push_back(war_player_stat_of(st));
    for (const auto& os : resp.org_stats()) {
        r.org_stats.push_back({os.guild_id(), os.guild_name(), os.wins(), os.losses(), os.ties(),
                               os.wars_declared(), os.wars_received(), os.total_kills(), os.total_deaths()});
    }
    for (const auto& mid : resp.missing_guild_ids()) r.missing_guild_ids.push_back(mid);
    return r;
}

ListGuildWarHistoryResult GrpcServices::list_guild_war_history(const ListGuildWarHistoryRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, timeout_);
    characterv1::ListGuildWarHistoryRequest req;
    req.set_guild_id(request.guild_id);
    req.set_war_type(request.war_type);
    req.set_limit(request.limit);
    req.set_offset(request.offset);
    characterv1::ListGuildWarHistoryResponse resp;
    const grpc::Status s = stubs_->character->ListGuildWarHistory(&ctx, req, &resp);
    ListGuildWarHistoryResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.total_count = resp.total_count();
    r.wars.reserve(static_cast<size_t>(resp.wars_size()));
    for (const auto& w : resp.wars()) r.wars.push_back(guild_war_of(w));
    return r;
}

GetGuildWarPlayerStatsResult GrpcServices::get_guild_war_player_stats(const std::string& war_guid, const std::string& character_id) {
    grpc::ClientContext ctx;
    prepare(ctx, timeout_);
    characterv1::GetGuildWarPlayerStatsRequest req;
    req.set_war_guid(war_guid);
    req.set_character_id(character_id);
    characterv1::GetGuildWarPlayerStatsResponse resp;
    const grpc::Status s = stubs_->character->GetGuildWarPlayerStats(&ctx, req, &resp);
    GetGuildWarPlayerStatsResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.found = resp.found();
    if (r.found && resp.has_stats()) r.stats = war_player_stat_of(resp.stats());
    return r;
}

ListGuildOrgWarStatsResult GrpcServices::list_guild_org_war_stats(int32_t war_type, int32_t limit) {
    grpc::ClientContext ctx;
    prepare(ctx, timeout_);
    characterv1::ListGuildOrgWarStatsRequest req;
    req.set_war_type(war_type);
    req.set_limit(limit);
    characterv1::ListGuildOrgWarStatsResponse resp;
    const grpc::Status s = stubs_->character->ListGuildOrgWarStats(&ctx, req, &resp);
    ListGuildOrgWarStatsResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.stats.reserve(static_cast<size_t>(resp.stats_size()));
    for (const auto& os : resp.stats()) {
        r.stats.push_back({os.guild_id(), os.guild_name(), os.wins(), os.losses(), os.ties(),
                           os.wars_declared(), os.wars_received(), os.total_kills(), os.total_deaths()});
    }
    return r;
}

RemoveGuildWarChargesResult GrpcServices::remove_guild_war_charges(const RemoveGuildWarChargesRequest& request) {
    grpc::ClientContext ctx;
    prepare(ctx, save_timeout_);
    characterv1::RemoveGuildWarChargesRequest req;
    req.set_guild_id(request.guild_id);
    req.set_count(request.count);
    req.set_now_ms(request.now_ms);
    req.set_charge_recovery_ms(request.charge_recovery_ms);
    characterv1::RemoveGuildWarChargesResponse resp;
    const grpc::Status s = stubs_->character->RemoveGuildWarCharges(&ctx, req, &resp);
    RemoveGuildWarChargesResult r;
    r.status = map_grpc_status(s);
    if (r.status != CallStatus::Ok) {
        r.reason = s.error_message();
        return r;
    }
    r.removed_count = resp.removed_count();
    r.remaining_charges.reserve(static_cast<size_t>(resp.remaining_charges_size()));
    for (const auto& ch : resp.remaining_charges()) {
        r.remaining_charges.push_back({ch.guild_id(), ch.consumed_at_ms(), ch.war_guid()});
    }
    return r;
}

RegisterResult GrpcServices::register_server(const std::string& address,
                                             const std::vector<std::string>& regions) {
    grpc::ClientContext ctx;
    prepare(ctx);
    meshv1::RegisterRequest req;
    req.set_address(address);
    for (const auto& region : regions) req.add_regions(region);
    meshv1::RegisterResponse resp;
    RegisterResult r;
    r.status = map_grpc_status(stubs_->mesh->Register(&ctx, req, &resp));
    if (r.status == CallStatus::Ok) {
        r.server_id = resp.server_id();
        r.heartbeat_interval_ms = resp.heartbeat_interval_ms();
    }
    return r;
}

CallStatus GrpcServices::heartbeat(uint32_t server_id) {
    grpc::ClientContext ctx;
    prepare(ctx);
    meshv1::HeartbeatRequest req;
    req.set_server_id(server_id);
    meshv1::HeartbeatResponse resp;
    return map_grpc_status(stubs_->mesh->Heartbeat(&ctx, req, &resp));
}

}}} // namespace aoc::worldd::svc
