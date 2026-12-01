// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_node_helpers.cpp: compiled node-state, nact::Rig and
//  coupled-action helpers for split node area-session TUs
// ============================================================================
#include "area_session_node_coupled_helpers.h"

namespace nsw {

world::NodeStateWriter::Config quick() {
    world::NodeStateWriter::Config c;
    c.retry_first = std::chrono::milliseconds(5);
    c.retry_max = std::chrono::milliseconds(20);
    c.load_every = std::chrono::milliseconds(5);
    c.flush_pause = std::chrono::milliseconds(5);
    return c;
}

}  // namespace nsw

namespace nact {

int64_t wall() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

void Gate::hold() {
    std::unique_lock<std::mutex> lock(mu);
    if (!on) return;
    ++entered;
    cv.notify_all();
    cv.wait(lock, [&] { return !on; });
}

void Gate::install(FakeNodeStore& store) {
    store.before_save = [this](int64_t) { hold(); };
    store.before_coupled = [this] { hold(); };
}

void Gate::close() {
    std::lock_guard<std::mutex> lock(mu);
    on = true;
    entered = 0;
}

void Gate::open() {
    {
        std::lock_guard<std::mutex> lock(mu);
        on = false;
    }
    cv.notify_all();
}

bool Gate::wait_entered(int milliseconds_limit) {
    std::unique_lock<std::mutex> lock(mu);
    return cv.wait_for(lock, std::chrono::milliseconds(milliseconds_limit), [&] { return entered > 0; });
}

bool pump(CitizenHarness& h, const std::function<bool()>& done, int limit_ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        h.fx.world->poll_node_state();
        h.step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

world::NodeStateWriter::Config config(std::chrono::milliseconds breaker_open) {
    world::NodeStateWriter::Config c = nsw::quick();
    c.breaker_open = breaker_open;
    return c;
}

Rig::Rig(const Prep& prep, const world::NodeStateWriter::Config& cfg, bool citizen, const std::function<void(svc::Character&)>& tweak, PositionSink* sink,
         const std::function<void(CitizenHarness&)>& before_start)
    : h(tweak, sink, before_start) {
    h.play();
    h.run(milliseconds(300));
    spdlog::set_level(std::getenv("AOC_TEST_CITIZEN_LOG") ? spdlog::level::info : spdlog::level::off);
    now = wall();
    me = world::ElectionPerson{h.record.account_id, kCyb, "cyb", 1000};
    world::Elections seed{world::ElectionRules{}};
    if (citizen) seed.set_citizen(kTestCitizenNode, me);
    prep(seed, me, now);
    svc::NodeState s = world::to_node_state(kTestCitizenNode, *seed.node(kTestCitizenNode), 1);
    store.citizens[kTestCitizenNode] = s.citizens;
    s.citizens.clear();
    store.put(s);
    gate.install(store);
    h.fx.world->set_node_state_api(&store, cfg);
    h.fx.world->set_elections(world::ElectionRules{}, "");
    loop_calls = store.calls_on(std::this_thread::get_id());
    el = h.fx.world->elections();
    if (citizen) {
        h.s->set_citizenship_for_test(svc::Citizenship{kTestCitizenNode, kCyb, now, now + 14LL * 86400000, 0});
        h.s->run_citizenship_for_test(h.conn);
    }
    settle();
}

Rig::~Rig() = default;

void Rig::settle() { h.fx.world->flush_node_state(std::chrono::seconds(3)); }
svc::NodeState Rig::stored() { return store.snapshot().at(kTestCitizenNode); }

FakeNodeStore::SaveCall Rig::last_save() {
    std::lock_guard<std::mutex> lock(store.mu());
    return store.save_log.back();
}

size_t Rig::store_calls() {
    std::lock_guard<std::mutex> lock(store.mu());
    return static_cast<size_t>(store.saves + store.treasuries + store.loads + store.imports + store.versions_asked);
}

size_t Rig::calls_here() { return store.calls_on(std::this_thread::get_id()); }
bool Rig::in_flight() const { return h.s && h.s->node_job_in_flight(); }
bool Rig::answered(int limit_ms) { return pump(h, [&] { return !h.s->node_job_in_flight(); }, limit_ms); }

void Rig::call(const char* rpc, const std::function<void(const schema::RpcSchema&, repl::RpcParams&)>& fill) {
    h.t += milliseconds(500);
    h.pc_call(rpc, fill);
}

void Rig::candidate() {
    call("ServerAddNodeMayorCandidate", [](const schema::RpcSchema&, repl::RpcParams&) {});
}

void Rig::vote() {
    const auto own = items::guid_of(kCyb);
    if (!own) return;
    call("ServerRankedChoiceVoteForMayor", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
        repl::ArrayValue list;
        repl::ElementState g;
        g.values[1] = repl::Value::i64(static_cast<int32_t>(own->a));
        g.values[2] = repl::Value::i64(static_cast<int32_t>(own->b));
        g.values[3] = repl::Value::i64(static_cast<int32_t>(own->c));
        g.values[4] = repl::Value::i64(static_cast<int32_t>(own->d));
        list.elements.push_back(std::move(g));
        repl::set_rpc_param(rs, p, "RankedCandidateGuids", repl::Value(std::move(list)));
    });
}

void Rig::message(const char* text) {
    call("ServerSetMayorMessage", [text](const schema::RpcSchema& rs, repl::RpcParams& p) { repl::set_rpc_param(rs, p, "Message", repl::Value::str(text)); });
}

void registration(world::Elections& seed, const world::ElectionPerson&, int64_t now) {
    seed.set_state(kTestCitizenNode, world::ElectionState::Registration, now, 0);
}

int potions(Rig& r) { return static_cast<int>(r.h.s->inventory().count_of(fi::kPotion)); }

int stored_potions_locked(FakeNodeStore& store, const std::string& who) {
    const auto it = store.bags.find(who);
    if (it == store.bags.end()) return -1;
    int n = 0;
    for (const svc::InventoryItem& item : it->second.items) n += item.item_record_id == fi::kPotion ? item.quantity : 0;
    return n;
}

int stored_potions(Rig& r, const std::string& who) {
    std::lock_guard<std::mutex> lock(r.store.mu());
    return stored_potions_locked(r.store, who);
}

void join(Rig& r) {
    r.h.t += milliseconds(500);
    r.h.apply(kTestCitizenNode, 1);
}

void open_join(Rig& r) {
    r.h.s->open_citizenship_dialog_for_test(r.h.conn, r.h.npc(), /*join=*/true, kTestReceiptShop, r.h.t);
    r.h.run(milliseconds(300));
}

void node_with_treasury(world::Elections& seed, const world::ElectionPerson&, int64_t) {
    seed.change_node(kTestCitizenNode, [](world::NodeElection& e) {
        e.treasury = 100;
        return true;
    });
}

void join_that_is_not_taken(Rig& r, Answer how, const std::function<void()>& during) {
    open_join(r);
    CHECK(potions(r) == 5 && r.h.s->citizenship().node_guid == 0, "(the player holds 5 Tax Receipts and is no citizen)");
    r.gate.close();
    if (how == Answer::Refused) r.store.refuse_coupled = 1;
    join(r);
    CHECK(r.gate.wait_entered(3000) && potions(r) == 4 && r.h.s->node_job_in_flight(), "the join is out: the Tax Receipt is held out of the bags (4) and the store's call is held");
    if (how == Answer::Stale) r.store.change_behind(kTestCitizenNode, 1000);
    during();
    r.gate.open();
    CHECK(r.answered(), "the answer came");
}

size_t committed(Rig& r) {
    std::lock_guard<std::mutex> lock(r.store.mu());
    size_t n = 0;
    for (const FakeNodeStore::CoupledCall& c : r.store.coupled_log) n += c.committed ? 1 : 0;
    return n;
}

}  // namespace nact

NodeLoginCharacters::NodeLoginCharacters(svc::Character r) : record(std::move(r)) {}
NodeLoginCharacters::~NodeLoginCharacters() = default;

svc::CharacterResult NodeLoginCharacters::get_character(const std::string& id) {
    const int seen = candidates_now ? candidates_now() : -1;
    {
        std::lock_guard<std::mutex> lock(mu);
        ++reads;
        candidates_at_read = seen;
    }
    svc::CharacterResult result;
    result.status = svc::CallStatus::Ok;
    result.character = record;
    result.character.id = id;
    result.character.account_id = 3;
    return result;
}

svc::CallStatus NodeLoginCharacters::save_position(const std::string&, const svc::Position&) { return svc::CallStatus::Ok; }

int NodeLoginCharacters::loaded() {
    std::lock_guard<std::mutex> lock(mu);
    return reads;
}

int NodeLoginCharacters::candidates() {
    std::lock_guard<std::mutex> lock(mu);
    return candidates_at_read;
}
