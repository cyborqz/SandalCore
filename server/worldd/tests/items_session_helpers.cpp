// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_helpers.cpp: compiled crafting, vendor, and outpost helpers for registered items-session TUs
// ============================================================================
#include "items_session_reg1_helpers.h"

namespace {
struct WsNodes {
    std::unique_ptr<world::CityNodes> nodes;
    std::unique_ptr<world::NodeWire>  wire;
};
}  // namespace

const char* ws_real_db() { return professions_db_path(); }

svc::Character ws_character(int tier, std::vector<int64_t> taught, std::vector<svc::InventoryItem> items, const char* name, int64_t copper) {
    svc::Character c;
    c.id = std::string(name) == "cyb" ? kCyb : "bbec5c86eb101fe5f38c87f0fa22e7d1";
    c.account_id = 3;
    c.name = name;
    c.race_id = 0;
    c.gender_id = 0;
    c.class_id = 2;
    c.archetype_id = 17747;
    c.class_name = "Bard";
    c.appearance_json = cyb::kAppearanceJsonb;
    c.level = 1;
    c.items = std::move(items);
    c.wallet.push_back({items::kCopperCurrency, copper});
    if (tier > 0) c.professions.push_back({wss::kSmith, tier, 10, 40000});
    c.known_recipes = std::move(taught);
    return c;
}

void ws_apply_nodes(Harness& h) {
    static WsNodes kept;
    if (!kept.nodes) {
        std::string error;
        const char* path = ws_real_db();
        if (!path) return;
        kept.nodes = world::CityNodes::load(path, error);
        if (!kept.nodes) {
            std::printf("  [FAIL] the city nodes do not load: %s\n", error.c_str());
            ++g_fail;
            return;
        }
        if (const world::CityNodeInfo* halcyon = kept.nodes->by_name("Halcyon")) kept.nodes->apply_snapshot({{halcyon->guid, 3, 0, 0}});
        kept.wire = world::NodeWire::load(path, *kept.nodes, error);
        if (!kept.wire) {
            std::printf("  [FAIL] the node wire does not load: %s\n", error.c_str());
            ++g_fail;
            return;
        }
    }
    h.fx.world->set_city_nodes(kept.nodes.get());
    h.fx.world->set_node_wire(kept.wire.get());
    h.fx.world->load_crafting_data();
}

repl::CraftResource wss_resource(int64_t record, int count, int rarity) {
    repl::CraftResource r;
    r.record = record;
    r.rarities.push_back({static_cast<uint8_t>(rarity), count, false});
    return r;
}

WsStation ws_add_station(Harness& h, int64_t def, const char* name, const char* tax_tag, double dx, double dy) {
    WsStation out;
    ws_apply_nodes(h);
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    if (!captured) {
        std::printf("  [FAIL] the captured data does not load: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    const spawns::OpenTemplate* t = nullptr;
    for (const spawns::OpenTemplate& o : captured->opens()) {
        if (o.category != "station") continue;
        if (!t) t = &o;
        if (o.archetype_path.find("Weaponsmithing_T2") != std::string::npos) {
            t = &o;
            break;
        }
    }
    if (!t) {
        std::printf("  [FAIL] no captured station template\n");
        ++g_fail;
        return out;
    }
    spawns::InstanceParams p;
    p.x = bootstrap::kDefaultSpawn.x + dx;
    p.y = bootstrap::kDefaultSpawn.y + dy;
    p.z = bootstrap::kDefaultSpawn.z;
    p.server_id = kServerId;
    p.seed = 0x5150u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] the station does not instantiate: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    w->station.def = def;
    w->station.name = name;
    w->station.tax_tag = tax_tag;
    w->station.node = wss::kHalcyon;
    w->station.processing = false;
    out.component = w->npc.interact_component;
    out.guid = w->actor.guid;
    out.id = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses the station\n");
        ++g_fail;
        return out;
    }
    return out;
}

void ws_phase_in(Harness& h) {
    h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
    h.settle();
}

BunchWriter ws_interact(uint64_t component) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerInteractWithInteractableComponent");
    repl::InteractRequest r;
    r.interactable.ObjectId = component;
    r.interactable.ServerId = kServerId;
    r.interactable.Randomizer = kRandomizer;
    r.counter = 1;
    const auto params = rpc ? repl::interact_params(*rpc, r) : std::nullopt;
    return params ? actor_rpc(pawn, "ServerInteractWithInteractableComponent", *params) : BunchWriter();
}

BunchWriter ws_start_craft(const WsStation& station, int64_t recipe, std::vector<repl::CraftResource> general) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerStartCraft");
    repl::StartCraft s;
    s.station = station.guid;
    s.transaction = {7, 8, 9, 10};
    s.recipe = recipe;
    s.quantity = 1;
    s.general = std::move(general);
    const auto params = rpc ? repl::start_craft_params(*rpc, s) : std::nullopt;
    return params ? actor_rpc(pc, "ServerStartCraft", *params) : BunchWriter();
}

std::optional<svc::InventoryItem> ws_held(const PlayerSession& s, int64_t record) {
    for (const svc::InventoryItem& it : s.inventory().items()) {
        if (it.item_record_id == record) return it;
    }
    return std::nullopt;
}

void ws_run(Harness& h, int ms) {
    for (int done = 0; done < ms; done += 20) h.step();
}

void ws_peer_phase_in(WsPeer& p) {
    p.client_sends({p.client.actor(p.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
    p.settle();
}

std::vector<repl::ItemStorageEvent> ws_storage_events_since(const Harness& h, size_t from) {
    std::vector<repl::ItemStorageEvent> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            size_t p = b.payload_pos;
            const auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (!calls) continue;
            for (const repl::RpcCall& c : *calls) {
                if (!c.decoded || std::string(c.rpc->name) != "ClientReceiveStorageEvent") continue;
                const auto ev = repl::parse_storage_event(c);
                if (ev) out.push_back(*ev);
            }
        }
    }
    return out;
}

svc::Character tls_character(int tier, std::vector<int64_t> taught, std::vector<svc::InventoryItem> items, const char* name, int64_t copper, int level) {
    svc::Character c;
    c.id = std::string(name) == "cyb" ? kCyb : "bbec5c86eb101fe5f38c87f0fa22e7d1";
    c.account_id = 3;
    c.name = name;
    c.race_id = 0;
    c.gender_id = 0;
    c.class_id = 2;
    c.archetype_id = 17747;
    c.class_name = "Bard";
    c.appearance_json = cyb::kAppearanceJsonb;
    c.level = level;
    c.items = std::move(items);
    bool has_bag = false;
    for (const svc::InventoryItem& it : c.items) has_bag = has_bag || (it.container == svc::ItemContainer::Equipment && it.slot == 23);
    if (!has_bag) c.items.push_back(make_item(Worn, 23, tls::kSanctusBag, 99100));
    c.wallet.push_back({items::kCopperCurrency, copper});
    c.professions.push_back({tls::kTailoring, tier, level, 400LL * level * level});
    c.known_recipes = std::move(taught);
    return c;
}

void tls_apply_shops(Harness& h) {
    if (!h.fx.content) return;
    std::string error;
    if (auto data = h.fx.content->vendor_data(error)) h.fx.world->set_town_shops(vendor::TownShops(std::move(*data)));
}

TlsVendor tls_add_vendor(Harness& h, int64_t asset, const char* name, double dx, double dy) {
    TlsVendor out;
    ws_apply_nodes(h);
    tls_apply_shops(h);
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    if (!captured) {
        std::printf("  [FAIL] the captured data does not load: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    const spawns::OpenTemplate* t = captured->template_for(spawns::kGmVendorArchetype);
    if (!t) {
        std::printf("  [FAIL] the captured data has no vendor template\n");
        ++g_fail;
        return out;
    }
    spawns::InstanceParams p;
    p.x = bootstrap::kDefaultSpawn.x + dx;
    p.y = bootstrap::kDefaultSpawn.y + dy;
    p.z = bootstrap::kDefaultSpawn.z;
    p.server_id = kServerId;
    p.seed = 0x5150u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] the vendor does not instantiate: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    w->npc.asset_guid = asset;
    w->npc.instance_guid = 0;
    w->npc.is_gm_vendor = false;
    w->npc.vendor_guid = 0;
    w->npc.dialogue_root = 0;
    w->npc.interact_def = 0;
    w->npc.name = name;
    out.component = w->npc.interact_component;
    out.guid = w->actor.guid;
    out.id = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses the vendor\n");
        ++g_fail;
        return out;
    }
    return out;
}

BunchWriter tls_purchase(const repl::VendorPurchaseCart& cart) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerHandleVendorPurchase");
    const auto params = rpc ? repl::vendor_purchase_params(*rpc, cart) : std::nullopt;
    return params ? actor_rpc(pc, "ServerHandleVendorPurchase", *params) : BunchWriter();
}

repl::VendorPurchaseCart tls_cart(int64_t shop, std::vector<std::pair<int64_t, int32_t>> items) {
    repl::VendorPurchaseCart c;
    c.vendor = shop;
    for (const auto& [record, qty] : items) c.items.push_back({record, qty, std::nullopt, std::nullopt});
    return c;
}

std::optional<svc::InventoryItem> tls_in_bag(const PlayerSession& s, int64_t record) {
    for (const svc::InventoryItem& it : s.inventory().items()) {
        if (it.item_record_id == record && it.container == svc::ItemContainer::Backpack) return it;
    }
    return std::nullopt;
}

std::optional<svc::InventoryItem> tls_held(const PlayerSession& s, int64_t record) {
    for (const svc::InventoryItem& it : s.inventory().items()) {
        if (it.item_record_id == record) return it;
    }
    return std::nullopt;
}

int64_t tls_total(const PlayerSession& s, int64_t record) {
    int64_t n = 0;
    for (const svc::InventoryItem& it : s.inventory().items()) n += it.item_record_id == record ? it.quantity : 0;
    return n;
}

svc::InventoryItem tls_stack(int slot, int64_t record, int quantity) {
    static uint32_t n = 0;
    svc::InventoryItem it = make_item(Bag, slot, record, ++n + 0x9000);
    it.quantity = quantity;
    it.quality = 1;
    it.durability = 10;
    return it;
}

svc::InventoryItem tls_resource(int slot, int64_t record, int quantity) {
    static uint32_t n = 0;
    return make_item(R0, slot, record, ++n + 0x9800, quantity);
}

WsStation tls_station(Harness& h, int64_t def, const char* name) {
    return ws_add_station(h, def, name, tls::kTax, 300, 0);
}

std::optional<int64_t> tlr_number(const repl::Value* v, int64_t fallback) {
    if (!v) return fallback;
    if (const int64_t* i = v->get_if<int64_t>()) return *i;
    if (const uint64_t* u = v->get_if<uint64_t>()) return static_cast<int64_t>(*u);
    return std::nullopt;
}

std::optional<repl::UnavailableList> tlr_unavailable_of(const repl::RpcCall& c) {
    const schema::RpcSchema& rpc = *c.rpc;
    repl::UnavailableList out;
    const repl::Value* v = repl::rpcf::value_of(rpc, c.params, "VendorInventoryUnavailableList");
    if (!v) return out;
    const repl::ArrayValue* tabs = repl::rpcf::as<repl::ArrayValue>(v);
    const schema::RepCommand* list = repl::rpc_command(rpc, "VendorInventoryUnavailableList");
    if (!tabs || !list) return std::nullopt;
    const auto tab_elems = repl::rpcf::elements_of(rpc, *list);
    const uint16_t h_listings = repl::rpcf::local(tab_elems, "VendorInventoryUnavailableList.UnavailableListings");
    const uint16_t h_index = repl::rpcf::local(tab_elems, "VendorInventoryUnavailableList.UnavailableInventory.Index");
    const uint16_t h_failures = repl::rpcf::local(tab_elems, "VendorInventoryUnavailableList.UnavailableInventory.PredicateFailures");
    const uint16_t h_hidden = repl::rpcf::local(tab_elems, "VendorInventoryUnavailableList.UnavailableInventory.bHidden");
    if (!h_listings || !h_index || !h_failures || !h_hidden) return std::nullopt;
    const auto listing_elems = repl::rpcf::elements_of(rpc, tab_elems[h_listings - 1]);
    const uint16_t l_index = repl::rpcf::local(listing_elems, "UnavailableListings.Index");
    const uint16_t l_failures = repl::rpcf::local(listing_elems, "UnavailableListings.PredicateFailures");
    const uint16_t l_hidden = repl::rpcf::local(listing_elems, "UnavailableListings.bHidden");
    if (!l_index || !l_failures || !l_hidden) return std::nullopt;
    const auto bytes_of = [](const repl::Value* b) {
        std::vector<uint8_t> bytes;
        if (const repl::ArrayValue* a = repl::rpcf::as<repl::ArrayValue>(b)) {
            for (const repl::ElementState& e : a->elements) {
                const auto n = tlr_number(repl::rpcf::element_value(e, 1), 0);
                bytes.push_back(static_cast<uint8_t>(n.value_or(0)));
            }
        }
        return bytes;
    };
    for (const repl::ElementState& tab : tabs->elements) {
        repl::UnavailableTab t;
        const auto index = tlr_number(repl::rpcf::element_value(tab, h_index), 0);
        const auto hidden = repl::rpcf::bool_or(repl::rpcf::element_value(tab, h_hidden), false);
        if (!index || !hidden) return std::nullopt;
        t.inventory.index = static_cast<int32_t>(*index);
        t.inventory.hidden = *hidden;
        t.inventory.failures = bytes_of(repl::rpcf::element_value(tab, h_failures));
        if (const repl::ArrayValue* listings = repl::rpcf::as<repl::ArrayValue>(repl::rpcf::element_value(tab, h_listings))) {
            for (const repl::ElementState& l : listings->elements) {
                repl::UnavailableEntry e;
                const auto li = tlr_number(repl::rpcf::element_value(l, l_index), 0);
                const auto lh = repl::rpcf::bool_or(repl::rpcf::element_value(l, l_hidden), false);
                if (!li || !lh) return std::nullopt;
                e.index = static_cast<int32_t>(*li);
                e.hidden = *lh;
                e.failures = bytes_of(repl::rpcf::element_value(l, l_failures));
                t.listings.push_back(std::move(e));
            }
        }
        out.push_back(std::move(t));
    }
    return out;
}

std::vector<std::optional<repl::UnavailableList>> tlr_open_lists(const std::vector<fake::Delivered>& got, size_t from, uint32_t channel) {
    std::vector<std::optional<repl::UnavailableList>> out;
    for (size_t i = from; i < got.size(); ++i) {
        if (got[i].channel != channel) continue;
        const auto blocks = repl::read_content_blocks(got[i].content.data(), got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            size_t p = b.payload_pos;
            const auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (!calls) continue;
            for (const repl::RpcCall& c : *calls) {
                if (c.decoded && std::string(c.rpc->name) == "ClientOpenVendor") out.push_back(tlr_unavailable_of(c));
            }
        }
    }
    return out;
}

std::vector<int> tlr_hidden_listings(const std::optional<repl::UnavailableList>& list) {
    std::vector<int> out;
    if (!list || list->size() != 1 || (*list)[0].inventory.hidden || !(*list)[0].inventory.failures.empty()) return out;
    for (const repl::UnavailableEntry& e : (*list)[0].listings) {
        if (!e.hidden || !e.failures.empty()) return {};
        out.push_back(e.index);
    }
    return out;
}

BunchWriter select_reward(int32_t index) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectReward");
    repl::RpcParams p;
    if (!rpc || !repl::set_rpc_param(*rpc, p, "Index", repl::Value::i64(index))) return BunchWriter();
    return actor_rpc(pc, "ServerSelectReward", p);
}

BunchWriter end_ability(const bs::PlayerSetup& setup, int64_t server_instance) {
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    const schema::RpcSchema* rpc = cls.rpc("ServerEndAbility");
    repl::RpcParams p;
    BunchWriter out;
    const bool ok = rpc && repl::set_rpc_param(*rpc, p, "ServerInstanceId", repl::Value::i64(server_instance));
    if (!ok) return out;
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(cls, *rpc, p, field, client_options(), &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = setup.guids.ability;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

BunchWriter rso_tax_request(int64_t node) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerGetNodeTaxTable");
    const auto params = rpc ? repl::node_tax_request_params(*rpc, node) : std::nullopt;
    return params ? actor_rpc(pc, "ServerGetNodeTaxTable", *params) : BunchWriter();
}

std::vector<repl::RpcCall> rso_calls_since(const Harness& h, size_t from) {
    std::vector<repl::RpcCall> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t p = b.payload_pos;
            auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (calls) {
                for (auto& c : *calls) out.push_back(std::move(c));
            }
        }
    }
    return out;
}

size_t rso_count(const std::vector<repl::RpcCall>& calls, const char* name) {
    return static_cast<size_t>(std::count_if(calls.begin(), calls.end(), [&](const repl::RpcCall& c) { return c.rpc && std::string(c.rpc->name) == name; }));
}

bool rso_opens(const std::vector<repl::RpcCall>& calls, int64_t shop, const emit::FIntrepidNetworkGUID& guid) {
    for (const repl::RpcCall& c : calls) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientOpenVendor") continue;
        const auto o = repl::parse_open_vendor(c);
        if (o && o->merch_set == shop && o->vendor == guid) return true;
    }
    return false;
}

RsoState rso_state(const Harness& h) { return {h.s->vendor_purchases(), h.s->vendor_refused(), h.s->inventory().items().size(), h.s->wallet().copper()}; }

bool rso_open_window(Harness& h, const TlsVendor& v, int64_t shop) {
    h.request(ws_interact(v.component), h.pawn_ch);
    return h.s->vendor_def() == shop;
}
