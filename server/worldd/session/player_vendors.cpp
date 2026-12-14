// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_vendors.cpp
//
//  Vendors and shops: opening a shop, the node tax table, buying, selling and repairing, and the game master purse.
// ============================================================================
#include "session/player_session.h"

#include "bootstrap/character_setup.h"
#include "combat/combat_world.h"
#include "crafting/job.h"
#include "crafting/rewards.h"
#include "crafting/rules.h"
#include "crafting/station.h"
#include "content/content_db.h"
#include "dialogue/talk.h"
#include "protocol/repl/ability_rpc.h"
#include "protocol/repl/dialogue_rpc.h"
#include "world/city_nodes.h"
#include "protocol/repl/hit_rpc.h"
#include "protocol/repl/item_rpc.h"
#include "protocol/repl/move_packed.h"
#include "protocol/repl/storage_rpc.h"
#include "session/gm_travel.h"
#include "protocol/repl/rpc_fields.h"
#include "items/acquired.h"
#include "items/glint_payment.h"
#include "vendor/crate_pricing.h"
#include "vendor/node_tax.h"
#include "vendor/sell_rules.h"
#include "vendor/shop_window.h"
#include "quest/quest_wire.h"
#include "quest/registry_points.h"
#include "world/zoi_surface.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <map>
#include <random>
#include <set>

#include "session/player_session_util.h"

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
namespace schema = ::aoc::protocol::schema;
namespace wire = ::aoc::protocol::wire;
using bootstrap::Role;
using protocol::emit::FIntrepidNetworkGUID;

// -- vendors, step 2: the shopkeepers who talk ----------------------------------------------------------------------------------------------------------

namespace {

// Node citizenship: contributed by MrJambix in #19.
/// What a shop's predicates are asked: the node the player stands in, the node the player is a citizen of, the node the shopkeeper stands in and the plot it was placed for.
vendor::ShopFacts shop_facts_for(const world::CityNodes* nodes, const GoodPosition& player, const world::WorldActor* npc, int64_t citizen_node, int reputation_rank,
                                 const vendor::ShopkeeperPlot& keeper_plot) {
    vendor::ShopFacts facts;
    facts.nodes = nodes;
    facts.keeper_plot = keeper_plot;
    facts.player_x = player.x;
    facts.player_y = player.y;
    // Node citizenship: contributed by MrJambix in #19.
    facts.citizen_node = citizen_node;
    facts.reputation_rank = reputation_rank;
    if (npc) {
        facts.has_npc = true;
        facts.npc_x = npc->x;
        facts.npc_y = npc->y;
    }
    return facts;
}

}  // namespace

bool PlayerSession::open_talk_shop(Connection& conn, const world::WorldActor& npc, int64_t def, Clock::time_point now, bool by_request) {
    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    const dialogue::Book* book = world_ ? world_->dialogue() : nullptr;
    const auto refuse = [&](const std::string& why) {
        ++vendor_refused_;
        spdlog::log(level_for(vendor_logged_), "[session] {}: {}'s shop {} does not open: {}", name(), npc.npc.name, def, why);
        return false;
    };
    if (!shops || !shops->def(def) || !shops->is_open(def)) return refuse("worldd opens no such shop yet");
    // only a shop of the shopkeeper's own conversation
    if (!book || book->vendor_defs(npc.npc.dialogue_root).count(def) == 0) return refuse("the conversation of " + npc.npc.name + " opens no such shop");
    const GoodPosition at = checker_.good();
    const double dx = npc.x - at.x, dy = npc.y - at.y, dz = npc.z - at.z;
    if (dx * dx + dy * dy + dz * dz >= vendor::kShopRangeCm * vendor::kShopRangeCm) {
        return refuse("the shopkeeper is " + std::to_string(static_cast<int>(std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0)) + " m away (a shop opens within 12 m)");
    }
    // A line the player runs opens the shop every time: the client tells the server nothing when its window closes, so an open window cannot be told from a closed one.  Only the
    // client's own request for the shop a line has just opened is the same opening (vendor/shop_window.h).
    if (by_request && vendor_line_opening_.take_follow_up(npc.id, def, now)) {
        spdlog::log(level_for(vendor_logged_), "[session] {}: the client's request for the shop {} of {} follows the line that opened it: not answered again", name(), def, npc.npc.name);
        return true;
    }
    if (!room_for(2)) return false;
    if (by_request) vendor_line_opening_.clear();
    else vendor_line_opening_.line_opened(npc.id, def, now);
    vendor_actor_ = npc.id;
    vendor_def_ = def;
    vendor_by_talk_ = true;
    ++vendor_opens_;
    // what the window hides or greys out for this player and this shopkeeper
    bool unreadable = false;
    repl::UnavailableList unavailable =
        vendor::window_unavailable(*shops, def, world_->city_nodes(), at.x, at.y, npc.x, npc.y, &unreadable, pb_.setup().citizen_node, reputation_rank_at(citizenship_node_at(npc.x, npc.y).first),
                                  world_->shopkeeper_plot(npc.id));
    size_t hidden_tabs = 0, listings = 0;
    for (const repl::UnavailableTab& t : unavailable) {
        hidden_tabs += t.inventory.hidden ? 1 : 0;
        listings += t.listings.size();
    }
    spdlog::log(level_for(vendor_logged_), "[session] {}: opens the shop {} of {} from the conversation: {} tab(s) listed as unavailable ({} hidden), {} listing(s){}", name(), shops->def(def)->name,
                npc.npc.name, unavailable.size(), hidden_tabs, listings, unreadable ? "; a predicate does not evaluate and does not hold" : "");
    const FIntrepidNetworkGUID guid = npc.actor.guid;
    queue("ClientOpenVendor", [def, guid, unavailable = std::move(unavailable)](bootstrap::PlayerBootstrap& pb) { return pb.open_vendor(def, guid, unavailable); }, conn, /*must_build=*/true);
    return true;
}

void PlayerSession::on_open_vendor(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto request = repl::parse_server_open_vendor(rpc.call);
    if (!request) {
        if (!vendor_unreadable_logged_) {
            vendor_unreadable_logged_ = true;
            spdlog::warn("[session] {}: a ServerOpenVendor does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!within_budget(vendor_budget_, "ServerOpenVendor", now) || !room_for(2)) return;
    const auto refuse = [&](const std::string& why) {
        ++vendor_refused_;
        spdlog::log(level_for(vendor_logged_), "[session] {}: the client's ServerOpenVendor for shop {} is refused: {}", name(), request->vendor, why);
    };
    if (dead_) return refuse("the character is dead");
    // the NPC the client may name is the one it talks to; the shopkeeper's own guid in the request is not what decides
    // Node citizenship: contributed by MrJambix in #19.
    if (!talk_.open()) {
        // node citizenship: the join dialog's purchase button names the shop of the tax receipts of the Node Administrator who offered it, after the conversation went on
        if (const world::WorldActor* offered = citizenship_offer_npc(request->vendor, now)) {
            open_talk_shop(conn, *offered, request->vendor, now, /*by_request=*/true);
            return;
        }
        return refuse("no conversation is open");
    }
    const world::WorldActor* npc = registry_ ? registry_->find(talk_.state().source) : nullptr;
    if (!npc) return refuse("the NPC the player talks to is gone");
    open_talk_shop(conn, *npc, request->vendor, now, /*by_request=*/true);
}

// The vendor window waits for this answer (vendor/node_tax.h): the exe's UVendorMenu::InitializeVendor sent the request, and only the table's
// arrival makes the window fill its listings, taxes and funds.  Retail answers the next packet with the node's table.
void PlayerSession::on_node_tax_request(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto node = repl::parse_node_tax_request(rpc.call);
    ++tax_requests_;
    if (!node) {
        if (!vendor_unreadable_logged_) {
            vendor_unreadable_logged_ = true;
            spdlog::warn("[session] {}: a ServerGetNodeTaxTable does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!within_budget(tax_budget_, "ServerGetNodeTaxTable", now) || !room_for(1)) return;
    if (dead_) return;   // the window closed with the death
    std::string why;
    const world::WorldActor* a = open_vendor(why);
    if (!a) {
        spdlog::log(level_for(tax_logged_), "[session] {}: the client asks for the taxes of node {} but has no vendor window open ({}): ignored", name(), *node, why);
        return;
    }
    const int64_t asked = *node;
    if (!a->npc.is_gm_vendor) {
        // a town shop: the table of a node nobody has changed, for a node the world knows; nothing for any other (the client's window then stays empty, and a made-up node id gets no answer)
        const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
        if (nodes && !nodes->by_guid(asked)) {
            spdlog::log(level_for(tax_logged_), "[session] {}: the window of {} asks for the taxes of node {}, which the world does not know: no answer", name(), a->npc.name, asked);
            return;
        }
        ++tax_tables_sent_;
        // Node citizenship: contributed by MrJambix in #19.
        // The client prices the window's cart from this table alone, so the table holds what the purchase is charged: the rates of the node the shopkeeper stands in (buy_from_town_shop's
        // shop node), each scaled by the buyer's reputation modifier there as reputation_taxed scales the charge (the owning node's percent is no part of the price and stays).  The node the
        // client names is the one its shopkeeper's plot component holds, which for a shopkeeper whose open carries no such component is the town its Blueprint was recorded in (the artisan
        // outposts' vendors, the Black Market's, the Sheriff): the table is filed under the node the client asked, and its rates are the shop's own node's.
        const int64_t priced = citizenship_node_at(a->x, a->y).first;
        const int64_t rates_of = priced != 0 ? priced : asked;
        const world::Elections* el = world_ ? world_->elections() : nullptr;
        const auto* mayor = el ? el->taxes(rates_of) : nullptr;
        auto table = std::make_shared<protocol::repl::NodeTaxDetails>(vendor::node_table(asked, mayor));
        const bool by_rank = reputation_taxed(vendor::TaxRate{1.0f, 0, true}, rates_of).percent != 1.0f;
        if (by_rank) {
            for (protocol::repl::NodeTaxEntry& e : table->entries) {
                const vendor::TaxRate scaled = reputation_taxed(vendor::TaxRate{e.tax_percent, e.flat_tax, true}, rates_of);
                e.tax_percent = scaled.percent;
                e.flat_tax = scaled.flat;
            }
        }
        spdlog::log(level_for(tax_logged_), "[session] {}: the window of {} asks for the taxes of node {}: sending its table ({} tags{}{}{})", name(), a->npc.name, asked,
                    table->entries.size(), rates_of != asked ? ", the rates of node " + std::to_string(rates_of) : std::string(), mayor ? ", with the mayor's rates" : "",
                    by_rank ? ", for the buyer's reputation" : "");
        queue("ClientSetNodeTaxTable", [table](bootstrap::PlayerBootstrap& pb) { return pb.node_tax_table(*table); }, conn, /*must_build=*/true);
        return;
    }
    ++tax_tables_sent_;
    spdlog::log(level_for(tax_logged_), "[session] {}: the window of {} asks for the taxes of node {}: sending the untaxed table ({} tags)", name(), a->npc.name, *node,
                vendor::untaxed_table(*node).entries.size());
    queue("ClientSetNodeTaxTable", [asked](bootstrap::PlayerBootstrap& pb) { return pb.node_tax_table(vendor::untaxed_table(asked)); }, conn, /*must_build=*/true);
}

void PlayerSession::on_vendor_purchase(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto cart = repl::parse_vendor_purchase(rpc.call);
    if (!cart) {
        if (!vendor_unreadable_logged_) {
            vendor_unreadable_logged_ = true;
            spdlog::warn("[session] {}: a ServerHandleVendorPurchase does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!within_budget(vendor_budget_, "ServerHandleVendorPurchase", now) || !room_for(6)) return;
    const char* what = "ServerHandleVendorPurchase";
    // every refusal tells the player why, with the message the vendor window shows for that reason (vendor/shop_window.h)
    const auto refuse = [&](const std::string& why, vendor::PurchaseRefusal reason = vendor::PurchaseRefusal::Unknown) {
        ++vendor_refused_;
        refuse_vendor_purchase(conn, what, why, reason, now);
    };
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    const vendor::GmVendors* gm = world_ ? world_->gm_vendors() : nullptr;
    if (dead_) return refuse("the character is dead: the vendor window closed with the death");
    if (bags_commit_pending()) return refuse(bags_committing_reason());
    std::string why;
    const world::WorldActor* a = open_vendor(why);
    if (!a) return refuse(why);
    // vendors, step 0: a town shop is paid for from the purse
    if (!a->npc.is_gm_vendor) return buy_from_town_shop(conn, *cart, now);
    if (!db || !gm) return refuse("worldd has no GM vendors");
    const vendor::GmVendor* def = gm->find(vendor_def_);
    if (!def) return refuse("the open window's vendor def is unknown");
    const size_t free = static_cast<size_t>(items::kBackpackSlots) - inventory_.count(svc::ItemContainer::Backpack);
    const vendor::PurchasePlan plan = gm->plan_purchase(*db, *def, *cart, free);
    if (!plan.ok) {
        const bool no_room = plan.refusal.find("free slot") != std::string::npos || plan.refusal.find("material bags hold") != std::string::npos;
        return refuse(plan.refusal, no_room ? vendor::PurchaseRefusal::NotEnoughStorage : vendor::PurchaseRefusal::Unknown);
    }
    std::vector<svc::InventoryItem> fresh;
    const int64_t created = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() * 1000;
    for (const use::Granted& g : plan.stacks) {
        svc::InventoryItem it;
        it.container = svc::ItemContainer::Backpack;
        it.item_record_id = g.record;
        it.instance_guid = fresh_guid();
        it.quantity = g.quantity;
        it.quality = g.quality;
        it.durability = g.durability;
        it.created_at_ms = created;
        // an instance guid must be new within this batch too (fresh_guid only looks at the inventory)
        for (const svc::InventoryItem& other : fresh) {
            if (other.instance_guid == it.instance_guid) it.instance_guid = fresh_guid();
        }
        fresh.push_back(std::move(it));
    }
    const items::Outcome outcome = inventory_.grant(std::move(fresh), item_catalog());
    if (!outcome.ok) return refuse(outcome.refusal, vendor::PurchaseRefusal::NotEnoughStorage);
    inventory_dirty_ = true;
    inventory_changed_ = true;
    ++items_applied_;
    ++vendor_purchases_;
    const std::vector<bootstrap::ItemEvent> events = item_events_for(outcome);
    for (size_t at = 0; at < events.size(); at += bootstrap::kMaxEventsPerChain) {
        const std::vector<bootstrap::ItemEvent> part(events.begin() + static_cast<std::ptrdiff_t>(at),
                                                     events.begin() + static_cast<std::ptrdiff_t>(std::min(events.size(), at + bootstrap::kMaxEventsPerChain)));
        queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, conn, /*must_build=*/true);
    }
    spdlog::log(level_for(vendor_logged_), "[session] {}: bought {} (free): {} storage event(s)", name(), plan.summary, outcome.events.size());
}
// ~ Cyb - C-O-A ~

// ============================================================================================================================
//  the vendors milestone, step 0: the purse and the general merchant
// ============================================================================================================================

int64_t PlayerSession::town_shop_of(const world::WorldActor& npc) const {
    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    if (!shops || npc.kind != world::ActorKind::Npc || npc.npc.is_gm_vendor) return 0;
    // Dedicated crate/commodity/sportfishing vendor ICDs bind their shop inventory via InteractableComponentDef
    // rather than npc_vendor_link; check the ICD mapping first so legacy asset links never override them.
    if (const vendor::CrateVendorIcdInfo* info = vendor::crate_vendor_icd_info(npc.npc.interactable_def)) {
        if (info->shop_vendor != 0 && shops->is_open(info->shop_vendor)) return info->shop_vendor;
    }
    return shops->shop_of(npc.npc.instance_guid, npc.npc.asset_guid);
}

void PlayerSession::buy_from_town_shop(Connection& conn, const repl::VendorPurchaseCart& cart, Clock::time_point now) {
    const char* what = "ServerHandleVendorPurchase";
    const auto refuse = [&](const std::string& why, vendor::PurchaseRefusal reason = vendor::PurchaseRefusal::Unknown) {
        ++vendor_refused_;
        refuse_vendor_purchase(conn, what, why, reason, now);
    };
    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!shops || !db) return refuse("worldd has no town shops");
    if (!shops->is_open(vendor_def_)) return refuse("this vendor does not sell items");
    // the shop's predicates: the node the player stands in, the node the shopkeeper stands in and the account's citizenship node
    const GoodPosition at = checker_.good();
    const world::WorldActor* keeper = registry_ ? registry_->find(vendor_actor_) : nullptr;
    // Node citizenship: contributed by MrJambix in #19.
    const int64_t keeper_node = keeper ? citizenship_node_at(keeper->x, keeper->y).first : 0;
    // the plot of a building's shopkeeper is asked again here, so that the purchase is judged on the node's buildings now, whatever the window showed when it opened
    const vendor::ShopFacts facts = shop_facts_for(world_->city_nodes(), at, keeper, pb_.setup().citizen_node, reputation_rank_at(keeper_node), world_->shopkeeper_plot(vendor_actor_));
    bool unreadable = false;
    const vendor::TownShops::Holds holds = [&](const content::VendorPredicateRow& p) {
        const auto v = dialogue::evaluate_expression(p.expression, facts);
        if (!v) unreadable = true;
        return v && v->i != 0;
    };
    // Node citizenship: contributed by MrJambix in #19.
    // the shopkeeper's node: its mayor's rates, and its treasury takes the tax
    const int64_t shop_node = keeper_node;
    world::Elections* governed = world_->elections();
    const vendor::TownShops::Quote quote =
        shops->quote(vendor_def_, cart, reputation_taxed(shops->rate(vendor_def_, governed ? governed->taxes(shop_node) : nullptr), shop_node), holds);
    if (!quote.ok) {
        if (unreadable) spdlog::warn("[session] {}: a shop predicate does not evaluate: the listing is not sold", name());
        return refuse(quote.refusal);
    }
    // a price in Glint is paid with the Glint items of the bags, of any kind (the material bags hold them), and the change comes back as Glint items (items/glint_payment.h); a price in node
    // currency from the purse's node currency, a price in money from the purse's copper.  A cart has ONE currency (a cart that mixes them is refused whole), so a purchase in node currency
    // takes and gives no Glint.  Node currency is paid like Glint: the buyer pays the node's tax with it and no treasury is credited (the treasury is one number of copper), so it is NOT a
    // call of the node's store: the purse and the goods are in the bags and save with them (hand_over_inventory, which waits for a call of the store that is out: coupled_hold_bag_save).
    const bool in_glint = quote.currency == items::kGlintTier;
    const bool in_node = quote.currency == items::kNodeCurrencyTier;
    const bool in_money = !in_glint && !in_node;
    // a player trade's commit writes this character's bags and purse in a call of its own, from the worker's thread: a purchase made now would be written under it or over it, as the node
    // actions that write the bags are refused for it (PlayerSession::node_job).  on_vendor_purchase already refuses every purchase while a commit this session is part of is out; the
    // commit the world still saves for the character (a session that ended left it) is not seen there, so a purchase waits for both.  Every purchase writes the bags (the goods, and the Glint
    // that pays them or the purse's copper), so this holds for a price in money, in Glint and in node currency alike
    const bool node_holds_bags = node_bags_in_flight();
    const bool trade_holds_bags = bags_commit_pending() || world_bags_saving();
    if (node_holds_bags || trade_holds_bags) {
        // a call of the node's store is out with these bags (a join, the dues, a crate, a taxed purchase): were it refused, its undo would take this purchase back too (the Marketplace and
        // the mail wait for it the same way).  Nothing is taken; the player is told why (the node's line for a call of the node's store, node_job's line for a trade, as node_job tells
        // them, the node's first), and the vendor window shows its own refusal message as for any other refusal.
        say(conn, node_holds_bags ? "Your last change to the node is still being saved. Try again in a moment." : "Your bags are being saved for something else. Try again in a moment.", now);
        return refuse(node_holds_bags ? "a node action is writing this character's bags: the purchase waits (try again in a moment)"
                                      : "a player trade is saving this character's bags: the purchase waits (try again in a moment)");
    }
    if (in_money && !wallet_.can_pay(quote.total)) {
        return refuse("the purse holds " + std::to_string(wallet_.copper()) + " copper and the cart costs " + std::to_string(quote.total) + " (not enough money)",
                      vendor::PurchaseRefusal::InsufficientFunds);
    }
    if (in_node && quote.total < 0) {   // (the data has no price below 0; a cart that would pay node currency out is refused whole, as can_pay refuses it for copper)
        return refuse("the cart costs " + std::to_string(quote.total) + " node currency (a price below 0)");
    }
    if (in_node && wallet_.balance(items::kNodeCurrency) < quote.total) {
        return refuse("the purse holds " + std::to_string(wallet_.balance(items::kNodeCurrency)) + " node currency and the cart costs " + std::to_string(quote.total) +
                          " (not enough node currency)",
                      vendor::PurchaseRefusal::InsufficientFunds);
    }
    items::GlintPayment glint_plan;
    if (in_glint) {
        const items::CurrencyTier glint = items::glint_tier(world_->currencies());
        glint_plan = items::plan_glint_payment(glint, items::glint_held(glint, inventory_), quote.total);
        if (!glint_plan.ok) return refuse(glint_plan.refusal, glint_plan.held < quote.total ? vendor::PurchaseRefusal::InsufficientFunds : vendor::PurchaseRefusal::Unknown);
        if (glint_plan.take.empty()) return refuse("the cart costs " + std::to_string(quote.total) + " Glint: there is nothing to take");
    }
    // the goods, as stacks, routed by the bag rule; a cart that does not fit whole is refused whole
    std::vector<svc::InventoryItem> fresh;
    const int64_t created = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() * 1000;
    for (const vendor::TownShops::Line& line : quote.lines) {
        std::string error;
        const auto rec = db->item(line.item, error);
        if (!rec) return refuse(error.empty() ? "content.db has no item record " + std::to_string(line.item) : "content.db failed: " + error);
        stacks_of(line.item, line.quantity, *rec, fresh, created);
    }
    for (svc::InventoryItem& it : fresh) {
        it.instance_guid = fresh_guid();
        // an instance guid must be new within this batch too (fresh_guid only looks at the inventory)
        for (const svc::InventoryItem& other : fresh) {
            if (&other != &it && other.instance_guid == it.instance_guid) it.instance_guid = fresh_guid();
        }
    }
    std::vector<QuestStack> bought_stacks;   // (what the Destiny task that asks for bought items counts, once the purchase is paid)
    for (const svc::InventoryItem& it : fresh) bought_stacks.push_back({it.item_record_id, it.quantity, it.quality});
    // the Glint change goes into the bags with the goods, ahead of them (the goods' Adds come last): one grant, all or nothing
    if (in_glint && !glint_plan.change.empty()) {
        std::string error;
        std::vector<svc::InventoryItem> change = glint_change_stacks(*db, glint_plan, created, error);
        if (change.empty()) return refuse(error);
        fresh.insert(fresh.begin(), std::make_move_iterator(change.begin()), std::make_move_iterator(change.end()));
        give_fresh_guids(inventory_, fresh);   // (every stack of the batch, the goods included, a guid that none of the others and no stack of the bags has)
    }
    // paying in Glint: the stacks give first, and the change and the goods must fit behind that; any failure puts the bags back as they were
    const auto plan = std::make_shared<CoupledPlan>();   // (a purchase that pays a node tax is stored with it: step 4 of the nodes in Postgres)
    plan->kind = "shop";
    plan_snapshot(*plan);
    const items::Inventory kept = inventory_;
    items::Outcome paid;
    if (in_glint) {
        paid = items::take_glint(inventory_, glint_plan);
        if (!paid.ok) {
            inventory_ = kept;
            return refuse(paid.refusal);
        }
    }
    const items::Outcome outcome = inventory_.grant(std::move(fresh), item_catalog());
    if (!outcome.ok || (in_glint && paid.events.size() + outcome.events.size() > bootstrap::kMaxEventsPerChain)) {
        inventory_ = kept;
        if (!outcome.ok) return refuse(outcome.refusal + (in_glint && !glint_plan.change.empty() ? " (the Glint change has to fit with the goods)" : ""), vendor::PurchaseRefusal::NotEnoughStorage);
        return refuse("the payment, the Glint change and the goods are more events than one answer holds");
    }
    const int64_t before = wallet_.copper();
    if (in_money) wallet_.pay(quote.total);   // checked above: it cannot be short
    const int64_t node_before = wallet_.balance(items::kNodeCurrency);
    if (in_node && !wallet_.pay_currency(items::kNodeCurrency, quote.total)) {   // (checked above: it cannot be short; were it so, the goods leave the bags again and nothing is taken)
        inventory_ = kept;
        return refuse("the purse could not pay the cart's " + std::to_string(quote.total) + " node currency");
    }
    // Node citizenship: contributed by MrJambix in #19.
    int64_t tax = 0;
    if (in_money && governed && shop_node != 0) {
        // the tax of a purchase in money goes to the node's treasury: what the cart costs less what it costs untaxed.  A purchase in Glint or in node currency adds none: nothing in the
        // shops' data or the client ties a tax to a currency, and nothing shows retail crediting a treasury from one (the treasury is one number of copper and no data turns node
        // currency into copper), so their tax only leaves the buyer's bags or purse
        const vendor::TownShops::Quote untaxed = shops->quote(vendor_def_, cart, vendor::TaxRate{}, holds);
        if (untaxed.ok && quote.total > untaxed.total) tax = quote.total - untaxed.total;
    }
    inventory_dirty_ = true;
    inventory_changed_ = true;
    // what the client is told, once the purchase is the character's: at once, or when the character service has stored the bags and the node's tax in ONE call
    const auto answer = [=, this](Connection& cc) {
        ++items_applied_;
        ++vendor_purchases_;
    if (in_glint) {
        // the answer to a purchase paid in items, as the original game sends it: the Remove of the Glint stack(s) (no toast) in a send of their own, then kAddsAfterRemoves later the callout in the Glint tier
        // (no Currencies change) with the Add of the change and of the goods
        const std::vector<bootstrap::ItemEvent> paid_events = item_events_for(paid);
        std::vector<bootstrap::ItemEvent> bought = item_events_for(outcome);
        add_item_toasts(bought, /*removals=*/false);
        const int64_t glint_delta = -quote.total;
        // (a Glint price makes no node call and adds nothing to the treasury: this answer is given at once, so the sends are timed from the request)
        queue_later("ClientReceiveStorageEvent", [paid_events](bootstrap::PlayerBootstrap& pb) { return pb.item_events(paid_events); }, cc, now, /*must_build=*/true);
        queue_later("purchase answer", [bought, glint_delta](bootstrap::PlayerBootstrap& pb) { return pb.purchase_answer(items::kGlintTier, glint_delta, bought); }, cc, now + kAddsAfterRemoves,
                    /*must_build=*/true);
        spdlog::log(level_for(vendor_logged_), "[session] {}: bought {} line(s) at the shop for {} Dull Glint (taken {}, given back {}): {} + {} storage event(s)", name(), quote.lines.size(), quote.total,
                    glint_plan.taken, glint_plan.returned, paid.events.size(), outcome.events.size());
        spdlog::info("[session] {}: Glint payment of {} at the shop: {}", name(), quote.total, glint_payment_line(db, glint_plan, paid_events, bought));
        quest_made(cc, "Purchase", bought_stacks, std::max(now, last_now_));
        return;
    }
    // the answer: the callout first, then the Add events (in one chain), then the new balance in the pawn's Currencies; each Add carries the "Acquired" toast of the item feed.  The
    // callout names the tier the cart was paid in (money, or node currency)
    std::vector<bootstrap::ItemEvent> events = item_events_for(outcome);
    add_item_toasts(events, /*removals=*/false);
    const int64_t delta = -quote.total;
    const int64_t paid_tier = in_node ? items::kNodeCurrencyTier : items::kMoneyTier;
    for (size_t at_event = 0; at_event < events.size(); at_event += bootstrap::kMaxEventsPerChain) {
        const std::vector<bootstrap::ItemEvent> part(events.begin() + static_cast<std::ptrdiff_t>(at_event),
                                                     events.begin() + static_cast<std::ptrdiff_t>(std::min(events.size(), at_event + bootstrap::kMaxEventsPerChain)));
        if (at_event == 0) {
            queue("purchase answer", [part, delta, paid_tier](bootstrap::PlayerBootstrap& pb) { return pb.purchase_answer(paid_tier, delta, part); }, cc, /*must_build=*/true);
        } else {
            queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, cc, /*must_build=*/true);
        }
    }
    pb_.set_currency(in_node ? items::kNodeCurrency : items::kCopperCurrency, in_node ? wallet_.balance(items::kNodeCurrency) : wallet_.copper());
    queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, cc, /*must_build=*/true);
    if (in_node) {
        spdlog::log(level_for(vendor_logged_), "[session] {}: bought {} line(s) at the shop for {} node currency ({} -> {}): {} storage event(s)", name(), quote.lines.size(), quote.total,
                    node_before, wallet_.balance(items::kNodeCurrency), outcome.events.size());
    } else {
        spdlog::log(level_for(vendor_logged_), "[session] {}: bought {} line(s) at the shop for {} copper ({} -> {}): {} storage event(s)", name(), quote.lines.size(), quote.total, before,
                    wallet_.copper(), outcome.events.size());
    }
    quest_made(cc, "Purchase", bought_stacks, std::max(now, last_now_));   // (a purchase counts for the Destiny task that asks for bought items, whatever it was paid in)
    };
    if (tax > 0 && world_->has_node_writer()) {
        plan->treasury_node = shop_node;
        plan->treasury_delta = tax;
        node_job(conn, now, 0, nullptr, answer, [this](Connection& cc) {
            ++vendor_refused_;
            show_purchase_refusal(cc, vendor::PurchaseRefusal::Unknown, last_now_);
            resync_storage(cc, last_now_);   // (the goods are out of the bags and the money is back)
        }, plan);
        return;
    }
    if (tax > 0) {
        governed->add_treasury(shop_node, tax);
        world_->save_elections();
    }
    answer(conn);
}

void PlayerSession::refuse_vendor_purchase(Connection& conn, const char* what, const std::string& why, vendor::PurchaseRefusal reason, Clock::time_point now) {
    show_purchase_refusal(conn, reason, now);   // (first: the bags' answer may use what room is left)
    refuse_item_request(conn, what, why, now);   // counts, logs, and tells the client its bags again
}

void PlayerSession::show_purchase_refusal(Connection& conn, vendor::PurchaseRefusal reason, Clock::time_point now) {
    constexpr std::chrono::seconds kCalloutLife{3};
    if (!room_for(2)) return;
    const char* text = vendor::purchase_refusal_text(reason);
    const uint64_t key_of_callout = (static_cast<uint64_t>(pb_.setup().player_id) << 32) | (0x40000000u + gather_callout_seq_++);
    const int64_t ticks = items::ticks_of_ms(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    queue("a callout", [text, ticks, key_of_callout](bootstrap::PlayerBootstrap& pb) {
        return pb.callout_add(text, vendor::kPurchaseRefusalCalloutType, vendor::kPurchaseRefusalPointSize, ticks, key_of_callout);
    }, conn);
    gather_callouts_.push_back({now + kCalloutLife, key_of_callout});
    ++vendor_refusals_shown_;
    vendor_refusal_last_ = text;
}

// ============================================================================================================================
//  the vendors milestone, step 1: selling, repairing and the item toasts
// ============================================================================================================================

void PlayerSession::on_vendor_transaction(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto cart = repl::parse_vendor_transaction(rpc.call);
    if (!cart) {
        if (!vendor_unreadable_logged_) {
            vendor_unreadable_logged_ = true;
            spdlog::warn("[session] {}: a ServerHandleVendorTransaction does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!within_budget(vendor_budget_, "ServerHandleVendorTransaction", now) || !room_for(6)) return;
    const char* what = "ServerHandleVendorTransaction";
    const auto refuse = [&](const std::string& why) {
        ++vendor_refused_;
        refuse_item_request(conn, what, why, now);
    };
    if (dead_) return refuse("the character is dead: the vendor window closed with the death");
    if (bags_commit_pending()) return refuse(bags_committing_reason());
    std::string why;
    const world::WorldActor* a = open_vendor(why);
    if (!a) return refuse(why);
    if (a->npc.is_gm_vendor) {
        if (!vendor_sale_logged_) {
            vendor_sale_logged_ = true;
            spdlog::info("[session] {}: a sale to a vendor: GM vendors buy nothing, ignored (further ones are not logged)", name());
        }
        return;
    }
    if (cart->vendor != vendor_def_) return refuse("the cart names another shop than the one that is open");
    if (cart->operation == 2) return sell_to_town_shop(conn, *cart, now);
    if (cart->operation == 4) return repair_at_town_shop(conn, *cart, now);
    return refuse("an operation of " + std::to_string(cart->operation) + " is not made (a sale is 2, a repair 4)");
}

void PlayerSession::sell_to_town_shop(Connection& conn, const repl::VendorTransactionCart& cart, Clock::time_point now) {
    if (!vendor_by_talk_ && vendor::is_crate_vendor(vendor_def_)) {
        const bool is_cargo_item =
            cart.instances.size() == 1 && [&]() {
                const svc::InventoryItem* held = inventory_.find_guid(items::guid_hex(cart.instances.front()));
                return held && held->container == svc::ItemContainer::Equipment && held->slot == items::equip::CargoHold;
            }();
        const bool open_regular_shop = world_ && world_->town_shops() && world_->town_shops()->is_open(vendor_def_);
        if (is_cargo_item || !open_regular_shop) return sell_carried_crate(conn, cart, now);
    }
    const char* what = "ServerHandleVendorTransaction";
    const auto refuse = [&](const std::string& why) {
        ++vendor_refused_;
        refuse_item_request(conn, what, why, now);
    };
    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!shops || !db) return refuse("worldd has no town shops");
    if (!shops->is_open(vendor_def_)) return refuse("this vendor does not sell items");
    if (cart.instances.empty() || cart.instances.size() > vendor::kMaxShopCartLines) return refuse("a sale of " + std::to_string(cart.instances.size()) + " items");
    // every item first: it is the character's, in a bag, one the shop buys; the whole stack is sold
    std::vector<svc::InventoryItem> sold;
    std::set<std::string> seen;
    int64_t total = 0;
    for (const repl::GuidValue& g : cart.instances) {
        const std::string guid = items::guid_hex(g);
        if (!seen.insert(guid).second) return refuse("the same item twice in one sale");
        const svc::InventoryItem* held = inventory_.find_guid(guid);
        if (!held) return refuse("an item that is in none of this character's bags");
        if (!is_bag(held->container)) return refuse("an item that is worn or in the quest storage is not sold");
        std::string error;
        const auto facts = db->item_sale(held->item_record_id, error);
        if (!facts) return refuse(error);
        if (vendor::is_construction_crate_tags(facts->tags)) return refuse("construction crates are for building construction and cannot be sold");
        const vendor::SaleQuote quote = vendor::quote_sale(shops->data(), vendor_def_, held->item_record_id, held->quantity, held->quality, *facts, items::kMoneyTier, progress_.level);
        if (!quote.ok) return refuse("item " + std::to_string(held->item_record_id) + " is not sold: " + quote.refusal);
        total += quote.total;
        if (total > items::kMoneyCap) break;
        sold.push_back(*held);
    }
    if (total > wallet_.room()) {
        return refuse("the sale comes to " + std::to_string(total) + " copper and the purse holds " + std::to_string(wallet_.copper()) + " of at most " + std::to_string(items::kMoneyCap) +
                      " (a sale past the cap is refused whole)");
    }
    // the stacks leave; all or nothing
    const items::Inventory backup = inventory_;
    items::Outcome all;
    all.ok = true;
    for (const svc::InventoryItem& it : sold) {
        items::Outcome o = inventory_.consume(it.container, it.slot, it.instance_guid, it.quantity);
        if (!o.ok) {
            inventory_ = backup;
            return refuse(o.refusal);
        }
        all.events.insert(all.events.end(), std::make_move_iterator(o.events.begin()), std::make_move_iterator(o.events.end()));
    }
    const int64_t before = wallet_.copper();
    wallet_.give(total);
    inventory_dirty_ = true;
    inventory_changed_ = true;
    ++items_applied_;
    ++vendor_sales_;
    // the answer, in the order of a sale: the Remove events (each with its "Removed" toast), then the money callout; then the new balance in the pawn's Currencies
    std::vector<bootstrap::ItemEvent> events = item_events_for(all);
    add_item_toasts(events, /*removals=*/true);
    for (size_t at = 0; at < events.size(); at += bootstrap::kMaxEventsPerChain) {
        const std::vector<bootstrap::ItemEvent> part(events.begin() + static_cast<std::ptrdiff_t>(at),
                                                     events.begin() + static_cast<std::ptrdiff_t>(std::min(events.size(), at + bootstrap::kMaxEventsPerChain)));
        if (at + bootstrap::kMaxEventsPerChain >= events.size()) {
            queue("sale answer", [part, total](bootstrap::PlayerBootstrap& pb) { return pb.sale_answer(items::kMoneyTier, total, part); }, conn, /*must_build=*/true);
        } else {
            queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, conn, /*must_build=*/true);
        }
    }
    pb_.set_currency(items::kCopperCurrency, wallet_.copper());
    queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, conn, /*must_build=*/true);
    spdlog::log(level_for(vendor_logged_), "[session] {}: sold {} stack(s) to the shop for {} copper ({} -> {}): {} storage event(s)", name(), sold.size(), total, before, wallet_.copper(),
                all.events.size());
    for (const svc::InventoryItem& it : sold) quest_collected(conn, "Sell", it.item_record_id, it.quantity, now);   // quests: a Collect objective of the kind Sell
}

void PlayerSession::repair_at_town_shop(Connection& conn, const repl::VendorTransactionCart& cart, Clock::time_point now) {
    const char* what = "ServerHandleVendorTransaction";
    const auto refuse = [&](const std::string& why) {
        ++vendor_refused_;
        refuse_item_request(conn, what, why, now);
    };
    const vendor::TownShops* shops = world_ ? world_->town_shops() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!shops || !db) return refuse("worldd has no town shops");
    if (!shops->is_open(vendor_def_)) return refuse("this vendor does not sell items");
    if (cart.instances.empty() || cart.instances.size() > vendor::kMaxShopCartLines) return refuse("a repair of " + std::to_string(cart.instances.size()) + " items");
    // Node citizenship: contributed by MrJambix in #19.
    const world::WorldActor* keeper = registry_ ? registry_->find(vendor_actor_) : nullptr;
    const int64_t shop_node = keeper ? citizenship_node_at(keeper->x, keeper->y).first : 0;   // its mayor's rates; its treasury takes the tax
    world::Elections* governed = world_->elections();
    const vendor::TaxRate tax = reputation_taxed(shops->rate(vendor_def_, governed ? governed->taxes(shop_node) : nullptr), shop_node);
    int64_t untaxed_total = 0;
    struct Mended {
        svc::InventoryItem item;
        float              full = 0;
    };
    std::vector<Mended> mended;
    std::set<std::string> seen;
    int64_t total = 0;
    for (const repl::GuidValue& g : cart.instances) {
        const std::string guid = items::guid_hex(g);
        if (!seen.insert(guid).second) return refuse("the same item twice in one repair");
        const svc::InventoryItem* held = inventory_.find_guid(guid);
        if (!held) return refuse("an item that is in none of this character's storages");
        if (held->container != svc::ItemContainer::Backpack && held->container != svc::ItemContainer::Equipment) return refuse("only an item in the item bag or worn is repaired");
        std::string error;
        const auto rec = db->item(held->item_record_id, error);
        if (!rec) return refuse(error.empty() ? "content.db has no item record " + std::to_string(held->item_record_id) : error);
        const auto facts = db->item_sale(held->item_record_id, error);
        if (!facts) return refuse(error);
        const float full = rec->max_durability_at(held->quality);
        const vendor::RepairQuote quote = vendor::quote_repair(shops->data(), vendor_def_, held->item_record_id, held->quality, static_cast<double>(held->durability), static_cast<double>(full),
                                                               *facts, items::kMoneyTier, tax, progress_.level);
        if (!quote.ok) return refuse("item " + std::to_string(held->item_record_id) + " is not repaired: " + quote.refusal);
        total += quote.total;
        // Node citizenship: contributed by MrJambix in #19.
        const vendor::RepairQuote untaxed = vendor::quote_repair(shops->data(), vendor_def_, held->item_record_id, held->quality, static_cast<double>(held->durability),
                                                                 static_cast<double>(full), *facts, items::kMoneyTier, vendor::TaxRate{}, progress_.level);
        untaxed_total += untaxed.ok ? untaxed.total : quote.total;
        mended.push_back({*held, full});
    }
    if (!wallet_.can_pay(total)) {
        return refuse("the purse holds " + std::to_string(wallet_.copper()) + " copper and the repair costs " + std::to_string(total) + " (not enough money)");
    }
    const auto plan = std::make_shared<CoupledPlan>();   // (a repair that pays a node tax is stored with it: step 4 of the nodes in Postgres)
    plan->kind = "repair";
    plan_snapshot(*plan);
    // the wear is mended to full; the client is told with one durability update per storage and the money callout
    struct Update {
        bootstrap::ItemStorage storage;
        int32_t                slot;
        float                  durability;
    };
    std::vector<Update> updates;
    for (const Mended& m : mended) {
        if (!inventory_.set_durability(m.item.container, m.item.slot, m.item.instance_guid, m.full)) return refuse("the item's durability could not be set");
        updates.push_back({bootstrap::item_storage_of(m.item.container), m.item.slot, m.full});
    }
    const int64_t before = wallet_.copper();
    wallet_.pay(total);   // checked above: it cannot be short
    // Node citizenship: contributed by MrJambix in #19.
    const int64_t tax_paid = governed && shop_node != 0 && total > untaxed_total ? total - untaxed_total : 0;   // the repair's tax goes to the node's treasury
    inventory_dirty_ = true;
    inventory_changed_ = true;
    const size_t items_mended = mended.size();
    const auto answer = [=, this](Connection& cc) {
        ++items_applied_;
        ++vendor_repairs_;
        for (size_t i = 0; i < updates.size(); ++i) {
            const Update u = updates[i];
            if (i + 1 < updates.size()) {
                queue("ClientUpdateItemDurability", [u](bootstrap::PlayerBootstrap& pb) { return pb.item_durability(u.storage, u.slot, u.durability); }, cc, /*must_build=*/true);
            } else {
                const int64_t delta = -total;
                queue("repair answer", [u, delta](bootstrap::PlayerBootstrap& pb) { return pb.repair_answer(u.storage, u.slot, u.durability, items::kMoneyTier, delta); }, cc, /*must_build=*/true);
            }
        }
        pb_.set_currency(items::kCopperCurrency, wallet_.copper());
        queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, cc, /*must_build=*/true);
        spdlog::log(level_for(vendor_logged_), "[session] {}: repaired {} item(s) at the shop for {} copper ({} -> {})", name(), items_mended, total, before, wallet_.copper());
    };
    if (tax_paid > 0 && world_->has_node_writer()) {
        // the purse and the tax are stored by ONE call of the character service: all of it or none (the money and the wear come back when the store did not take it)
        plan->treasury_node = shop_node;
        plan->treasury_delta = tax_paid;
        std::vector<std::pair<svc::InventoryItem, float>> worn;   // what each item's durability was
        for (const Mended& m : mended) worn.emplace_back(m.item, m.item.durability);
        node_job(conn, now, 0, nullptr, answer, [this, worn](Connection& cc) {
            ++vendor_refused_;
            for (const auto& [item, durability] : worn) inventory_.set_durability(item.container, item.slot, item.instance_guid, durability);
            resync_storage(cc, last_now_);
        }, plan);
        return;
    }
    if (tax_paid > 0) {
        governed->add_treasury(shop_node, tax_paid);
        world_->save_elections();
    }
    answer(conn);
}

PlayerSession::GmMoneyResult PlayerSession::gm_give_money(Connection& conn, int64_t copper, Clock::time_point now, const std::string& by) {
    (void)now;
    GmMoneyResult r;
    r.previous = wallet_.copper();
    r.balance = r.previous;
    if (bags_commit_pending()) {
        r.refusal = bags_commit_refusal();
        return r;
    }
    if (copper < 1) {
        r.refusal = "the amount must be at least 1 copper";
        return r;
    }
    if (wallet_.room() == 0) {
        r.refusal = name() + "'s purse is full (" + std::to_string(items::kMoneyCap) + " copper, 1,000 gold)";
        return r;
    }
    if (!room_for(3)) {
        r.refusal = name() + "'s connection is busy: try again in a moment";
        return r;
    }
    r.added = wallet_.give(copper);
    r.balance = wallet_.copper();
    r.ok = true;
    inventory_dirty_ = true;
    inventory_changed_ = true;
    pb_.set_currency(items::kCopperCurrency, wallet_.copper());
    const int64_t shown = r.added;
    queue("ClientShowCurrencyCallout", [shown](bootstrap::PlayerBootstrap& pb) { return pb.currency_callout(items::kMoneyTier, shown); }, conn, /*must_build=*/true);
    queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, conn, /*must_build=*/true);
    spdlog::info("[gm] {}: {} copper added by {} ({} -> {}{})", name(), r.added, by, r.previous, r.balance, r.added < copper ? "; the purse is full, the rest is not added" : "");
    return r;
}

PlayerSession::GmMoneyResult PlayerSession::gm_give_node_currency(Connection& conn, int64_t amount, Clock::time_point now, const std::string& by) {
    (void)now;
    GmMoneyResult r;
    r.previous = wallet_.balance(items::kNodeCurrency);
    r.balance = r.previous;
    if (bags_commit_pending()) {   // (as the grant of copper: a trade or crate commit writes the same bags and purse in a call of its own)
        r.refusal = bags_commit_refusal();
        return r;
    }
    if (world_bags_saving()) {   // (a commit the world still saves for this character, as a session that ended left it)
        r.refusal = name() + ((world_ && world_->trade_saving(character_id_))
                                  ? "'s bags are being saved for a player trade: try again in a moment"
                                  : "'s bags are being saved for a ground crate: try again in a moment");
        return r;
    }
    if (amount < 1) {
        r.refusal = "the amount must be at least 1 node currency";
        return r;
    }
    if (wallet_.node_currency_room() == 0) {
        r.refusal = name() + "'s node currency is full (" + std::to_string(items::kNodeCurrencyCap) + ")";
        return r;
    }
    if (node_bags_in_flight()) {
        // a call of the node's store is out with the bags: were it refused, its undo would take this grant back (a purchase in node currency waits the same way)
        r.refusal = name() + "'s bags are being saved for a node action: try again in a moment";
        return r;
    }
    if (!room_for(3)) {
        r.refusal = name() + "'s connection is busy: try again in a moment";
        return r;
    }
    r.added = wallet_.give_node_currency(amount);
    r.balance = wallet_.balance(items::kNodeCurrency);
    r.ok = true;
    inventory_dirty_ = true;
    inventory_changed_ = true;
    pb_.set_currency(items::kNodeCurrency, r.balance);
    const int64_t shown = r.added;
    queue("ClientShowCurrencyCallout", [shown](bootstrap::PlayerBootstrap& pb) { return pb.currency_callout(items::kNodeCurrencyTier, shown); }, conn, /*must_build=*/true);
    queue("Currencies", [](bootstrap::PlayerBootstrap& pb) { return pb.currencies_update(); }, conn, /*must_build=*/true);
    hand_over_inventory("a game master's grant of node currency", /*periodic=*/false);   // (a test grant that is not lost to a restart before the next periodic save)
    spdlog::info("[gm] {}: {} node currency added by {} ({} -> {}{})", name(), r.added, by, r.previous, r.balance, r.added < amount ? "; the purse is full, the rest is not added" : "");
    return r;
}

/// The client calls of vendors and the node tax table (session/rpc_table.h).
void PlayerSession::register_vendors_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerHandleVendorPurchase", [](PlayerSession& s, const RpcContext& c) { s.on_vendor_purchase(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerOpenVendor", [](PlayerSession& s, const RpcContext& c) { s.on_open_vendor(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerGetNodeTaxTable", [](PlayerSession& s, const RpcContext& c) { s.on_node_tax_request(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerHandleVendorTransaction", [](PlayerSession& s, const RpcContext& c) { s.on_vendor_transaction(c.conn, c.rpc, c.now); });
}

}}  // namespace aoc::worldd
