// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_crate_sell.cpp
//
//  Crate sell window (ServerOpenCrateSellWindow -> ClientOpenCrateSellWindow),
//  interactable routing for Commodity Crate vendors (only on input 0 = Sell
//  Crate; Storage Clerks stay dedicated to warehouse dialogue; construction
//  crates are strictly for building sites and refused on all sale paths), and
//  server-authoritative sale of Equipment slot 53 (CargoHold) trade crates via
//  ServerHandleVendorTransaction across Money, Node Currency, and carried-item
//  currency tiers (Guild Seals of Valor and Seal of Design / Verdant Flux).
// ============================================================================
#include "session/player_session.h"

#include "content/content_db.h"
#include "items/currency.h"
#include "items/wallet.h"
#include "protocol/repl/codecs/commodity_codec.h"
#include "vendor/crate_pricing.h"
#include "world/city_nodes.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
namespace schema = ::aoc::protocol::schema;

namespace {

constexpr double kNearestNodeFallbackCm = 50000.0;

bool within_crate_vendor_range(const GoodPosition& at, const world::WorldActor& npc) {
    const double dx = npc.x - at.x;
    const double dy = npc.y - at.y;
    const double dz = npc.z - at.z;
    return dx * dx + dy * dy + dz * dz < vendor::kShopRangeCm * vendor::kShopRangeCm;
}

const items::CurrencyTier* find_carried_tier(const items::CurrencyTable* table, int64_t tier_guid) {
    if (!table || tier_guid <= 0) return nullptr;
    for (const items::CurrencyTier& t : table->tiers()) {
        if (t.guid == tier_guid) return t.carried ? &t : nullptr;
    }
    return nullptr;
}

bool is_supported_crate_currency(const items::CurrencyTable* table, int64_t tier_guid) {
    return tier_guid == items::kMoneyTier || tier_guid == items::kNodeCurrencyTier || find_carried_tier(table, tier_guid) != nullptr;
}

}  // namespace

int64_t PlayerSession::crate_vendor_of(const world::WorldActor& npc) const {
    if (npc.kind != world::ActorKind::Npc || npc.npc.is_gm_vendor) return 0;
    // When an InteractableComponentDef is present, trust it strictly: Node_Storage_NPC carries
    // Node_Vendor_ConstructionCrates in data alongside ICD_Node_Manager_StorageClerk, and must
    // always open Storage Clerk dialogue / Warehouse rather than the Crate Sell Window.
    if (npc.npc.interactable_def != 0) return vendor::crate_vendor_for_icd(npc.npc.interactable_def);
    return vendor::is_crate_vendor(npc.npc.vendor_guid) ? npc.npc.vendor_guid : 0;
}

int64_t PlayerSession::crate_node_of(const world::WorldActor& npc) const {
    const int64_t zoi_node = citizenship_node_at(npc.x, npc.y).first;
    if (zoi_node > 0) return zoi_node;
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    if (!nodes) return 0;
    int64_t best_guid = 0;
    double best_d2 = kNearestNodeFallbackCm * kNearestNodeFallbackCm;
    for (const world::CityNodeInfo& n : nodes->nodes()) {
        const double dx = npc.x - n.x;
        const double dy = npc.y - n.y;
        const double d2 = dx * dx + dy * dy;
        if (d2 <= best_d2) {
            best_d2 = d2;
            best_guid = n.guid;
        }
    }
    return best_guid;
}

bool PlayerSession::try_interact_crate_vendor(Connection& conn, const world::WorldActor& npc, uint16_t input_index, Clock::time_point now) {
    // Only InteractInput1 (zone == 0) is Sell Crate on all 7 commodity vendor ICDs.
    // Input 1 (*_Inventory) and input 2 (OpenDialogueV2) fall through to regular shop/dialogue handling.
    if (input_index != 0) return false;
    if (npc.kind == world::ActorKind::Npc && !npc.npc.is_gm_vendor &&
        (npc.npc.interactable_def == vendor::kIcdConstructionCrateVendor ||
         (npc.npc.interactable_def == 0 && vendor::is_construction_crate_vendor(npc.npc.vendor_guid)))) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "construction crates are for building construction and cannot be sold", now);
        return true;
    }
    const int64_t vendor_def = crate_vendor_of(npc);
    if (vendor_def == 0) return false;

    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    const svc::InventoryItem* carried = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);

    const GoodPosition at = checker_.good();
    if (!within_crate_vendor_range(at, npc)) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "the crate vendor is out of range (must be within 12 m)", now);
        return true;
    }

    if (!shops || !db) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "worldd has no crate vendor data", now);
        return true;
    }

    if (!carried) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "you are not carrying a crate to sell", now);
        return true;
    }

    const content::VendorData::Def* def = shops->def(vendor_def);
    if (!def) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "the crate vendor definition is unknown", now);
        return true;
    }
    std::string err;
    const auto facts = db->item_sale(carried->item_record_id, err);
    std::string why;
    if (!facts) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", err.empty() ? "cannot read crate item data" : err, now);
        return true;
    }
    if (vendor::is_construction_crate_tags(facts->tags)) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "construction crates are for building construction and cannot be sold", now);
        return true;
    }
    if (!vendor::is_sellable(shops->data(), *def, carried->item_record_id, *facts, why)) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "this vendor does not buy that crate: " + why, now);
        return true;
    }
    const int64_t currency_tier = vendor::resolve_crate_currency_tier(*facts, carried->quality);
    if (currency_tier == 0 || !is_supported_crate_currency(world_->currencies(), currency_tier)) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerInteractWithInteractableComponent", "this crate pays in a currency tier that is not supported yet", now);
        return true;
    }

    open_crate_sell_window(conn, npc, vendor_def, now);
    return true;
}

void PlayerSession::open_crate_sell_window(Connection& conn, const world::WorldActor& npc, int64_t vendor_def, Clock::time_point now) {
    if (!room_for(1)) return;
    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!shops || !db) return;

    break_stealth_for_action(conn, now);
    vendor_actor_ = npc.id;
    vendor_def_ = vendor_def;
    vendor_by_talk_ = false;
    ++vendor_opens_;
    ++crate_window_opens_;

    const int64_t dest_node = crate_node_of(npc);
    repl::OpenCrateSellWindow win;
    win.vendor_def = vendor_def;
    win.vendor = npc.actor.guid;

    vendor::CrateQuoteInput base_in;
    base_in.vendor_def = vendor_def;
    base_in.dest_node_guid = dest_node;
    base_in.character_level = progress_.level;
    base_in.currency_tier = 0;
    base_in.nodes = world_->city_nodes();
    base_in.regions = world_->economic_regions();
    base_in.stat_bundle = world_->stat_bundle();

    const svc::InventoryItem* carried = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold);
    std::optional<content::ItemSaleFacts> facts;
    if (carried) {
        std::string err;
        facts = db->item_sale(carried->item_record_id, err);
        base_in.item_record_id = carried->item_record_id;
        base_in.quality = carried->quality;
        base_in.origin_node_guid = carried->origin_node_id;
        base_in.fish_weight_kg = vendor::parse_fish_custom_data(carried->custom_data, svc::kCustomDataFishWeight);
        base_in.fish_length_cm = vendor::parse_fish_custom_data(carried->custom_data, svc::kCustomDataFishLength);
        if (facts) base_in.currency_tier = vendor::resolve_crate_currency_tier(*facts, carried->quality);
        if (vendor::is_commodity_crate_vendor(vendor_def)) {
            const int32_t recent = world_->commodity_turnin_count(dest_node, carried->item_record_id);
            win.sell_counts.entries.push_back({carried->item_record_id, recent});
        }
    }

    win.costs_per_node = vendor::build_commodity_costs_per_node(
        shops->data(),
        facts ? &*facts : nullptr,
        base_in,
        [this, item_id = carried ? carried->item_record_id : 0](int64_t node_guid) {
            return world_ && item_id > 0 ? world_->commodity_turnin_count(node_guid, item_id) : 0;
        });

    spdlog::log(level_for(vendor_logged_), "[session] {}: opens crate sell window {} of {} at node {} (currency {}, {} node quote(s))",
                name(), vendor_def, npc.npc.name, dest_node, base_in.currency_tier, win.costs_per_node.nodes.size());

    queue("ClientOpenCrateSellWindow",
          [win = std::move(win)](bootstrap::PlayerBootstrap& pb) {
              return pb.citizenship_call("ClientOpenCrateSellWindow",
                                         [&win](const schema::RpcSchema& rpc) { return repl::client_open_crate_sell_window_params(rpc, win); });
          },
          conn, /*must_build=*/true);
}

void PlayerSession::on_open_crate_sell_window(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto vendor_guid = repl::parse_open_crate_sell_window(rpc.call);
    if (!vendor_guid) {
        if (!vendor_unreadable_logged_) {
            vendor_unreadable_logged_ = true;
            spdlog::warn("[session] {}: a ServerOpenCrateSellWindow does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!within_budget(vendor_budget_, "ServerOpenCrateSellWindow", now) || !room_for(2)) return;
    const auto refuse = [&](const std::string& why) {
        ++vendor_refused_;
        refuse_item_request(conn, "ServerOpenCrateSellWindow", why, now);
    };
    if (dead_) return refuse("the character is dead");
    if (!registry_) return refuse("the world has no actors");
    const world::WorldActor* npc = registry_->find(vendor_guid->ObjectId);
    if (!npc || npc->kind != world::ActorKind::Npc) return refuse("the requested crate vendor does not exist");
    if (view_ && view_->state_of(npc->id) != world::ClientState::Awake) return refuse("the client does not have that crate vendor open");
    const int64_t vendor_def = crate_vendor_of(*npc);
    if (vendor_def == 0) return refuse("that NPC is not a crate vendor");
    if (!within_crate_vendor_range(checker_.good(), *npc)) return refuse("the crate vendor is out of range (must be within 12 m)");
    if (!world_ || !world_->town_shops() || !world_->content()) return refuse("worldd has no crate vendor data");
    if (const svc::InventoryItem* carried = inventory_.at(svc::ItemContainer::Equipment, items::equip::CargoHold)) {
        std::string err;
        if (const auto facts = world_->content()->item_sale(carried->item_record_id, err); facts && vendor::is_construction_crate_tags(facts->tags)) {
            return refuse("construction crates are for building construction and cannot be sold");
        }
    }
    open_crate_sell_window(conn, *npc, vendor_def, now);
}

void PlayerSession::sell_carried_crate(Connection& conn, const repl::VendorTransactionCart& cart, Clock::time_point now) {
    const char* what = "ServerHandleVendorTransaction";
    const auto refuse = [&](const std::string& why) {
        ++vendor_refused_;
        refuse_item_request(conn, what, why, now);
    };
    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!shops || !db) return refuse("worldd has no crate vendor data");
    if (bags_commit_pending()) return refuse(bags_commit_refusal());
    if (world_bags_saving()) {
        return refuse(world_->trade_saving(character_id_)
                          ? "a player trade commit is in progress"
                          : "a ground crate commit is in progress");
    }
    if (world_->market_saving(character_id_)) return refuse("a marketplace commit is in progress");
    if (node_bags_in_flight()) return refuse("bags are being saved for a node action: try again in a moment");
    if (!room_for(8)) return;
    if (cart.instances.size() != 1) return refuse("a crate sale must name exactly one carried crate");

    const std::string guid = items::guid_hex(cart.instances.front());
    const svc::InventoryItem* held = inventory_.find_guid(guid);
    if (!held) return refuse("an item that is in none of this character's bags");
    if (held->container != svc::ItemContainer::Equipment || held->slot != items::equip::CargoHold) {
        return refuse("only a carried crate in the cargo slot can be sold to this vendor");
    }

    const world::WorldActor* keeper = registry_ ? registry_->find(vendor_actor_) : nullptr;
    if (!keeper) return refuse("the crate vendor is gone");
    const int64_t dest_node = crate_node_of(*keeper);

    std::string err;
    const auto facts = db->item_sale(held->item_record_id, err);
    if (!facts) return refuse(err.empty() ? "cannot read crate item data" : err);

    const int64_t currency_tier = vendor::resolve_crate_currency_tier(*facts, held->quality);
    if (currency_tier == 0) return refuse("the crate has no selling currency at its rarity");

    vendor::CrateQuoteInput in;
    in.vendor_def = vendor_def_;
    in.item_record_id = held->item_record_id;
    in.quality = held->quality;
    in.origin_node_guid = held->origin_node_id;
    in.dest_node_guid = dest_node;
    in.turnin_count = world_->commodity_turnin_count(dest_node, held->item_record_id);
    in.character_level = progress_.level;
    in.currency_tier = currency_tier;
    in.nodes = world_->city_nodes();
    in.regions = world_->economic_regions();
    in.fish_weight_kg = vendor::parse_fish_custom_data(held->custom_data, svc::kCustomDataFishWeight);
    in.fish_length_cm = vendor::parse_fish_custom_data(held->custom_data, svc::kCustomDataFishLength);
    in.stat_bundle = world_->stat_bundle();

    const vendor::SaleQuote quote = vendor::quote_crate_sale(shops->data(), *facts, in);
    if (!quote.ok) return refuse("crate " + std::to_string(held->item_record_id) + " is not sold: " + quote.refusal);

    const svc::InventoryItem crate_copy = *held;
    items::Outcome all_events;
    all_events.ok = true;
    bool wallet_updated = false;
    int64_t balance_before = 0;
    int64_t balance_after = 0;

    if (currency_tier == items::kMoneyTier) {
        if (quote.total > wallet_.room()) {
            return refuse("the crate sale comes to " + std::to_string(quote.total) + " copper and the purse holds " +
                          std::to_string(wallet_.copper()) + " of at most " + std::to_string(items::kMoneyCap) + " (refused whole)");
        }
        const items::Outcome removed = inventory_.remove_cargo(guid);
        if (!removed.ok) return refuse(removed.refusal);
        all_events = removed;
        balance_before = wallet_.copper();
        wallet_.give(quote.total);
        balance_after = wallet_.copper();
        pb_.set_currency(items::kCopperCurrency, balance_after);
        wallet_updated = true;
    } else if (currency_tier == items::kNodeCurrencyTier) {
        if (quote.total > wallet_.node_currency_room()) {
            return refuse("the crate sale comes to " + std::to_string(quote.total) + " node currency and the purse holds " +
                          std::to_string(wallet_.balance(items::kNodeCurrency)) + " of at most " +
                          std::to_string(items::kNodeCurrencyCap) + " (refused whole)");
        }
        const items::Outcome removed = inventory_.remove_cargo(guid);
        if (!removed.ok) return refuse(removed.refusal);
        all_events = removed;
        balance_before = wallet_.balance(items::kNodeCurrency);
        wallet_.give_node_currency(quote.total);
        balance_after = wallet_.balance(items::kNodeCurrency);
        pb_.set_currency(items::kNodeCurrency, balance_after);
        wallet_updated = true;
    } else {
        const items::CurrencyTier* carried_tier = find_carried_tier(world_->currencies(), currency_tier);
        if (!carried_tier) return refuse("the crate pays in an unsupported currency tier (" + std::to_string(currency_tier) + ")");

        const auto breakdown = items::CurrencyTable::break_down(*carried_tier, quote.total);
        if (quote.total > 0 && breakdown.empty()) return refuse("the crate payout cannot be converted into currency items");

        const int64_t created_ms =
            std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() * 1000;
        const items::ItemCatalog& catalog = item_catalog();
        std::vector<svc::InventoryItem> payout_stacks;
        for (const auto& [kind, total_count] : breakdown) {
            if (!kind || kind->item <= 0 || total_count <= 0) continue;
            const auto info = catalog.info(kind->item);
            const int max_stack = (info && info->max_stack > 0) ? info->max_stack : 1;
            int64_t left = total_count;
            while (left > 0) {
                const int32_t take = static_cast<int32_t>(std::min<int64_t>(left, max_stack));
                svc::InventoryItem stack;
                stack.container = svc::ItemContainer::Backpack;   // Inventory::grant routes resource items into Resource0..Resource2
                stack.item_record_id = kind->item;
                stack.instance_guid = fresh_guid();
                stack.quantity = take;
                stack.quality = 1;
                stack.durability = 0.0f;
                stack.created_at_ms = created_ms;
                payout_stacks.push_back(std::move(stack));
                left -= take;
            }
        }

        // Apply carried-currency grant and slot 53 removal atomically: if bags have no room, nothing changes.
        const items::Inventory backup = inventory_;
        items::Outcome granted;
        granted.ok = true;
        if (!payout_stacks.empty()) {
            granted = inventory_.grant(std::move(payout_stacks), catalog);
            if (!granted.ok) {
                inventory_ = backup;
                return refuse("the bags have no room for the crate payout: " + granted.refusal);
            }
        }
        const size_t total_events = 1 + granted.events.size();
        const size_t chunks = (total_events + bootstrap::kMaxEventsPerChain - 1) / bootstrap::kMaxEventsPerChain;
        if (!room_for(chunks + 6)) {
            inventory_ = backup;
            return;
        }
        const items::Outcome removed = inventory_.remove_cargo(guid);
        if (!removed.ok) {
            inventory_ = backup;
            return refuse(removed.refusal);
        }
        all_events = removed;
        all_events.events.insert(all_events.events.end(),
                                 std::make_move_iterator(granted.events.begin()),
                                 std::make_move_iterator(granted.events.end()));
    }

    inventory_dirty_ = true;
    inventory_changed_ = true;
    ++items_applied_;
    ++vendor_sales_;
    ++crate_sales_;

    // Recompute worn stats (restoring MoveSpeedMult from 0.5 -> 1.0) before queuing replies so updated stats ride out cleanly.
    apply_gear_stats("a crate was sold");

    // 1. Storage removal (+ any carried currency item additions) with toasts + currency callout.
    std::vector<bootstrap::ItemEvent> events = item_events_for(all_events, &item_catalog());
    add_item_toasts(events, /*removals=*/true);
    const int64_t total = quote.total;
    if (events.size() <= bootstrap::kMaxEventsPerChain) {
        queue("sale answer", [events, currency_tier, total](bootstrap::PlayerBootstrap& pb) {
            return pb.sale_answer(currency_tier, total, events);
        }, conn, /*must_build=*/true);
    } else {
        size_t at = 0;
        while (events.size() - at > bootstrap::kMaxEventsPerChain) {
            const std::vector<bootstrap::ItemEvent> part(
                events.begin() + static_cast<std::ptrdiff_t>(at),
                events.begin() + static_cast<std::ptrdiff_t>(at + bootstrap::kMaxEventsPerChain));
            queue("crate sale items", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, conn, /*must_build=*/true);
            at += bootstrap::kMaxEventsPerChain;
        }
        const std::vector<bootstrap::ItemEvent> tail(events.begin() + static_cast<std::ptrdiff_t>(at), events.end());
        queue("sale answer", [tail, currency_tier, total](bootstrap::PlayerBootstrap& pb) {
            return pb.sale_answer(currency_tier, total, tail);
        }, conn, /*must_build=*/true);
    }

    // 2. Updated wallet balance on OwnerInfo.Currencies when paying into the purse.
    if (wallet_updated) {
        queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, conn, /*must_build=*/true);
    }

    // 3. Clear carried-crate visuals on self and nearby observers.
    queue_worn_gear(conn, 1);

    // 4. Remove Player_CrateEquipped_Effect (if active) from CurrentEffects.
    sync_cargo(conn, now);

    // 5. Persist per-node commodity turn-in count.
    if (vendor::is_commodity_crate_vendor(vendor_def_) && dest_node > 0) {
        world_->record_commodity_turnin(dest_node, crate_copy.item_record_id, 1);
    }

    spdlog::log(level_for(vendor_logged_), "[session] {}: sold carried crate {} (origin {}) at node {} for {} (tier {}, purse {} -> {})",
                name(), crate_copy.item_record_id, crate_copy.origin_node_id, dest_node, quote.total, currency_tier, balance_before, balance_after);

    quest_collected(conn, "Sell", crate_copy.item_record_id, 1, now);
    if (vendor::is_commodity_crate_vendor(vendor_def_)) quest_crate_sold(conn, crate_copy.item_record_id, now);   // (the Destiny task for a commodity crate handed to a vendor)
}

void PlayerSession::register_crate_sell_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerOpenCrateSellWindow",
          [](PlayerSession& s, const RpcContext& c) { s.on_open_crate_sell_window(c.conn, c.rpc, c.now); });
}

}}  // namespace aoc::worldd
