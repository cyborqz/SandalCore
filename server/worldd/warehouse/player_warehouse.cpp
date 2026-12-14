// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  warehouse/player_warehouse.cpp  (storage clerks, step 0, "put it in, take it out")
//
//  The session's side of the storage clerk's window.
//
//  The base item chunk.  The character's base chunk gets its component on the pawn when the character joins, and OwnerInfo lists it in NodeItemContainers (list_item_chunk), as retail's login
//  does: the client asks for its data and has it before any window opens.  The chunk stays listed for good.
//
//  The window.  The clerk's line "I want to access my storage." ends the conversation and opens the warehouse of the town the clerk stands in, in two halves.  The first half (open_warehouse)
//  gives the town's tabs their components (read-only, not listed) and has OwnerInfo name the town in WarehouseMaterialTabsByIds and WarehouseCrateTabsByIds: the client builds the
//  "Materials" and "Crate" rows of the window's left list from those two lists, and hides a row whose list is empty.  The second half (finish_open_warehouse), one reply delay later, goes out in
//  retail's packet order: the window call (an RPC goes out before the property updates of its frame), the conversation's clear, then OwnerInfo's lists naming the tabs and their bReadOnly 0.  The
//  client builds the window from what it holds when the call arrives (the town's entry of the Materials row, which asks for the town's tabs with ServerFetchWarehouse because none is listed yet)
//  and again when each list arrives (it asks for the data of every container that is new in a list, and builds the tab buttons and the Crate row).  So the components must be on the client, and
//  mapped, before a list names them: the first half is that.  The client then asks for the summary and the data and moves stacks (ServerRequestStorageEvent) and closes the window
//  (ServerCloseWarehouse).  A clerk who is gone, a walk of 12 m or more away and death close it too: the tab lists empty and the tabs read-only, as the client's close does.
//
//  The purchases.  The Upgrade button of the item storage (ServerPurchaseWarehouseStorageItemChunk) and each material tab's own button (ServerPurchaseWarehouseStorageMaterialTab) send the record
//  and nothing else; the town is the one the open window is for.  Both are judged whole by the same checks (storage_deal) and the book (Book::buy_chunk, Book::buy_tab).  A purchase that holds takes
//  the Gold from the purse, adds the container to the character's list, gives the pawn its component and answers: the callout, then one pawn update with the new component, OwnerInfo's list and the purse (the client then
//  asks for a tab's data and the summary itself).  A chunk's answer has its data in the middle: the update that makes the component, the chunk's data, then the update that lists it and carries the
//  purse, for the window draws a chunk's slots when the list names it, from the slot count the data sets.  One save carries the purse and the list with the bags.  A purchase that does not hold is refused with the game's storage
//  error and the summary and the open containers' data sent again, and nothing changes.
//
//  The jobs.  A material tab of the town (the free base tab, a Citizen tab, a tab the character bought) is given a job from the tab's own list (ServerSpecializeWarehouseContainer: the job's
//  record, the tab's index in the town's list, which is its ResourceStorageComponentIndex, and the kind of storage; the town is the window's).  The call is judged whole by the same checks and the
//  book (Book::specialize_tab).  A job that holds sets the tab's grid, replaces the tab's component with a new one (the client asks for the data of every component it did not know, and builds the
//  tab from it), and is saved in the same call as the purse and the items: with the bought tab, or, for the free base tab, which the character never bought, as a row of its own.  There is no
//  callout and no summary change.  The empty choice of the tab's list (the call leaves the record out, so it reads as 0) resets the tab the same way: a new component with no specialization and
//  no stack-size modifiers, the town's own grid, and the saved specialization gone (the bought tab's is 0, the free tab's row is left out).  A tab that holds items is refused with the game's
//  storage error 4; every other refusal tells the client no number (the game has none) and sends the summary and the open containers' data again.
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
#include "vendor/node_tax.h"
#include "vendor/sell_rules.h"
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

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
namespace schema = ::aoc::protocol::schema;
namespace wire = ::aoc::protocol::wire;
using bootstrap::Role;
using protocol::emit::FIntrepidNetworkGUID;

bool PlayerSession::add_chunk_component(const warehouse::Spec& spec) {
    for (const WhComponent& w : wh_components_) {
        if (w.key == spec.key) return false;   // (made already)
    }
    WhComponent made;
    made.key = spec.key;
    made.spec = spec;
    made.comp.kind = bootstrap::WarehouseComponent::Kind::ItemChunk;
    made.comp.guid = world_->mint_guid();
    made.comp.record = spec.key.record;
    made.comp.listed = true;
    wh_components_.push_back(std::move(made));
    return true;
}

bool PlayerSession::add_tab_component(const warehouse::Spec& spec) {
    for (const WhComponent& w : wh_components_) {
        if (w.key == spec.key) return false;   // (made already)
    }
    WhComponent made;
    made.key = spec.key;
    made.spec = spec;
    made.comp.kind = bootstrap::WarehouseComponent::Kind::MaterialTab;
    made.comp.guid = world_->mint_guid();
    made.comp.node = spec.key.node;
    made.comp.record = spec.key.record;
    made.comp.index = spec.index;
    made.comp.member = spec.member;
    made.comp.specialization = spec.specialization;
    made.comp.stack_mods = spec.stack_mods;
    made.comp.listed = true;       // bought at an open window: listed and writable at once
    made.comp.read_only = false;
    wh_components_.push_back(std::move(made));
    return true;
}

void PlayerSession::list_item_chunk(Connection& conn) {
    const warehouse::Book* book = world_ ? world_->warehouses() : nullptr;
    const std::optional<warehouse::Spec> base = book ? book->base_chunk() : std::nullopt;
    if (!base) return;
    // the base chunk, then the chunks the character bought, in the order it bought them
    bool added = add_chunk_component(*base);
    for (const int64_t record : wh_storage_.bought_chunks()) {
        if (const auto spec = book->chunk_spec(record)) added = add_chunk_component(*spec) || added;
    }
    if (!added) return;
    std::vector<bootstrap::WarehouseComponent> comps;
    for (const WhComponent& w : wh_components_) comps.push_back(w.comp);
    queue("the item chunk", [comps](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (!pb.set_warehouse_components(comps)) return std::nullopt;
        return pb.warehouse_update();
    }, conn);
}

bool PlayerSession::open_warehouse(Connection& conn, const world::WorldActor& npc, int access_config, Clock::time_point /*now*/) {
    const auto refuse = [&](const std::string& why) {
        ++wh_refused_;
        spdlog::log(level_for(wh_logged_), "[session] {}: {}'s storage does not open: {}", name(), npc.npc.name, why);
        return false;
    };
    const warehouse::Book* book = world_ ? world_->warehouses() : nullptr;
    if (!book) return refuse("worldd has no warehouse data (rebuild content.db with this checkout's contentc)");
    const world::CityNodes* nodes = world_->city_nodes();
    if (!nodes) return refuse("worldd has no city nodes");
    const world::NodeSite site = nodes->node_at(npc.x, npc.y);
    const world::CityNodeInfo* town = nodes->by_rank(site.node_rank);
    if (!town) return refuse("the clerk stands in no town");
    if (!book->node(town->guid)) return refuse("the town " + town->display_name + " has no warehouse in the data");
    const GoodPosition at = checker_.good();
    const double dx = npc.x - at.x, dy = npc.y - at.y, dz = npc.z - at.z;
    if (dx * dx + dy * dy + dz * dz >= vendor::kShopRangeCm * vendor::kShopRangeCm) {
        return refuse("the clerk is " + std::to_string(static_cast<int>(std::sqrt(dx * dx + dy * dy + dz * dz) / 100.0)) + " m away (a window opens within 12 m)");
    }
    if (!room_for(4)) return refuse("the connection is busy");
    warehouse::Facts facts;
    facts.node = town->guid;
    facts.level = nodes->level_of(town->guid);
    // Node citizenship: contributed by MrJambix in #19.
    facts.citizen_node = pb_.setup().citizen_node;
    facts.reputation_rank = reputation_rank_at(town->guid);
    std::vector<warehouse::Spec> specs = book->owned(town->guid, facts, wh_storage_.bought_chunks(), wh_storage_.bought_tabs(town->guid), wh_storage_.tab_jobs(town->guid));
    // the containers the access config allows: 1 the item chunks, 2 the town's materials, 4 its cargo
    specs.erase(std::remove_if(specs.begin(), specs.end(),
                               [&](const warehouse::Spec& s) {
                                   const int bit = s.key.area == warehouse::Area::Items ? repl::kAccessGlobalItems : s.key.area == warehouse::Area::Materials ? repl::kAccessNodeMaterials : repl::kAccessNodeCrates;
                                   return (access_config & bit) == 0;
                               }),
                specs.end());
    if (specs.empty()) return refuse("the town offers no container for access config " + std::to_string(access_config));

    // the components: a container the connection has not met yet gets a new one (a guid of its own).  What `comp` holds is the state the open window has (the tabs listed and writable); the first
    // half below sends them read-only and unlisted.
    for (WhComponent& w : wh_components_) {
        if (w.comp.kind != bootstrap::WarehouseComponent::Kind::ItemChunk) {
            w.comp.listed = false;
            w.comp.read_only = true;
        }
    }
    bool has_cargo = false;
    for (const warehouse::Spec& s : specs) {
        WhComponent* have = nullptr;
        for (WhComponent& w : wh_components_) {
            if (w.key == s.key) have = &w;
        }
        if (!have) {
            WhComponent made;
            made.key = s.key;
            made.comp.kind = s.key.area == warehouse::Area::Items ? bootstrap::WarehouseComponent::Kind::ItemChunk
                             : s.key.area == warehouse::Area::Materials ? bootstrap::WarehouseComponent::Kind::MaterialTab
                                                                         : bootstrap::WarehouseComponent::Kind::CargoTab;
            made.comp.guid = world_->mint_guid();
            made.comp.node = s.key.node;
            made.comp.record = s.key.record;
            wh_components_.push_back(std::move(made));
            have = &wh_components_.back();
        }
        have->spec = s;
        have->comp.index = s.index;
        have->comp.member = s.member;
        have->comp.specialization = s.specialization;
        have->comp.stack_mods = s.stack_mods;
        have->comp.listed = true;
        have->comp.read_only = false;
        has_cargo = has_cargo || s.key.area == warehouse::Area::Cargo;
    }

    // the first half: what the client must hold before the window call.  The tabs exist (read-only, not listed), the base chunk is listed, and OwnerInfo names the town for the Materials row
    // (and for the Crate row where the town has a cargo tab).
    std::vector<bootstrap::WarehouseComponent> first;
    for (const WhComponent& w : wh_components_) {
        bootstrap::WarehouseComponent c = w.comp;
        if (c.kind != bootstrap::WarehouseComponent::Kind::ItemChunk) {
            c.listed = false;
            c.read_only = true;
        }
        first.push_back(c);
    }
    const std::vector<int64_t> material_nodes{town->guid};
    const std::vector<int64_t> crate_nodes = has_cargo ? std::vector<int64_t>{town->guid} : std::vector<int64_t>{};
    queue("the warehouse components", [first, material_nodes, crate_nodes](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (!pb.set_warehouse_components(first) || !pb.set_warehouse_nodes(material_nodes, crate_nodes)) return std::nullopt;
        return pb.warehouse_update();
    }, conn);

    wh_open_ = true;
    ++wh_gen_;
    wh_clerk_ = npc.id;
    wh_access_ = static_cast<uint8_t>(access_config);
    wh_window_.node = town->guid;
    wh_window_.specs = specs;
    ++wh_opens_;
    size_t held = 0;
    for (const warehouse::Spec& s : specs) held += wh_storage_.items_of(s.key).size();
    spdlog::log(level_for(wh_logged_), "[session] {}: opens the storage of {} ({} container(s), {} stored item(s))", name(), town->display_name, specs.size(), held);
    return true;
}

void PlayerSession::finish_open_warehouse(Connection& conn, Clock::time_point now, bool clear) {
    if (!wh_open_) return;
    const uint32_t gen = wh_gen_;
    const int64_t node = wh_window_.node;
    const uint8_t config = wh_access_;
    // (each step is dropped when the window has closed or been opened again by the time its turn comes)
    queue_later("ClientOpenWarehouseWindow", [this, gen, node, config](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (gen != wh_gen_ || !wh_open_) return std::nullopt;
        return pb.open_warehouse_window(node, config);
    }, conn, now);
    if (clear) send_dialogue_later(conn, now);
    std::vector<bootstrap::WarehouseComponent> comps;
    for (const WhComponent& w : wh_components_) comps.push_back(w.comp);
    queue_later("the warehouse lists", [this, gen, comps](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (gen != wh_gen_ || !wh_open_) return std::nullopt;
        if (!pb.set_warehouse_components(comps)) return std::nullopt;
        return pb.warehouse_update();
    }, conn, now);
}

void PlayerSession::send_dialogue_later(Connection& conn, Clock::time_point now) {
    const bootstrap::PlayerBootstrap::DialogueView v = dialogue_view();
    queue_later("dialogue", [v](bootstrap::PlayerBootstrap& pb) { return pb.dialogue_update(v); }, conn, now);
}

void PlayerSession::close_warehouse(Connection& conn, const char* why) {
    if (!wh_open_) return;
    wh_open_ = false;
    ++wh_gen_;
    wh_clerk_ = 0;
    wh_window_ = warehouse::OpenWindow{};
    for (WhComponent& w : wh_components_) {
        if (w.comp.kind != bootstrap::WarehouseComponent::Kind::ItemChunk) {
            w.comp.listed = false;
            w.comp.read_only = true;
        }
    }
    std::vector<bootstrap::WarehouseComponent> comps;
    for (const WhComponent& w : wh_components_) comps.push_back(w.comp);
    queue("the warehouse components", [comps](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (!pb.set_warehouse_components(comps)) return std::nullopt;
        return pb.warehouse_update();
    }, conn);
    spdlog::log(level_for(wh_logged_), "[session] {}: the storage window closes: {}", name(), why);
}

void PlayerSession::on_warehouse_close(Connection& conn) { close_warehouse(conn, "the client closed the window"); }

namespace {

/// A town's name for the log.
std::string town_called(const world::CityNodes* nodes, int64_t node) {
    const world::CityNodeInfo* town = nodes && node != 0 ? nodes->by_guid(node) : nullptr;
    return town ? town->display_name : node != 0 ? std::to_string(node) : std::string("no town");
}

}  // namespace

void PlayerSession::refuse_storage_purchase(Connection& conn, const char* what, int64_t record, warehouse::WarehouseError error, const std::string& why, int64_t price_copper, Clock::time_point now) {
    ++wh_refused_;
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    spdlog::log(level_for(wh_refused_logged_), "[session] {}: the purchase of storage {} {} at {} is refused with {} ({}): price {} copper, purse {} copper, nothing taken", name(), what, record,
                wh_open_ ? town_called(nodes, wh_window_.node) : std::string("no clerk (no window is open)"), warehouse::warehouse_error_name(error), why, price_copper, wallet_.copper());
    const uint8_t code = static_cast<uint8_t>(error);
    queue("ClientReportWarehouseError", [code](bootstrap::PlayerBootstrap& pb) { return pb.warehouse_error(code); }, conn, /*must_build=*/true);
    resync_warehouse_window(conn, now);
}

void PlayerSession::refuse_tab_job(Connection& conn, int64_t record, std::optional<warehouse::WarehouseError> error, const std::string& why, Clock::time_point now) {
    ++wh_refused_;
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    spdlog::log(level_for(wh_refused_logged_), "[session] {}: the job {} for a storage tab at {} is refused{} ({}): nothing changed", name(), record,
                wh_open_ ? town_called(nodes, wh_window_.node) : std::string("no clerk (no window is open)"),
                error ? std::string(" with ") + warehouse::warehouse_error_name(*error) : std::string(", no error number is sent"), why);
    if (error) {
        const uint8_t code = static_cast<uint8_t>(*error);
        queue("ClientReportWarehouseError", [code](bootstrap::PlayerBootstrap& pb) { return pb.warehouse_error(code); }, conn, /*must_build=*/true);
    }
    resync_warehouse_window(conn, now);
}

void PlayerSession::resync_warehouse_window(Connection& conn, Clock::time_point now) {
    // the window is told what is where again: the summary, then the data of the containers it has open (a refusal repeated over and over gets that a few times, then nothing more)
    if (!wh_open_ || !resync_budget_.take(now) || !room_for(1 + wh_window_.specs.size())) return;
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    const warehouse::Book* book = world_ ? world_->warehouses() : nullptr;
    if (book && nodes) {
        warehouse::Facts facts;
        facts.node = wh_window_.node;
        facts.level = nodes->level_of(wh_window_.node);
        // Node citizenship: contributed by MrJambix in #19.
        facts.citizen_node = pb_.setup().citizen_node;
        facts.reputation_rank = reputation_rank_at(wh_window_.node);
        if (const auto summary = book->summary(wh_window_.node, facts, wh_storage_.bought_chunks())) {
            const repl::WarehouseSummary s = *summary;
            queue("ClientReceiveWarehouseSummary", [s](bootstrap::PlayerBootstrap& pb) { return pb.warehouse_summary(s); }, conn, /*must_build=*/true);
        }
    }
    for (const warehouse::Spec& s : wh_window_.specs) {
        for (const WhComponent& w : wh_components_) {
            if (!(w.key == s.key)) continue;
            repl::StoragePayload data = warehouse::payload_of(s, wh_storage_, &item_catalog());
            data.target = w.comp.guid;
            queue("ClientReceiveStoragePayload", [data](bootstrap::PlayerBootstrap& pb) { return pb.container_payload(data); }, conn);
        }
    }
}

std::optional<PlayerSession::StorageDeal> PlayerSession::storage_deal(Connection& conn, const char* rpc_name, const char* what, int64_t record, uint8_t access_bit, Clock::time_point now, bool job) {
    using warehouse::WarehouseError;
    if (!within_budget(wh_budget_, rpc_name, now) || !room_for(6)) return std::nullopt;
    // `silent`: a refusal of a tab job that has no number in the game (no window, no clerk in reach, an access the window does not show): nothing is sent but the window's data again
    const auto refuse = [&](WarehouseError error, const std::string& why, bool silent = false) -> std::optional<StorageDeal> {
        if (job) refuse_tab_job(conn, record, silent ? std::nullopt : std::optional<WarehouseError>(error), why, now);
        else refuse_storage_purchase(conn, what, record, error, why, 0, now);
        return std::nullopt;
    };
    // the purchase takes the Gold from the purse and adds the container to the character's list, and one save writes both with the bags.  A call of a node's store that is out (a join, the dues, a
    // crate, a taxed purchase) and a player trade's commit (this session's, or one the world still saves for the character after a session that ended left it) each write the same bags and
    // purse in a call of their own, from the copy they were made from: a purchase made now would be written under that call or over it, and were the call refused its undo would take the
    // purchase back too.  Nothing is taken; the player is told why, with the line the other waits use (the node's first, as node_job and the shops tell them)
    if (node_bags_in_flight()) {
        say(conn, "Your last change to the node is still being saved. Try again in a moment.", now);
        return refuse(WarehouseError::General, "a node action is writing this character's bags: the purchase waits (try again in a moment)");
    }
    if (bags_commit_pending() || world_bags_saving()) {
        say(conn, "Your bags are being saved for something else. Try again in a moment.", now);
        return refuse(WarehouseError::General,
                      (trade_commit_pending() || (world_ && world_->trade_saving(character_id_)))
                          ? "a player trade is saving this character's bags: the purchase waits (try again in a moment)"
                          : "a ground crate is saving this character's bags: the purchase waits (try again in a moment)");
    }
    // the window of a clerk that is still within reach: the call names a container and no town, so the window's town is where it is bought
    const world::WorldActor* clerk = wh_open_ && registry_ ? registry_->find(wh_clerk_) : nullptr;
    if (!wh_open_) return refuse(WarehouseError::InvalidLocation, "no storage window is open", true);
    if (!clerk) return refuse(WarehouseError::InvalidLocation, "the clerk is gone", true);
    {
        const GoodPosition at = checker_.good();
        const double dx = clerk->x - at.x, dy = clerk->y - at.y, dz = clerk->z - at.z;
        if (dx * dx + dy * dy + dz * dz >= vendor::kShopRangeCm * vendor::kShopRangeCm) return refuse(WarehouseError::InvalidLocation, "the clerk is not within reach", true);
    }
    if ((wh_access_ & access_bit) == 0) {
        return refuse(WarehouseError::InvalidLocation, access_bit == repl::kAccessGlobalItems ? "the window does not show the item chunks" : "the window does not show the material tabs", true);
    }
    // the character service keeps this many bought containers and refuses a save with more, which would lose the purchase: nothing more is sold past it (the game's "maximum purchased").  A job
    // adds no container.
    if (!job && wh_storage_.bought().size() >= warehouse::kMaxBoughtContainers) return refuse(WarehouseError::MaxSlotsExceeded, "the character has bought as many containers as the character service stores");
    StorageDeal deal;
    deal.book = world_ ? world_->warehouses() : nullptr;
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    if (!deal.book || !nodes) return refuse(WarehouseError::InvalidLocation, "worldd has no warehouse data");
    deal.facts.node = wh_window_.node;
    deal.facts.level = nodes->level_of(wh_window_.node);
    // Node citizenship: contributed by MrJambix in #19.
    deal.facts.citizen_node = pb_.setup().citizen_node;
    deal.facts.reputation_rank = reputation_rank_at(wh_window_.node);
    return deal;
}

void PlayerSession::complete_storage_purchase(Connection& conn, const char* what, int64_t record, const warehouse::Book::Purchase& deal, int64_t purse_before) {
    if (!wh_window_.find(deal.spec.key)) wh_window_.specs.push_back(deal.spec);
    for (WhComponent& w : wh_components_) {
        if (w.key == deal.spec.key) w.spec = deal.spec;
    }
    inventory_dirty_ = true;
    inventory_changed_ = true;
    const bool chunk = deal.spec.key.area == warehouse::Area::Items;
    const int64_t purse = wallet_.copper();
    if (!chunk) pb_.set_currency(items::kCopperCurrency, purse);
    std::vector<bootstrap::WarehouseComponent> comps;
    for (const WhComponent& w : wh_components_) comps.push_back(w.comp);
    // the answer: the callout, then one pawn update with the new component, OwnerInfo's list of its kind and the purse (the client then asks for a tab's data and the summary itself)
    if (deal.copper > 0) {
        const int64_t shown = -deal.copper;
        queue("ClientShowCurrencyCallout", [shown](bootstrap::PlayerBootstrap& pb) { return pb.currency_callout(items::kMoneyTier, shown); }, conn, /*must_build=*/true);
    }
    if (chunk) {
        // The window draws a chunk's slots at the moment OwnerInfo's list names it, from the slot count that only the chunk's data carries (a new component has none).  So the chunk's data goes between
        // two pawn updates: the one that makes the component, not listed yet, then the data, then the one that lists it.  The client's own request for the data is answered as well.
        std::vector<bootstrap::WarehouseComponent> made = comps;
        repl::StoragePayload data = warehouse::payload_of(deal.spec, wh_storage_, &item_catalog());
        for (bootstrap::WarehouseComponent& c : made) {
            if (c.kind != bootstrap::WarehouseComponent::Kind::ItemChunk || c.record != deal.spec.key.record) continue;
            c.listed = false;
            data.target = c.guid;
        }
        queue("the bought container, not listed", [made](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
            if (!pb.set_warehouse_components(made)) return std::nullopt;
            return pb.warehouse_update();
        }, conn, /*must_build=*/true);
        queue("ClientReceiveStoragePayload", [data](bootstrap::PlayerBootstrap& pb) { return pb.container_payload(data); }, conn, /*must_build=*/true);
    }
    queue("the bought container", [comps, chunk, purse](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (chunk) pb.set_currency(items::kCopperCurrency, purse);   // (a chunk's purse goes with its list, after its data)
        if (!pb.set_warehouse_components(comps)) return std::nullopt;
        return pb.warehouse_update();
    }, conn, /*must_build=*/true);
    ++wh_purchases_;
    std::string price;
    for (const std::string& p : deal.prices) price += (price.empty() ? "" : " + ") + p;
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    const std::string shape = deal.spec.grid() ? std::to_string(deal.spec.columns) + " x " + std::to_string(deal.spec.rows) : std::to_string(deal.spec.slots) + " slots";
    spdlog::info("[session] {}: bought storage {} {} ({}) at {} for {} = {} copper: purse {} -> {} copper, saved with the container list", name(), what, record, shape,
                 town_called(nodes, wh_window_.node), price.empty() ? "nothing" : price, deal.copper, purse_before, wallet_.copper());
    hand_over_inventory(deal.spec.grid() ? "a storage tab was bought" : "a storage chunk was bought", /*periodic=*/false);
}

void PlayerSession::on_warehouse_purchase_chunk(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto record = repl::parse_purchase_item_chunk(rpc.call);
    if (!record) {
        if (wh_unreadable_logged_++ == 0) {
            spdlog::warn("[session] {}: a ServerPurchaseWarehouseStorageItemChunk does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc.call.param_bits);
        }
        return;
    }
    using warehouse::WarehouseError;
    const auto judged = storage_deal(conn, "ServerPurchaseWarehouseStorageItemChunk", "chunk", *record, repl::kAccessGlobalItems, now);
    if (!judged) return;
    const warehouse::Book::Purchase deal = judged->book->buy_chunk(wh_window_.node, judged->facts, *record, wh_storage_.bought_chunks());
    if (deal.error) return refuse_storage_purchase(conn, "chunk", *record, *deal.error, deal.why, deal.copper, now);
    if (!wallet_.can_pay(deal.copper)) {
        return refuse_storage_purchase(conn, "chunk", *record, WarehouseError::InsufficientCurrency, "the purse holds " + std::to_string(wallet_.copper()) + " copper", deal.copper, now);
    }
    // bought: the purse, the chunk and its component change together, and one save carries the purse with the new list of containers (the character service stores both in one transaction)
    const int64_t before = wallet_.copper();
    wallet_.pay(deal.copper);   // checked above: it cannot be short
    wh_storage_.add_bought(deal.spec.key);
    add_chunk_component(deal.spec);
    complete_storage_purchase(conn, "chunk", *record, deal, before);
}

void PlayerSession::on_warehouse_purchase_tab(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto record = repl::parse_purchase_material_tab(rpc.call);
    if (!record) {
        if (wh_unreadable_logged_++ == 0) {
            spdlog::warn("[session] {}: a ServerPurchaseWarehouseStorageMaterialTab does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc.call.param_bits);
        }
        return;
    }
    using warehouse::WarehouseError;
    const auto judged = storage_deal(conn, "ServerPurchaseWarehouseStorageMaterialTab", "tab", *record, repl::kAccessNodeMaterials, now);
    if (!judged) return;
    const warehouse::Book::Purchase deal = judged->book->buy_tab(wh_window_.node, judged->facts, *record, wh_storage_.bought_tabs(wh_window_.node));
    if (deal.error) return refuse_storage_purchase(conn, "tab", *record, *deal.error, deal.why, deal.copper, now);
    if (!wallet_.can_pay(deal.copper)) {
        return refuse_storage_purchase(conn, "tab", *record, WarehouseError::InsufficientCurrency, "the purse holds " + std::to_string(wallet_.copper()) + " copper", deal.copper, now);
    }
    // bought: the purse, the tab (the town's, in the order bought) and its component change together, and one save carries the purse with the new list of containers
    const int64_t before = wallet_.copper();
    wallet_.pay(deal.copper);   // checked above: it cannot be short
    wh_storage_.add_bought(deal.spec.key);
    add_tab_component(deal.spec);
    complete_storage_purchase(conn, "tab", *record, deal, before);
}

void PlayerSession::on_warehouse_specialize_tab(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto call = repl::parse_specialize_tab(rpc.call);
    if (!call) {
        if (wh_unreadable_logged_++ == 0) {
            spdlog::warn("[session] {}: a ServerSpecializeWarehouseContainer does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc.call.param_bits);
        }
        return;
    }
    const auto judged = storage_deal(conn, "ServerSpecializeWarehouseContainer", "tab job", call->record, repl::kAccessNodeMaterials, now, /*job=*/true);
    if (!judged) return;
    // every job makes a component the client is never told to drop (the pawn keeps them until the character leaves), so a session gives only so many
    if (wh_jobs_ >= warehouse::kMaxTabJobChanges) {
        return refuse_tab_job(conn, call->record, std::nullopt, "this session has given tab jobs " + std::to_string(wh_jobs_) + " times: more wait for its next login", now);
    }
    const warehouse::Book::Specialization deal = judged->book->specialize_tab(wh_window_.node, judged->facts, call->index, call->record, call->storage_type, wh_storage_);
    if (!deal.ok) return refuse_tab_job(conn, call->record, deal.error, "tab index " + std::to_string(call->index) + ": " + deal.why, now);
    // given: the job, the tab's grid and its component change together, and one save carries the job (with the bought tab, or as the free tab's row).  The component is a new one (a guid of its
    // own): the client asks for the data of every component it did not hold, and builds the tab's grid from it; the one it had is no longer listed.
    const warehouse::Key key = deal.spec.key;
    const bool kept = wh_storage_.has_bought(key) ? wh_storage_.set_job(key, deal.spec.specialization) : wh_storage_.set_free_job(key, deal.spec.specialization);
    if (!kept) return refuse_tab_job(conn, call->record, std::nullopt, "tab " + std::to_string(key.record) + " cannot keep a job", now);
    for (WhComponent& w : wh_components_) {
        if (!(w.key == key)) continue;
        w.spec = deal.spec;
        w.comp.guid = world_->mint_guid();
        w.comp.specialization = deal.spec.specialization;
        w.comp.stack_mods = deal.spec.stack_mods;   // the new component's first state carries them (none for General)
    }
    for (warehouse::Spec& s : wh_window_.specs) {
        if (s.key == key) s = deal.spec;
    }
    ++wh_jobs_;
    inventory_dirty_ = true;
    inventory_changed_ = true;
    std::vector<bootstrap::WarehouseComponent> comps;
    for (const WhComponent& w : wh_components_) comps.push_back(w.comp);
    queue("the tab's new component", [comps](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (!pb.set_warehouse_components(comps)) return std::nullopt;
        return pb.warehouse_update();
    }, conn, /*must_build=*/true);
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    const content::WarehouseSpecializationRow* given = judged->book->job(deal.spec.specialization);
    const std::string was = deal.before == 0 ? std::string("none") : std::to_string(deal.before);
    if (deal.spec.specialization == 0) {
        spdlog::info("[session] {}: reset storage tab {} (index {}, {}) at {} to the town's own {} x {} grid, no specialization (it was {}): saved with the warehouse", name(), key.record, deal.spec.index,
                     wh_storage_.has_bought(key) ? "bought" : "free", town_called(nodes, wh_window_.node), deal.spec.columns, deal.spec.rows, was);
    } else {
        spdlog::info("[session] {}: gave storage tab {} (index {}, {}) at {} the job {} ({}), a {} x {} grid (the job was {}): saved with the warehouse", name(), key.record, deal.spec.index,
                     wh_storage_.has_bought(key) ? "bought" : "free", town_called(nodes, wh_window_.node), deal.spec.specialization, given ? given->name : std::string("?"), deal.spec.columns,
                     deal.spec.rows, was);
    }
    hand_over_inventory(deal.spec.specialization == 0 ? "a storage tab was reset" : "a storage tab was given a job", /*periodic=*/false);
}

void PlayerSession::run_warehouse(Connection& conn, Clock::time_point /*now*/) {
    if (!wh_open_) return;
    if (dead_) return close_warehouse(conn, "the player is dead");
    const world::WorldActor* clerk = registry_ ? registry_->find(wh_clerk_) : nullptr;
    if (!clerk) return close_warehouse(conn, "the clerk is gone");
    const GoodPosition at = checker_.good();
    const double dx = clerk->x - at.x, dy = clerk->y - at.y, dz = clerk->z - at.z;
    if (dx * dx + dy * dy + dz * dz >= vendor::kShopRangeCm * vendor::kShopRangeCm) close_warehouse(conn, "the player walked away from the clerk");
}

void PlayerSession::on_warehouse_request(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const std::string rpc_name = rpc.call.rpc && rpc.call.rpc->name ? rpc.call.rpc->name : "?";
    const auto request = repl::parse_warehouse_request(rpc.call);
    if (!request) {
        if (wh_unreadable_logged_++ == 0) {
            spdlog::warn("[session] {}: a {} does not read ({} parameter bits): ignored (further ones are not logged)", name(), rpc_name, rpc.call.param_bits);
        }
        return;
    }
    if (rpc_name == "ServerVisitWarehouse") {
        // only the storage clerk's line opens a warehouse; the visit a window of another place sends (the caravan master's) opens nothing here
        spdlog::log(level_for(wh_logged_), "[session] {}: a ServerVisitWarehouse for node {} opens nothing (only the storage clerk's line opens a warehouse)", name(), request->id.record);
        return;
    }
    if (!wh_open_ || request->id.area != repl::kWarehouseAreaNode || request->id.record != wh_window_.node) {
        ++wh_refused_;
        spdlog::log(level_for(wh_refused_logged_), "[session] {}: a {} for node {} is refused: {}", name(), rpc_name, request->id.record,
                    wh_open_ ? "it names another town than the window's" : "no storage window is open");
        return;
    }
    if (rpc_name == "ServerFetchWarehouse") return;   // the window asks for a kind of container to be ready: they are, and the client's requests for their data are answered
    if (!within_budget(wh_budget_, "ServerRequestWarehouseSummary", now) || !room_for(2)) return;
    const warehouse::Book* book = world_ ? world_->warehouses() : nullptr;
    const world::CityNodes* nodes = world_ ? world_->city_nodes() : nullptr;
    if (!book || !nodes) return;
    warehouse::Facts facts;
    facts.node = wh_window_.node;
    facts.level = nodes->level_of(wh_window_.node);
    // Node citizenship: contributed by MrJambix in #19.
    facts.citizen_node = pb_.setup().citizen_node;
    facts.reputation_rank = reputation_rank_at(wh_window_.node);
    const auto summary = book->summary(wh_window_.node, facts, wh_storage_.bought_chunks());
    if (!summary) return;
    const repl::WarehouseSummary s = *summary;
    queue("ClientReceiveWarehouseSummary", [s](bootstrap::PlayerBootstrap& pb) { return pb.warehouse_summary(s); }, conn, /*must_build=*/true);
}

bool PlayerSession::warehouse_payload(Connection& conn, const FIntrepidNetworkGUID& container, Clock::time_point now) {
    for (const WhComponent& w : wh_components_) {
        if (!(w.comp.guid == container)) continue;
        const warehouse::Spec* spec = wh_open_ ? wh_window_.find(w.key) : nullptr;
        if (!spec && w.key.area == warehouse::Area::Items) spec = &w.spec;   // (the base chunk is listed for good: its data goes out with no window open, as the client asks for it at the join)
        if (!spec) {
            spdlog::debug("[session] {}: the data of a warehouse container is asked while its window is closed: not sent", name());
            return true;   // (it is a warehouse container: the bags' lookup has nothing to say about it)
        }
        if (!within_budget(storage_budget_, "ServerRequestStorageData", now) || !room_for(1)) return true;
        repl::StoragePayload data = warehouse::payload_of(*spec, wh_storage_, &item_catalog());
        data.target = container;
        queue("ClientReceiveStoragePayload", [data](bootstrap::PlayerBootstrap& pb) { return pb.container_payload(data); }, conn);
        return true;
    }
    return false;
}

void PlayerSession::refuse_warehouse_request(Connection& conn, const char* what, const std::string& why, Clock::time_point now) {
    ++wh_refused_;
    spdlog::log(level_for(wh_refused_logged_), "[session] {}: {} in the warehouse refused, nothing changed: {}", name(), what, why);
    // the client is told what is where (the bags' payloads, then the open containers'); one that is refused over and over gets that a few times, then silence
    if (!resync_budget_.take(now) || !room_for(3 + wh_window_.specs.size())) return;
    std::vector<bootstrap::StorageKind> kinds = {bootstrap::StorageKind::Backpack};
    for (int i = 0; i < items::kResourceContainers; ++i) {
        if (pb_.setup().resource_bags[static_cast<size_t>(i)].present) kinds.push_back(bootstrap::resource_kind(i));
    }
    for (const bootstrap::StorageKind k : kinds) {
        queue("ClientReceiveStoragePayload", [k](bootstrap::PlayerBootstrap& pb) { return pb.storage_payload(k, Role::Pawn); }, conn);
    }
    for (const warehouse::Spec& s : wh_window_.specs) {
        for (const WhComponent& w : wh_components_) {
            if (!(w.key == s.key)) continue;
            repl::StoragePayload data = warehouse::payload_of(s, wh_storage_, &item_catalog());
            data.target = w.comp.guid;
            queue("ClientReceiveStoragePayload", [data](bootstrap::PlayerBootstrap& pb) { return pb.container_payload(data); }, conn);
        }
    }
}

bool PlayerSession::warehouse_event(Connection& conn, const repl::ItemStorageEvent& event, Clock::time_point now) {
    const auto component_of = [&](const FIntrepidNetworkGUID& object) -> const WhComponent* {
        for (const WhComponent& w : wh_components_) {
            if (w.comp.guid == object) return &w;
        }
        return nullptr;
    };
    const WhComponent* from_wh = component_of(event.move_source.object);
    const WhComponent* to_wh = event.targets.empty() ? nullptr : component_of(event.targets[0].object);
    if (!from_wh && !to_wh) return false;   // the bags' own
    const char* what = "ServerRequestStorageEvent";
    if (bags_commit_pending()) {
        refuse_warehouse_request(conn, what, bags_committing_reason(), now);
        return true;
    }
    if (!wh_open_) {
        refuse_warehouse_request(conn, what, "no storage window is open", now);
        return true;
    }
    if (event.targets.size() != 1 || event.targets[0].slots.empty() || event.move_source.slots.size() != 1) {
        refuse_warehouse_request(conn, what, "a move names one source slot and one target container", now);
        return true;
    }
    // the clerk is still within reach
    const world::WorldActor* clerk = registry_ ? registry_->find(wh_clerk_) : nullptr;
    const GoodPosition at = checker_.good();
    if (!clerk || (clerk->x - at.x) * (clerk->x - at.x) + (clerk->y - at.y) * (clerk->y - at.y) + (clerk->z - at.z) * (clerk->z - at.z) >= vendor::kShopRangeCm * vendor::kShopRangeCm) {
        refuse_warehouse_request(conn, what, "the clerk is not within reach", now);
        return true;
    }
    const bootstrap::SessionGuids& g = pb_.setup().guids;
    const auto bag_of = [&](const FIntrepidNetworkGUID& object) -> std::optional<svc::ItemContainer> {
        if (object == g.backpack) return svc::ItemContainer::Backpack;
        if (object == g.equipment) return svc::ItemContainer::Equipment;
        for (int i = 0; i < items::kResourceContainers; ++i) {
            if (pb_.setup().resource_bags[static_cast<size_t>(i)].present && object == g.resource_storage[static_cast<size_t>(i)]) return items::resource_container(i);
        }
        return std::nullopt;
    };
    warehouse::Request req;
    req.type = static_cast<repl::StorageEventType>(event.type);
    const repl::StorageEventSlot& src = event.move_source.slots[0];
    const repl::StorageEventSlot& dst = event.targets[0].slots[0];
    if (from_wh) {
        req.from.in_warehouse = true;
        req.from.key = from_wh->key;
    } else if (const auto bag = bag_of(event.move_source.object)) {
        req.from.bag = *bag;
    } else {
        refuse_warehouse_request(conn, what, "a source that is none of this character's bags or warehouse containers", now);
        return true;
    }
    if (to_wh) {
        req.to.in_warehouse = true;
        req.to.key = to_wh->key;
    } else if (const auto bag = bag_of(event.targets[0].object)) {
        req.to.bag = *bag;
    } else {
        refuse_warehouse_request(conn, what, "a target that is none of this character's bags or warehouse containers", now);
        return true;
    }
    req.from.slot = src.slot;
    req.to.slot = dst.slot;
    req.count = src.count;
    req.guid = items::guid_hex(src.item_guid);
    req.to_guid = items::guid_hex(dst.item_guid);
    req.to_count = dst.count;
    if (event.targets[0].slots.size() > 1) {
        req.targets.reserve(event.targets[0].slots.size());
        for (const repl::StorageEventSlot& s : event.targets[0].slots) {
            warehouse::Target t;
            t.to = req.to;
            t.to.slot = s.slot;
            t.count = s.count;
            t.to_guid = items::guid_hex(s.item_guid);
            req.targets.push_back(std::move(t));
        }
    }
    if (!(src.item_guid == event.item.guid)) {
        refuse_warehouse_request(conn, what, "the item of the event is not the instance of its source slot", now);
        return true;
    }
    if (!within_budget(item_budget_, what, now) || !room_for(4)) return true;
    const warehouse::Result res = warehouse::transfer(inventory_, wh_storage_, item_catalog(), wh_window_, req);
    if (!res.ok) {
        refuse_warehouse_request(conn, what, res.refusal, now);
        if ((event.move_source.object == g.equipment || event.targets[0].object == g.equipment) && room_for(1)) {
            queue("ClientReceiveStoragePayload", [](bootstrap::PlayerBootstrap& pb) { return pb.storage_payload(bootstrap::StorageKind::Equipment, Role::Pawn); }, conn);
        }
        return true;
    }
    // what the client is told: the Remove from the place the stack left, then the Add where it arrived (a swap: both Removes, then both Adds); the bag's side carries the item toast
    if (res.equipment_changed) apply_gear_stats("a crate moved in the warehouse");
    std::vector<bootstrap::ItemEvent> events;
    events.reserve(res.steps.size());
    items::Outcome eq_outcome;
    eq_outcome.ok = true;
    eq_outcome.equipment_changed = res.equipment_changed;
    size_t eq_marks = 0;
    for (const warehouse::Step& s : res.steps) {
        bootstrap::ItemEvent ev;
        ev.type = s.type;
        ev.slot = s.slot;
        ev.item = items::to_instance(s.item, &item_catalog());
        ev.count = s.count;
        ev.instigated = true;
        if (s.in_warehouse) {
            for (const WhComponent& w : wh_components_) {
                if (w.key == s.key) ev.container = w.comp.guid;
            }
        } else {
            ev.storage = bootstrap::item_storage_of(s.bag);
            if (s.bag == svc::ItemContainer::Equipment) {
                ++eq_marks;
                items::Event ie;
                ie.type = s.type;
                ie.container = s.bag;
                ie.slot = s.slot;
                ie.item = s.item;
                ie.count = s.count;
                ie.instigated = true;
                eq_outcome.events.push_back(std::move(ie));
            }
        }
        events.push_back(std::move(ev));
    }
    for (bootstrap::ItemEvent& ev : events) {
        if (ev.container) continue;
        std::vector<bootstrap::ItemEvent> one{ev};
        add_item_toasts(one, /*removals=*/true);
        ev.callout = one[0].callout;
    }
    inventory_dirty_ = true;
    inventory_changed_ = true;
    ++items_applied_;
    ++wh_moves_;
    queue("ClientReceiveStorageEvent", [events](bootstrap::PlayerBootstrap& pb) { return pb.item_events(events); }, conn, /*must_build=*/true);
    follow_linked_stack(conn, events);
    if (res.equipment_changed) {
        queue_worn_gear(conn, eq_marks);
        note_cargo_crate(eq_outcome);
        sync_cargo(conn, now);
    }
    spdlog::log(level_for(wh_logged_), "[session] {}: a stack moves {} the warehouse ({} event(s))", name(), from_wh && to_wh ? "inside" : from_wh ? "out of" : "into", events.size());
    return true;
}

/// The client calls of the storage clerk's window (the client sends ServerFetchWarehouse on the pawn: the window's "have these containers ready") (session/rpc_table.h).
void PlayerSession::register_warehouse_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerRequestWarehouseSummary", [](PlayerSession& s, const RpcContext& c) { s.on_warehouse_request(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerVisitWarehouse", [](PlayerSession& s, const RpcContext& c) { s.on_warehouse_request(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerPurchaseWarehouseStorageItemChunk", [](PlayerSession& s, const RpcContext& c) { s.on_warehouse_purchase_chunk(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerPurchaseWarehouseStorageMaterialTab", [](PlayerSession& s, const RpcContext& c) { s.on_warehouse_purchase_tab(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerSpecializeWarehouseContainer", [](PlayerSession& s, const RpcContext& c) { s.on_warehouse_specialize_tab(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerCloseWarehouse", [](PlayerSession& s, const RpcContext& c) { s.on_warehouse_close(c.conn); });
    t.add(RpcScope::Pawn, "ServerFetchWarehouse", [](PlayerSession& s, const RpcContext& c) { s.on_warehouse_request(c.conn, c.rpc, c.now); });
}

}}  // namespace aoc::worldd
