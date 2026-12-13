// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_fixture.cpp: compiled fixture, harness, sink, saver and helper definitions for test_worldd_items_session
// ============================================================================
#include "items_session_fixture.h"

std::ostringstream g_log;
int g_pass = 0;
int g_fail = 0;
uint8_t g_counter = 1;

const std::string kCyb = "bbec5c86eb101fe5f38c87f0fa22e7d0";
const std::string kMachine = "DESKTOP-EXAMPLE1-US-0123456789ABCDEF0123456789ABCDEF";
const Clock::time_point t0{seconds(5000)};
const Address kA{0x7F000001u, 50510};
const Address kB{0x7F000001u, 50511};

void counting_random(uint8_t* out, size_t n) {
    for (size_t i = 0; i < n; ++i) out[i] = g_counter++;
}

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

std::vector<svc::InventoryItem> bard_items() {
    const std::pair<int, int64_t> kit[] = {{1, fi::kHelmet}, {2, fi::kChest}, {5, fi::kLegs}, {6, fi::kFeet}, {15, fi::kScepter}, {16, fi::kFocus}, {17, fi::kBook},
                                           {23, fi::kBag}, {26, fi::kPickaxe}, {29, fi::kAxe}, {33, fi::kSickle}, {35, fi::kFishingRod}, {38, fi::kBow}};
    std::vector<svc::InventoryItem> out;
    for (const auto& [slot, record] : kit) out.push_back(make_item(Worn, slot, record, 100 + slot));
    out.push_back(make_item(Bag, 0, fi::kSword2H, 200));
    out.push_back(make_item(Bag, 1, fi::kPotion, 201, 5));
    out.push_back(make_item(Bag, 2, fi::kRingA, 202));
    out.push_back(make_item(Bag, 3, fi::kHeavyChest, 203));
    return out;
}

std::vector<svc::InventoryItem> bard_items_with_scrolls() {
    std::vector<svc::InventoryItem> out = bard_items();
    const int64_t scrolls[] = {gm::kLevel10, gm::kLevel25, gm::kClassTank, gm::kClassBard, gm::kGear01, gm::kConsumables, gm::kOdd, gm::kKeep};
    for (int i = 0; i < 8; ++i) out.push_back(make_item(Bag, 4 + i, scrolls[i], 210 + static_cast<uint32_t>(i)));
    return out;
}

svc::Character cyb_record() {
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
    c.items = bard_items();
    return c;
}

bs::LoginIdentity identity() { return {kMachine, kMachine}; }
double world_time_at(Clock::time_point t) { return std::chrono::duration<double>(t - t0).count(); }

RecordingSink::RecordingSink() = default;
RecordingSink::~RecordingSink() = default;

void RecordingSink::save(const std::string&, const svc::Position& p) { positions.push_back(p); }

void RecordingSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items) {
    inventories.push_back({id, std::move(items), std::move(held_wallet), std::move(held_recipes)});
    held_wallet.clear();
    held_recipes.clear();
}

void RecordingSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet) {
    held_wallet = std::move(wallet);
    save_inventory(id, std::move(items));
}

void RecordingSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                   std::vector<int64_t> recipes) {
    held_recipes = recipes;
    PositionSink::save_inventory(id, std::move(items), std::move(wallet), std::move(jobs), std::move(recipes));
}

void RecordingSink::save_inventory(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob>, std::vector<int64_t> recipes,
                                   std::vector<svc::WarehouseItem>, std::vector<svc::SavedEffect> effects) {
    effects_saved.push_back(std::move(effects));
    held_wallet = std::move(wallet);
    held_recipes = std::move(recipes);
    save_inventory(id, std::move(items));
}

void RecordingSink::save_progress(const std::string& id, svc::Progress p) { progress.emplace_back(id, std::move(p)); }

svc::CommitTradeResult RecordingSink::commit_player_trade_now(const svc::CommitTradeRequest& request) {
    return on_commit ? on_commit(request) : PositionSink::commit_player_trade_now(request);
}

svc::DropWorldCrateResult RecordingSink::drop_world_crate_now(const svc::DropWorldCrateRequest& request) {
    if (on_drop) return on_drop(request);
    return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
}

svc::ListWorldCratesResult RecordingSink::list_world_crates(int64_t) {
    return svc::ListWorldCratesResult{svc::CallStatus::Ok, {}, {}};
}

svc::ExpireWorldCratesResult RecordingSink::expire_world_crates_now(int64_t) {
    return svc::ExpireWorldCratesResult{svc::CallStatus::Ok, {}, {}};
}

svc::CitizenshipSaveResult RecordingSink::save_inventory_and_citizenship_now(const std::string&, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry>, std::vector<svc::ProcessingJob>,
                                                                             std::vector<int64_t>, std::vector<svc::WarehouseItem>, const svc::Citizenship& citizenship) {
    ++citizenship_asked;
    if (citizenship_status != svc::CallStatus::Ok) return svc::CitizenshipSaveResult{citizenship_status, "the test's service says no"};
    citizenship_saves.push_back({std::move(items), citizenship});
    return svc::CitizenshipSaveResult{svc::CallStatus::Ok, {}};
}

svc::QuestSaveResult RecordingSink::save_inventory_and_quests_now(const std::string& id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob>,
                                                                  std::vector<int64_t>, std::vector<svc::WarehouseItem>, const svc::QuestXp* xp, const svc::SavedQuestLog& log,
                                                                  const svc::QuestSaveExtra*) {
    ++quest_asked;
    if (on_quest_save) on_quest_save();
    if (quest_status != svc::CallStatus::Ok) return svc::QuestSaveResult{quest_status, "the test's service says no", false};
    quest_saves.push_back({id, items, std::move(wallet), xp != nullptr, xp ? *xp : svc::QuestXp{}, log});
    save_inventory(id, std::move(items));
    svc::QuestSaveResult r;
    r.status = svc::CallStatus::Ok;
    if (keeps_quest_log) {
        keeps_quest_log(id, log);
        r.log_stored = true;
    }
    return r;
}

const fs::path& items_small_db_path() {
    static const fs::path dir = cf::make_temp_dir("worldd_items_session_");
    static const fs::path db = dir / "content.db";
    static const bool made = cf::make_db(db);
    if (!made) {
        std::printf("  [FAIL] the small content.db cannot be made\n");
        std::exit(2);
    }
    return db;
}

fs::path items_db_path(bool real, const char* real_path) {
    const char* real_db = std::getenv("AOC_CONTENT_DB");
    if (real && real_path && *real_path) return real_path;
    if (real && real_db && *real_db) return real_db;
    return items_small_db_path();
}

Fixture::Fixture(bool real, const char* real_path) {
    const fs::path db = items_db_path(real, real_path);
    shared_world::Entry& entry = shared_world::get(db.string());
    content = entry.db ? &*entry.db : nullptr;
    if (!content || !entry.data) {
        std::printf("  [FAIL] the content.db does not open: %s\n", entry.problem.c_str());
        std::exit(2);
    }
    world = std::make_shared<PlayerWorld>(entry.data, entry.problem, bs::GameStateMode::Tier2, kServerId, guids);
}

Fixture::~Fixture() { world.reset(); }

Harness::Harness(svc::Character record, bool with_sink, bool real_db, const char* real_path, const std::function<void(PlayerWorld&)>& prepare,
                 double world_time_shift, bool settle_now)
    : fx(real_db, real_path) {
    if (with_sink) fx.world->set_position_sink(&sink);
    if (prepare) prepare(*fx.world);
    s = PlayerSession::join(conn, *fx.world, record, identity(), world_time_at(t) + world_time_shift, error);
    if (!s) {
        std::printf("  [FAIL] the session does not join: %s\n", error.c_str());
        std::exit(2);
    }
    pawn_ch = s->channel_of(bs::Role::Pawn);
    pc_ch = s->channel_of(bs::Role::PlayerController);
    mirror.guids = s->bootstrap().setup().guids;
    const repl::Subobject* info = s->bootstrap().pawn().find(mirror.guids.base_character_info);
    const repl::Subobject* owner = s->bootstrap().pawn().find(mirror.guids.owner_info);
    const repl::Subobject* app = s->bootstrap().pawn().find(mirror.guids.appearance);
    mirror.info_class = info ? info->obj.schema : nullptr;
    mirror.owner_class = owner ? owner->obj.schema : nullptr;
    const repl::Subobject* stats = s->bootstrap().pawn().find(mirror.guids.stats);
    mirror.stats_class = stats ? stats->obj.schema : nullptr;
    const repl::Subobject* ability = s->bootstrap().pawn().find(mirror.guids.ability);
    mirror.ability_class = ability ? ability->obj.schema : nullptr;
    {
        const sg::StatBundle* bundle = world_stats::of(*fx.content).bundle;
        mirror.stat_extended = [bundle](int64_t rec) {
            const auto it = bundle->by_guid.find(rec);
            return it != bundle->by_guid.end() && (bundle->stats[it->second].flags & sg::kStatBuckets) != 0;
        };
    }
    mirror.appearance_class = app ? app->obj.schema : nullptr;
    if (settle_now) settle();
}

Harness::~Harness() {
    s.reset();
    if (fx.world) fx.world->set_position_sink(nullptr);
}

void Harness::flush() {
    for (auto& pkt : conn.flush(t)) {
        const auto r = client.receive(pkt);
        ++packets;
        for (const auto& d : r.delivered) {
            got.push_back(d);
            packet_of.push_back(packets);
        }
    }
    for (; mirrored < got.size(); ++mirrored) mirror.absorb(got[mirrored], pc_ch, pawn_ch, got[mirrored].channel);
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
    s->tick(conn, t);
    flush();
    s->take_acks(conn);
    client_sends({});
}

void Harness::settle() {
    for (int quiet = 0, i = 0; quiet < 3 && i < 400; ++i) {
        const size_t before = got.size();
        step();
        quiet = (got.size() == before && s->join_pending() == 0 && s->replies_pending() == 0) ? quiet + 1 : 0;
    }
}

void Harness::request(const BunchWriter& pawn_or_pc, uint32_t channel, bool reliable) {
    client_sends({client.actor(channel, pawn_or_pc, reliable)});
    settle();
}

void Harness::request_both(const BunchWriter& a, const BunchWriter& b) {
    client_sends({client.actor(pawn_ch, a, true), client.actor(pawn_ch, b, true)});
    settle();
}

size_t Harness::chains_since(size_t from) const { return got.size() - from; }

bool mirror_matches(const Harness& h) {
    const auto items = h.s->inventory().items();
    size_t n = 0;
    for (const svc::InventoryItem& it : items) {
        if (it.container == ItemContainer::Quest) continue;
        ++n;
        const auto f = h.mirror.storage.find({static_cast<int>(it.container), it.slot});
        if (f == h.mirror.storage.end() || !(f->second == items::to_instance(it))) return false;
    }
    return n == h.mirror.storage.size();
}

bool gear_matches(const Harness& h) {
    const auto want = items::held_records(h.s->inventory());
    const auto held = h.mirror.held_by_key();
    for (size_t i = 0; i < want.size(); ++i) {
        const auto f = held.find(items::kHeldSlots[i]);
        if (f == held.end() || f->second != want[i]) return false;
    }
    const auto app = items::appearance_ids(h.s->inventory());
    if (app.size() != h.mirror.appearance.size()) return false;
    for (size_t i = 0; i < app.size(); ++i)
        if (!h.mirror.appearance[i] || !(*h.mirror.appearance[i] == app[i])) return false;
    return true;
}

MoveSpec::MoveSpec() = default;
MoveSpec::~MoveSpec() = default;
MoveSpec::MoveSpec(const MoveSpec&) = default;
MoveSpec& MoveSpec::operator=(const MoveSpec&) = default;
MoveSpec::MoveSpec(MoveSpec&&) noexcept = default;
MoveSpec& MoveSpec::operator=(MoveSpec&&) noexcept = default;

MoveSpec potion_move(const Harness& h) {
    MoveSpec m;
    m.from_object = h.s->bootstrap().setup().guids.backpack;
    m.to_object = m.from_object;
    return m;
}

bool refused_cleanly(Harness& h, const items::Inventory& before, const char* what, const BunchWriter& bunch, uint32_t channel) {
    h.step(milliseconds(150));
    const size_t refused = h.s->item_requests_refused(), applied = h.s->item_requests_applied(), events = h.mirror.events.size();
    h.request(bunch, channel);
    const bool ok = bunch.bit_pos() > 0 && h.s->item_requests_refused() == refused + 1 && h.s->item_requests_applied() == applied &&
                    h.mirror.events.size() == events && h.s->inventory() == before && !h.s->inventory_dirty() && !h.s->inventory_changed();
    if (!ok) std::printf("    not refused cleanly: %s\n", what);
    return ok;
}

svc::Character cyb_with_a_full_bag() {
    svc::Character c = cyb_record();
    std::vector<svc::InventoryItem> items;
    for (const auto& it : c.items)
        if (it.container != Bag) items.push_back(it);
    items.push_back(make_item(Bag, 0, fi::kSword2H, 200));
    for (int slot = 1; slot < 70; ++slot) items.push_back(make_item(Bag, slot, fi::kPotion, 300 + slot, 1 + slot % 7));
    c.items = items;
    return c;
}

BunchWriter with_bits(const BunchWriter& src, size_t bits) {
    BunchWriter w;
    if (bits > 0) w.write_bit_range(src.data(), 0, std::min(bits, src.bit_pos()));
    return w;
}

BunchWriter flipped_bits(const BunchWriter& src, const std::vector<size_t>& at) {
    std::vector<uint8_t> bytes(src.data(), src.data() + src.byte_size());
    for (const size_t b : at)
        if (b / 8 < bytes.size()) bytes[b / 8] ^= static_cast<uint8_t>(1u << (b % 8));
    BunchWriter w;
    w.write_bit_range(bytes.data(), 0, src.bit_pos());
    return w;
}

bool inventory_is_sane(const items::Inventory& inv, const std::set<std::string>& known, size_t destroyed, size_t merges) {
    std::string error;
    const auto again = items::Inventory::from_items(inv.items(), error);
    if (!again || !(*again == inv)) return false;
    std::set<std::string> now;
    for (const auto& it : inv.items()) now.insert(it.instance_guid);
    if (inv.size() != now.size() || !std::includes(known.begin(), known.end(), now.begin(), now.end())) return false;
    return known.size() - now.size() <= destroyed + merges;
}

bool same_items(std::vector<svc::InventoryItem> a, std::vector<svc::InventoryItem> b) {
    const auto less = [](const svc::InventoryItem& x, const svc::InventoryItem& y) {
        return std::make_pair(static_cast<int>(x.container), x.slot) < std::make_pair(static_cast<int>(y.container), y.slot);
    };
    std::sort(a.begin(), a.end(), less);
    std::sort(b.begin(), b.end(), less);
    return a == b;
}

FakeCharacters::FakeCharacters() = default;
FakeCharacters::~FakeCharacters() = default;

svc::CharacterResult FakeCharacters::get_character(const std::string&) { return {}; }

svc::CallStatus FakeCharacters::save_progress(const std::string& id, const svc::Progress& p) {
    std::lock_guard<std::mutex> lock(mu);
    progress.emplace_back(id, p);
    cv.notify_all();
    return svc::CallStatus::Ok;
}

size_t FakeCharacters::progress_count() { std::lock_guard<std::mutex> l(mu); return progress.size(); }

svc::CallStatus FakeCharacters::save_position(const std::string& id, const svc::Position& p) {
    std::unique_lock<std::mutex> lock(mu);
    ++position_calls;
    svc::CallStatus status = svc::CallStatus::Ok;
    if (!position_script.empty()) {
        status = position_script.front();
        position_script.pop_front();
    }
    if (status == svc::CallStatus::Ok) positions.emplace_back(id, p);
    cv.notify_all();
    return status;
}

svc::CallStatus FakeCharacters::save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items) {
    return save_inventory(id, items, {});
}

svc::CallStatus FakeCharacters::save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items, const std::vector<svc::WalletEntry>& wallet) {
    std::unique_lock<std::mutex> lock(mu);
    ++inventory_calls;
    ++running;
    cv.notify_all();
    cv.wait_for(lock, max_block, [this] { return !block; });
    --running;
    svc::CallStatus status = svc::CallStatus::Ok;
    if (!inventory_script.empty()) {
        status = inventory_script.front();
        inventory_script.pop_front();
    }
    if (status == svc::CallStatus::Ok) inventories.push_back({id, items, wallet});
    cv.notify_all();
    return status;
}

void FakeCharacters::hold() { std::lock_guard<std::mutex> l(mu); block = true; }
void FakeCharacters::release() {
    { std::lock_guard<std::mutex> l(mu); block = false; }
    cv.notify_all();
}
bool FakeCharacters::in_flight() { std::lock_guard<std::mutex> l(mu); return running > 0; }
size_t FakeCharacters::inventory_count() { std::lock_guard<std::mutex> l(mu); return inventories.size(); }
size_t FakeCharacters::position_count() { std::lock_guard<std::mutex> l(mu); return positions.size(); }
size_t FakeCharacters::inventory_call_count() { std::lock_guard<std::mutex> l(mu); return inventory_calls; }
size_t FakeCharacters::position_call_count() { std::lock_guard<std::mutex> l(mu); return position_calls; }
std::vector<FakeCharacters::Inv> FakeCharacters::saved_inventories() { std::lock_guard<std::mutex> l(mu); return inventories; }

svc::CallStatus FakeCharacters::save_inventory(const std::string& id, const std::vector<svc::InventoryItem>& items, const std::vector<svc::WalletEntry>& wallet, const std::vector<svc::ProcessingJob>& jobs,
                                               const std::vector<int64_t>& recipes, const std::vector<svc::WarehouseItem>& warehouse, const std::vector<svc::SavedEffect>& effects) {
    const svc::CallStatus status = svc::CharacterApi::save_inventory(id, items, wallet, jobs, recipes, warehouse);
    if (status == svc::CallStatus::Ok) {
        std::lock_guard<std::mutex> l(mu);
        effect_rows[id] = effects;
        effect_writes.push_back({id, effects, inventories.size() - 1});
    }
    return status;
}

std::vector<FakeCharacters::EffectWrite> FakeCharacters::effect_writes_copy() { std::lock_guard<std::mutex> l(mu); return effect_writes; }

std::vector<svc::SavedEffect> FakeCharacters::effect_rows_of(const std::string& id) {
    std::lock_guard<std::mutex> l(mu);
    const auto it = effect_rows.find(id);
    return it == effect_rows.end() ? std::vector<svc::SavedEffect>{} : it->second;
}

svc::Position pos_of(double x) { return {x, 0, 0, 0}; }

CharacterSaver::Config quick(milliseconds destructor_wait) {
    CharacterSaver::Config c;
    c.retry_delay = milliseconds(5);
    c.destructor_wait = destructor_wait;
    return c;
}

std::vector<svc::InventoryItem> first_items(size_t n) {
    auto all = bard_items();
    all.resize(std::min(n, all.size()));
    return all;
}

FakeLogins::FakeLogins() = default;
FakeLogins::~FakeLogins() = default;
void FakeLogins::submit(uint64_t id, LoginRequest r) { submitted.emplace_back(id, std::move(r)); }

Rig::Rig(EndpointConfig cfg)
    : ep(std::move(cfg), signer, logins, [this](const Address& a, const std::vector<uint8_t>& p) { sent.emplace_back(a, p); }, counting_random, t0) {}
Rig::~Rig() = default;

std::vector<std::vector<uint8_t>> Rig::take(const Address& a) {
    std::vector<std::vector<uint8_t>> out;
    std::vector<std::pair<Address, std::vector<uint8_t>>> rest;
    for (auto& [to, p] : sent) {
        if (to == a) out.push_back(p);
        else rest.emplace_back(to, p);
    }
    sent.swap(rest);
    return out;
}

Joined::Joined() = default;
Joined::~Joined() = default;
Joined::Joined(Joined&&) noexcept = default;
Joined& Joined::operator=(Joined&&) noexcept = default;

Joined handshake(Rig& rig, const Address& addr, Clock::time_point now) {
    Joined j;
    rig.take(addr);
    const auto initial = capture::bytes(capture::kInitial);
    rig.ep.on_datagram(addr, initial.data(), initial.size(), now);
    auto out = rig.take(addr);
    if (out.size() != 1) return j;
    j.challenge = conn::parse_handshake(out[0].data(), out[0].size());
    conn::HandshakePacket resp = *j.challenge;
    resp.type = conn::HandshakeType::Response;
    resp.sent_count = 2;
    resp.padding.assign(11, 0x5A);
    const auto bytes = conn::build_handshake(resp);
    rig.ep.on_datagram(addr, bytes.data(), bytes.size(), now);
    out = rig.take(addr);
    if (out.size() != 1) return j;
    const auto seqs = conn::initial_sequences(j.challenge->cookie);
    j.client.emplace(conn::outer_header_of(*j.challenge), j.challenge->ext->custom_field(), seqs.server, seqs.client);
    j.session = rig.logins.submitted.empty() ? 0 : rig.logins.submitted.back().first;
    return j;
}

void drain(Rig& rig, Joined& j, const Address& addr) {
    for (const auto& p : rig.take(addr)) {
        const auto r = j.client->receive(p);
        for (const auto& d : r.delivered) j.got.push_back(d);
    }
}

void exchange(Rig& rig, Joined& j, const Address& addr, std::vector<fake::Bunch> bunches, Clock::time_point now) {
    const auto pkt = j.client->packet(std::move(bunches));
    rig.ep.on_datagram(addr, pkt.data(), pkt.size(), now);
    rig.ep.tick(now);
    drain(rig, j, addr);
}

void log_in(Rig& rig, Joined& j, const Address& addr, const svc::Character& rec, Clock::time_point now) {
    exchange(rig, j, addr, {j.client->hello()}, now);
    LoginResult r;
    r.accepted = true;
    r.character = rec;
    rig.ep.post_login_result(j.session, r);
    rig.ep.tick(now + milliseconds(1));
    drain(rig, j, addr);
    exchange(rig, j, addr, {j.client->login(kMachine, kMachine)}, now + milliseconds(2));
}

void join_world(Rig& rig, Joined& j, const Address& addr, const svc::Character& rec, Clock::time_point now) {
    log_in(rig, j, addr, rec, now);
    exchange(rig, j, addr, {j.client->netspeed(200000), j.client->nmt(conn::Nmt::Join)}, now + milliseconds(40));
}

Endpoints::Endpoints(bool real, const char* real_path) : fx(real, real_path) {
    saver = std::make_unique<CharacterSaver>(api, quick());
    fx.world->set_position_sink(saver.get());
    cfg.players = fx.world.get();
    rig = std::make_unique<Rig>(cfg);
}

Endpoints::~Endpoints() {
    rig.reset();
    if (fx.world) fx.world->set_position_sink(nullptr);
    saver.reset();
}

std::vector<FakeCharacters::Inv> Endpoints::saves() {
    saver->flush(seconds(3));
    return api.saved_inventories();
}

void Endpoints::use(Joined& j, const Address& addr, int storage, int slot, const std::string& guid, Clock::time_point now) {
    const PlayerSession* p = rig->ep.player_at(addr);
    const uint32_t ch = p ? p->channel_of(bs::Role::Pawn) : 0;
    exchange(*rig, j, addr, {j.client->actor(ch, item_used(storage, slot, guid), true), j.client->actor(ch, item_activate(storage, slot, guid), true)}, now);
}

bool has_chest_in_bag(const std::vector<svc::InventoryItem>& items, int slot) {
    for (const auto& it : items)
        if (it.item_record_id == fi::kChest && it.container == Bag && it.slot == slot) return true;
    return false;
}

bool has_chest_worn(const std::vector<svc::InventoryItem>& items) {
    for (const auto& it : items)
        if (it.item_record_id == fi::kChest && it.container == Worn && it.slot == 2) return true;
    return false;
}

repl::CodecOptions client_options() {
    repl::CodecOptions o;
    o.inline_objects = true;
    return o;
}

svc::Character record_with(std::vector<svc::InventoryItem> items) {
    svc::Character c = cyb_record();
    c.items = std::move(items);
    return c;
}

std::vector<svc::InventoryItem> bard_all_in_bag() {
    std::vector<svc::InventoryItem> out;
    int slot = 0;
    for (auto it : bard_items()) {
        if (it.container != Worn) continue;
        it.container = Bag;
        it.slot = slot++;
        out.push_back(it);
    }
    return out;
}

std::string describe_gear(const Harness& h) {
    std::string s = "held:";
    for (const auto& [k, r] : h.mirror.held_by_key())
        if (r) s += " " + std::to_string(k);
    s += " | appearance " + std::to_string(h.mirror.appearance.size()) + " | held_key " + std::to_string(h.mirror.held_key) + " updates " + std::to_string(h.mirror.held_updates.size());
    return s;
}

void clog_channel(Harness& h, uint32_t channel, size_t bunches) {
    conn::BunchHeader header;
    header.channel = channel;
    header.reliable = true;
    header.name_index = Connection::kActorChannelName;
    BunchWriter filler;
    filler.write_bits(0xA5, 8);
    for (size_t i = 0; i < bunches; ++i) h.conn.send(header, filler);
}

const char* array_of(uint8_t replication) { return replication == 1 ? kArrays[0] : replication == 5 ? kArrays[1] : kArrays[2]; }
uint32_t bits_of(float f) { return std::bit_cast<uint32_t>(f); }

bool stats_match(const Harness& h, std::string* why, bool unlaid) {
    const sg::CharacterStats* cs = h.s->character_stats();
    if (!cs) return false;
    size_t expected = 0;
    for (const sg::StatValue& v : cs->values()) {
        if (v.float_array() || (v.replication != 1 && v.replication != 5 && v.replication != 7)) continue;
        ++expected;
        const auto arr = h.mirror.stat_items.find(array_of(v.replication));
        bool found = false;
        if (arr != h.mirror.stat_items.end()) {
            for (const auto& [id, item] : arr->second) {
                if (item.record != v.guid) continue;
                found = item.value == bits_of(v.value) && (!v.buckets() || (item.extended && item.base == bits_of(v.base) && item.equipment == bits_of(v.equip)));
                if (!found && why) *why = "stat " + std::to_string(v.guid) + " is " + std::to_string(std::bit_cast<float>(item.value)) + " on the client, " + std::to_string(v.value) + " in the session";
            }
        }
        if (!found && unlaid && !h.s->bootstrap().has_stat_item(v.guid)) {
            --expected;
            continue;
        }
        if (!found) {
            if (why && why->empty()) *why = "stat " + std::to_string(v.guid) + " is missing or different";
            return false;
        }
    }
    size_t have = 0;
    for (const auto& [name, items] : h.mirror.stat_items) have += items.size();
    if (unlaid) return have >= expected;
    if (have != expected && why) *why = std::to_string(have) + " items on the client, " + std::to_string(expected) + " stats in the session";
    return have == expected;
}

size_t changed_total(const Mirror::StatUpdate& u) {
    size_t n = 0;
    for (const auto& [name, set] : u.changed) n += set.size();
    return n;
}

std::map<std::string, std::set<int64_t>> engine_diff(const Harness& h, const std::vector<sg::WornItem>& before, const std::vector<sg::WornItem>& after) {
    const bs::StatContext& ctx = world_stats::of(*h.fx.content);
    sg::CharacterStats cs(*ctx.bundle, *ctx.gear, h.s->character_stats()->class_enum(), h.s->character_stats()->level(), ctx.rounding);
    std::string err;
    std::vector<sg::StatValue> changed;
    std::map<std::string, std::set<int64_t>> out;
    if (!cs.start(before, err) || !cs.update(after, changed, err)) return out;
    for (const sg::StatValue& v : changed) {
        if (!v.float_array() && (v.replication == 1 || v.replication == 5 || v.replication == 7)) out[array_of(v.replication)].insert(v.guid);
    }
    return out;
}

std::vector<sg::WornItem> without_slot(std::vector<sg::WornItem> worn, int slot) {
    worn.erase(std::remove_if(worn.begin(), worn.end(), [&](const sg::WornItem& w) { return w.slot == slot; }), worn.end());
    return worn;
}

std::vector<svc::InventoryItem> bard_wearing_heavy_chest() {
    std::vector<svc::InventoryItem> items = bard_items();
    for (svc::InventoryItem& it : items) {
        if (it.container == Worn && it.slot == 2) it.item_record_id = fi::kHeavyChest;
    }
    return items;
}

int64_t guid_named(const Harness& h, const char* name) {
    const sg::StatBundle& b = *world_stats::of(*h.fx.content).bundle;
    for (size_t i = 0; i < b.stats.size(); ++i) {
        if (b.stat_name(i) == name) return b.stats[i].guid;
    }
    return 0;
}

float client_stat(const Harness& h, int64_t guid) {
    for (const auto& [name, items] : h.mirror.stat_items) {
        for (const auto& [id, item] : items) {
            if (item.record == guid) return std::bit_cast<float>(item.value);
        }
    }
    return std::numeric_limits<float>::quiet_NaN();
}

repl::DesignDataId adventuring_id() { return repl::DesignDataId::named(content::kGuidAdventuring, content::kTypeLevelingTypeDef, "Adventuring"); }

repl::DesignDataId tree_id(int64_t guid) {
    repl::DesignDataId d;
    d.guid = guid;
    d.type_id = content::kTypeSkillTree;
    return d;
}

repl::DesignDataId universal_id() { return tree_id(content::kGuidUniversalTree); }

svc::Character record_with_scrolls() { return record_with(bard_items_with_scrolls()); }

size_t count_calls(const std::vector<std::string>& calls, const char* name) {
    size_t n = 0;
    for (const std::string& c : calls) n += c == name ? 1 : 0;
    return n;
}

const char* professions_db_path() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    if (env && *env) return env;
#ifdef PROFESSIONS_REAL_DB
    if (fs::exists(PROFESSIONS_REAL_DB)) return PROFESSIONS_REAL_DB;
#endif
    return nullptr;
}

repl::DesignDataId leveling_id(int64_t leveling_type) {
    repl::DesignDataId d;
    d.guid = leveling_type;
    d.type_id = content::kTypeLevelingTypeDef;
    return d;
}

svc::Character record_with_artisan_scrolls(const std::vector<int64_t>& scrolls) {
    svc::Character c = cyb_record();
    std::vector<svc::InventoryItem> items;
    for (const auto& it : c.items)
        if (it.container == Worn) items.push_back(it);
    for (size_t i = 0; i < scrolls.size(); ++i) items.push_back(make_item(Bag, 4 + static_cast<int>(i), scrolls[i], 300 + static_cast<uint32_t>(i)));
    c.items = std::move(items);
    return c;
}

std::string profession_name(const professions::Book& book, int64_t leveling_type) {
    for (const professions::Profession& p : book.all())
        if (p.leveling_type == leveling_type) return p.name;
    return "?";
}

const tl::Catalog& catalog_of(const Harness& h) { return *h.fx.world->talents(); }

int64_t tree_guid(const Harness& h, const char* name) {
    const tl::Tree* t = catalog_of(h).tree_named(name);
    return t ? t->guid : 0;
}

int64_t rank_named(const Harness& h, const char* tree, const char* node) {
    if (const tl::Tree* t = catalog_of(h).tree_named(tree)) {
        for (const tl::Node& n : t->nodes) {
            if (n.name == node && !n.ranks.empty()) return n.ranks.front().guid;
        }
    }
    return 0;
}

const tl::Node* node_where(const Harness& h, const char* tree, const std::function<bool(const tl::Node&)>& want) {
    if (const tl::Tree* t = catalog_of(h).tree_named(tree)) {
        for (const tl::Node& n : t->nodes) {
            const bool gated = std::any_of(n.requires_skills.begin(), n.requires_skills.end(), [](int64_t r) { return r != 0; }) || !n.requires_nodes.empty();
            if (!n.auto_granted && !n.ranks.empty() && !gated && n.point_requirement == 0 && n.level_requirement <= 3 && want(n)) return &n;
        }
    }
    return nullptr;
}

const tl::Node* node_named(const Harness& h, const char* tree, const char* node) {
    if (const tl::Tree* t = catalog_of(h).tree_named(tree)) {
        for (const tl::Node& n : t->nodes) {
            if (n.name == node) return &n;
        }
    }
    return nullptr;
}

int64_t menacing_ability_of(const Harness& h, int64_t rank) {
    const auto ref = catalog_of(h).find(tree_guid(h, "Bard"), rank);
    return ref.ok() ? ref.rank->ability : 0;
}

repl::SkillBuild build_of(std::initializer_list<Buy> entries) {
    repl::SkillBuild b;
    for (const Buy& e : entries) {
        repl::SkillRankChange c;
        c.rank.guid = e.rank;
        c.rank.type_id = content::kTypeSkillRank;
        c.tree.guid = e.tree;
        c.tree.type_id = content::kTypeSkillTree;
        c.tree.name = repl::NameValue::plain("Prototype_Assassin_SkillTable");
        c.leveling_type.guid = content::kGuidAdventuring;
        c.leveling_type.type_id = content::kTypeLevelingTypeDef;
        c.purchase = e.purchase;
        b.changes.push_back(c);
    }
    return b;
}

void advance(Harness& h, int ms) {
    for (int i = 0; i < ms / 20; ++i) h.step(milliseconds(20));
}

std::vector<std::string> sequence_since(const Harness& h, size_t from) {
    return std::vector<std::string>(h.mirror.sequence.begin() + static_cast<std::ptrdiff_t>(from), h.mirror.sequence.end());
}

svc::Character bard_at(int level) {
    svc::Character c = record_with_scrolls();
    c.level = level;
    c.skill_ranks.push_back({kBardTree, {kInstrumentFlute}});
    return c;
}

int count_tag(const std::vector<std::string>& seq, const char* tag) {
    return static_cast<int>(std::count(seq.begin(), seq.end(), std::string(tag)));
}

std::vector<int64_t> client_list(const Harness& h, int64_t tree) {
    std::vector<int64_t> out;
    if (const auto ids = h.mirror.tracker.purchased_ranks(tree_id(tree))) {
        for (const repl::DesignDataId& d : *ids) out.push_back(d.guid);
    }
    return out;
}

bool client_bar_is(const Harness& h, const actionbar::Bar& bar) {
    const auto slots = bar.slots();
    if (slots.size() != h.mirror.bar.size()) return false;
    for (const repl::ActionbarSlot& s : slots) {
        const auto it = h.mirror.bar.find({s.bank_index, s.slot_index});
        if (it == h.mirror.bar.end() || !(it->second == s.use)) return false;
    }
    return true;
}

std::vector<repl::ActionbarSlot> sorted_slots(std::vector<repl::ActionbarSlot> slots) {
    std::sort(slots.begin(), slots.end(), [](const repl::ActionbarSlot& a, const repl::ActionbarSlot& b) {
        return a.bank_index != b.bank_index ? a.bank_index < b.bank_index : a.slot_index < b.slot_index;
    });
    return slots;
}

std::vector<repl::ActionbarSlot> distinct_slots(std::vector<repl::ActionbarSlot> slots) {
    slots = sorted_slots(std::move(slots));
    slots.erase(std::unique(slots.begin(), slots.end(), [](const repl::ActionbarSlot& a, const repl::ActionbarSlot& b) {
                    return a.bank_index == b.bank_index && a.slot_index == b.slot_index && a.use == b.use;
                }),
                slots.end());
    return slots;
}

std::vector<svc::InventoryItem> resource_kit() {
    std::vector<svc::InventoryItem> out = bard_items();
    out.push_back(make_item(R0, 0, fr::kOak, 300, 7));
    out.push_back(make_item(R0, 1, fr::kDaffodil, 301, 3));
    out.push_back(make_item(R0, 2, fr::kCoal, 302, 20));
    return out;
}

std::vector<svc::InventoryItem> mining_bag_kit(std::initializer_list<svc::InventoryItem> more) {
    std::vector<svc::InventoryItem> out;
    for (const svc::InventoryItem& it : bard_items()) out.push_back(it.container == Worn && it.slot == 23 ? make_item(Worn, 23, fr::kBagMining, 123) : it);
    out.push_back(make_item(Worn, 24, fi::kBag, 124));
    for (const svc::InventoryItem& m : more) out.push_back(m);
    return out;
}

const Mirror::EffectSeen* effect_of(const Harness& h, int64_t guid) {
    for (const auto& [id, e] : h.mirror.effect_items) {
        if (e.guid == guid) return &e;
    }
    return nullptr;
}
