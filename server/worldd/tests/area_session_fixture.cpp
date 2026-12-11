// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_fixture.cpp: compiled fixture, Harness and wire helpers
//  for test_worldd_area_session
// ============================================================================
#include "area_session_fixture.h"

int g_pass = 0;
int g_fail = 0;

const std::string kCyb = "bbec5c86eb101fe5f38c87f0fa22e7d0";
const std::string kMachine = "DESKTOP-EXAMPLE1-US-0123456789ABCDEF0123456789ABCDEF";
const Clock::time_point t0{seconds(5000)};

RecordingSink::RecordingSink() = default;
RecordingSink::~RecordingSink() = default;

const schema::ClassSchema& class_named(const char* name) {
    const schema::ClassSchema* c = gen::find_class_schema(name);
    if (!c) {
        std::printf("  [FAIL] no schema %s\n", name);
        std::exit(2);
    }
    return *c;
}

std::string guid_n(uint32_t n) {
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", 0xA0000000u + n, 0x1000u + n, 0x2000u + n, n);
    return buf;
}

svc::InventoryItem make_item(ItemContainer c, int slot, int64_t record, uint32_t n, int32_t quantity) {
    svc::InventoryItem it;
    it.container = c;
    it.slot = slot;
    it.item_record_id = record;
    it.instance_guid = guid_n(n);
    it.quantity = quantity;
    it.quality = 1;
    it.durability = 11;
    it.created_at_ms = 1'771'299'474'000ll;
    return it;
}

std::vector<svc::InventoryItem> kit() {
    const std::pair<int, int64_t> worn[] = {{1, fi::kHelmet}, {2, fi::kChest}, {5, fi::kLegs}, {6, fi::kFeet}, {15, fi::kScepter}, {16, fi::kFocus}, {17, fi::kBook},
                                             {23, fi::kBag}, {26, fi::kPickaxe}, {29, fi::kAxe}, {33, fi::kSickle}, {35, fi::kFishingRod}, {38, fi::kBow}};
    std::vector<svc::InventoryItem> out;
    for (const auto& [slot, record] : worn) out.push_back(make_item(Worn, slot, record, 100 + static_cast<uint32_t>(slot)));
    out.push_back(make_item(Bag, 0, fi::kSword2H, 200));
    out.push_back(make_item(Bag, 1, fi::kPotion, 201, 5));
    return out;
}

svc::Character cyb_record(std::vector<svc::InventoryItem> items) {
    svc::Character c;
    c.id = kCyb;
    c.account_id = 3;
    c.name = "cyb";
    c.race_id = 0;
    c.gender_id = 0;
    c.class_id = 2;
    c.archetype_id = 17747;
    c.class_name = "Bard";
    c.appearance_json = cyb::kAppearanceJsonb;
    c.level = 1;
    c.items = std::move(items);
    return c;
}

bs::LoginIdentity identity() { return {kMachine, kMachine}; }
double world_time_at(Clock::time_point t) { return std::chrono::duration<double>(t - t0).count(); }

void RecordingSink::save(const std::string&, const svc::Position&) {}

void RecordingSink::save_inventory(const std::string&, std::vector<svc::InventoryItem> items) {
    if (on_save) on_save();
    inventories.push_back(std::move(items));
}

void RecordingSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> /*wallet*/, std::vector<svc::ProcessingJob> /*jobs*/,
                                   std::vector<int64_t> known) {
    known_recipes = std::move(known);
    save_inventory(id, std::move(items));
}

svc::MarketSaveResult RecordingSink::save_inventory_and_listing_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                                                                    std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> known,
                                                                    std::vector<svc::WarehouseItem> warehouse, const svc::MarketListing& listing) {
    (void)listing;
    (void)wallet;
    (void)jobs;
    (void)known;
    (void)warehouse;
    save_inventory(id, std::move(items));
    return svc::MarketSaveResult{svc::CallStatus::Ok, {}};
}

void RecordingSink::save_progress(const std::string&, svc::Progress p) {
    if (on_save) on_save();
    progress.push_back(std::move(p));
}

svc::CitizenshipSaveResult RecordingSink::save_inventory_and_citizenship_now(const std::string&, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry>,
                                                                             std::vector<svc::ProcessingJob>, std::vector<int64_t>, std::vector<svc::WarehouseItem>,
                                                                             const svc::Citizenship& citizenship) {
    ++citizenship_asked;
    if (citizenship_status != svc::CallStatus::Ok) return svc::CitizenshipSaveResult{citizenship_status, "the test's service says no"};
    citizenship_saves.push_back({std::move(items), citizenship});
    return svc::CitizenshipSaveResult{svc::CallStatus::Ok, {}};
}

svc::QuestSaveResult RecordingSink::save_inventory_and_quests_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob>,
                                                                  std::vector<int64_t>, std::vector<svc::WarehouseItem>, const svc::QuestXp* xp, const svc::SavedQuestLog& log,
                                                                  const svc::QuestSaveExtra* extra) {
    ++quest_asked;
    if (on_quest_save) on_quest_save();
    if (quest_status != svc::CallStatus::Ok) return svc::QuestSaveResult{quest_status, "the test's service says no", false};
    quest_saves.push_back({id, items, xp != nullptr, xp ? *xp : svc::QuestXp{}, log, std::move(wallet), extra ? std::optional<svc::QuestSaveExtra>(*extra) : std::nullopt});
    save_inventory(id, std::move(items));
    svc::QuestSaveResult r;
    r.status = svc::CallStatus::Ok;
    if (keeps_quest_log) {
        keeps_quest_log(id, log);
        r.log_stored = true;
    }
    return r;
}

Fixture::Fixture(const content_fixture::DbOptions& options) {
    dir = cf::make_temp_dir("worldd_area_session_");
    const fs::path db = dir / "content.db";
    if (!cf::make_db(db, options)) std::exit(2);
    if (on_made) on_made(db);
    std::string error;
    content = content::ContentDb::open(db.string(), error);
    if (!content) {
        std::printf("  [FAIL] the content.db does not open: %s\n", error.c_str());
        std::exit(2);
    }
    world = std::make_unique<PlayerWorld>(&*content, "", bs::GameStateMode::Tier2, kServerId, guids);
    if (on_world) on_world(*world);
    captured = spawns::CapturedData::load(error);
    if (!captured) {
        std::printf("  [FAIL] the captured spawns do not load: %s\n", error.c_str());
        std::exit(2);
    }
}

Fixture::~Fixture() {
    world.reset();
    content.reset();
    std::error_code ec;
    fs::remove_all(dir, ec);
}

spawns::Minter Fixture::minter() { return [this] { return guids.next(); }; }

const spawns::OpenTemplate* Fixture::npc_template(const char* leaf) const {
    for (const spawns::OpenTemplate& t : captured->opens()) {
        if (t.category != "npc" || captured->template_for(t.archetype_path) != &t) continue;
        if (leaf && t.archetype_path.find(leaf) == std::string::npos) continue;
        if (!leaf && t.find("UInteractableComponent") > 0) continue;
        return &t;
    }
    return nullptr;
}

const spawns::OpenTemplate* Fixture::gatherable_template() const {
    for (const spawns::OpenTemplate& t : captured->opens()) {
        if (t.category == "gatherable") return &t;
    }
    return nullptr;
}

uint64_t Fixture::add(const spawns::OpenTemplate& t, double x, double y, bool gm_vendor, int64_t vendor_def, const char* name, int64_t dialogue_root) {
    spawns::InstanceParams p;
    p.x = x;
    p.y = y;
    p.z = bootstrap::kDefaultSpawn.z;
    p.server_id = kServerId;
    p.keep_captured_position = t.category == "gatherable";
    if (name) p.name = name;
    p.seed = guids.next().ObjectId;
    std::string error;
    auto w = spawns::instantiate(t, minter(), p, error);
    if (!w) {
        std::printf("  [FAIL] instantiate: %s\n", error.c_str());
        std::exit(2);
    }
    if (t.category == "gatherable") {
        w->x = x;
        w->y = y;
    }
    w->npc.is_gm_vendor = gm_vendor;
    w->npc.vendor_guid = vendor_def;
    w->npc.dialogue_root = dialogue_root;
    if (gm_vendor || dialogue_root != 0) world::allow_inputs(w->actor);
    if (name) w->npc.name = name;
    const uint64_t id = w->id;
    if (!world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses an actor\n");
        std::exit(2);
    }
    return id;
}

Harness::Harness(svc::Character r, const content_fixture::DbOptions& options)
    : fx(options),
      conn(ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0),
      client(conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870),
      record(std::move(r)) {
    fx.world->set_position_sink(&sink);
}

Harness::~Harness() {
    s.reset();
    if (fx.world) fx.world->set_position_sink(nullptr);
}

void Harness::start() {
    s = PlayerSession::join(conn, *fx.world, record, identity(), world_time_at(t), error);
    if (!s) {
        std::printf("  [FAIL] the session does not join: %s\n", error.c_str());
        std::exit(2);
    }
    pawn_ch = s->channel_of(bs::Role::Pawn);
    pc_ch = s->channel_of(bs::Role::PlayerController);
}

void Harness::flush() {
    for (auto& pkt : conn.flush(t)) {
        bytes += pkt.size();
        const auto r = client.receive(pkt);
        ++packets;
        for (const auto& d : r.delivered) got.push_back(d);
    }
}

void Harness::client_sends(std::vector<fake::Bunch> bunches) {
    for (const auto& pkt : client.packets(std::move(bunches))) {
        const std::vector<InBunch> in = conn.receive(pkt, t);
        s->take_acks(conn);
        for (const InBunch& b : in) s->on_bunch(conn, b, t);
        s->end_of_datagram(conn);
    }
}

void Harness::step(milliseconds d) {
    t += d;
    if (before_tick) before_tick(t);
    const auto a = std::chrono::steady_clock::now();
    s->tick(conn, t);
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count();
    tick_us_total += us;
    tick_us_max = std::max(tick_us_max, us);
    ++ticks;
    flush();
    s->take_acks(conn);
    client_sends({});
}

void Harness::run(milliseconds total) {
    for (milliseconds done{0}; done < total; done += milliseconds(20)) step();
}

void Harness::settle() {
    for (int quiet = 0, i = 0; quiet < 5 && i < 600; ++i) {
        if (s->mail_pending() > 0 || s->market_pending() > 0 || s->friend_lookups_pending() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        const size_t before = got.size();
        step();
        quiet = (got.size() == before && s->join_pending() == 0 && s->replies_pending() == 0 && s->mail_pending() == 0 && s->market_pending() == 0 && s->friend_lookups_pending() == 0)
                    ? quiet + 1
                    : 0;
    }
}

void Harness::client_request(const BunchWriter& rpc, uint32_t channel) {
    client_sends({client.actor(channel, rpc, true)});
    settle();
}

void Harness::play() {
    settle();
    request_phase_in();
}

void Harness::request_phase_in() { client_request(actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), pawn_ch); }

BunchWriter actor_rpc(const schema::ClassSchema& cls, const char* name, const repl::RpcParams& params) {
    BunchWriter out;
    const schema::RpcSchema* rpc = cls.rpc(name);
    if (!rpc) return out;
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(cls, *rpc, params, field, {}, &failed) == 0 && !params.values.empty()) {
        std::printf("  [FAIL] %s does not write\n", name);
        return out;
    }
    if (failed) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

BunchWriter interact(uint64_t component_object_id, uint32_t server_id, uint32_t randomizer) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerInteractWithInteractableComponent");
    repl::InteractRequest r;
    r.interactable.ObjectId = component_object_id;
    r.interactable.ServerId = server_id;
    r.interactable.Randomizer = randomizer;
    r.counter = 1;
    const auto params = repl::interact_params(*rpc, r);
    return params ? actor_rpc(pawn, "ServerInteractWithInteractableComponent", *params) : BunchWriter();
}

BunchWriter purchase(const repl::VendorPurchaseCart& cart) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerHandleVendorPurchase");
    const auto params = repl::vendor_purchase_params(*rpc, cart);
    return params ? actor_rpc(pc, "ServerHandleVendorPurchase", *params) : BunchWriter();
}

BunchWriter node_tax_request(int64_t node) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerGetNodeTaxTable");
    const auto params = repl::node_tax_request_params(*rpc, node);
    return params ? actor_rpc(pc, "ServerGetNodeTaxTable", *params) : BunchWriter();
}

int64_t node_of(const repl::Actor& actor) {
    for (const repl::Subobject& s : actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UAoCNodePlotComponent") continue;
        const repl::Value* v = s.obj.state.get(*s.obj.schema, "NodeRecordGuid");
        const auto* g = v ? v->get_if<int64_t>() : nullptr;
        return g ? *g : 0;
    }
    return 0;
}

std::optional<repl::RpcCall> captured_call(size_t server_index) {
    const cap::Call& c = cap::kServer[server_index];
    std::vector<uint8_t> bytes;
    for (const char* h = c.hex; h[0] && h[1]; h += 2) bytes.push_back(static_cast<uint8_t>(std::stoi(std::string(h, 2), nullptr, 16)));
    const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc(c.rpc);
    if (!rpc) return std::nullopt;
    size_t pos = 0;
    auto params = repl::read_rpc_params(*rpc, bytes.data(), c.bits, pos, {});
    if (!params) return std::nullopt;
    repl::RpcCall call;
    call.rpc = rpc;
    call.params = std::move(*params);
    call.decoded = true;
    call.param_bits = c.bits;
    return call;
}

std::vector<repl::RpcCall> pc_calls_since(const Harness& h, size_t from) {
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

size_t count_calls(const std::vector<repl::RpcCall>& calls, const char* name) {
    return static_cast<size_t>(std::count_if(calls.begin(), calls.end(), [&](const repl::RpcCall& c) { return c.rpc && std::string(c.rpc->name) == name; }));
}

ActorChannels actor_channels(const Harness& h, size_t from) {
    ActorChannels a;
    for (size_t i = from; i < h.got.size(); ++i) {
        const fake::Delivered& d = h.got[i];
        if (d.channel == h.pc_ch || d.channel == h.pawn_ch || d.channel == h.s->channel_of(bs::Role::GameState) || d.channel == h.s->channel_of(bs::Role::PlayerState)) continue;
        if (d.open) {
            a.opened.insert(d.channel);
            ++a.open_chains;
        } else if (d.close) {
            a.closed.insert(d.channel);
            ++a.close_chains;
        } else {
            ++a.update_chains;
        }
    }
    return a;
}

size_t bag_items(const Harness& h) { return h.s->inventory().count(Bag); }

BunchWriter dialogue_choice(const repl::DialogueResponse& response) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
    const auto params = repl::dialogue_response_params(*rpc, response);
    return params ? actor_rpc(pc, "ServerSelectDialogueChoice", *params) : BunchWriter();
}
