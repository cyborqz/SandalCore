// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_node_xp_tests.inc (registered with AOC_REGISTER_TEST; included by items_session_registered.inc after items_session_node_path_tests.inc)
//
//  Step 5b of the nodes in Postgres: the level and the Adventuring experience of a crate given to a construction, and of a buy order's reward, are stored by the SAME call of the
//  character service as the bags.  A player who leaves while that call is out must not take them back with his last progress save: the session holds its progress saves while the
//  call is out, and the world writes the progress he ended with once it has the answer (with what the call stored when the store took it, as it was when it did not).
//
//  On the real content.db (Joeva, the Sheriff, the data's Factory, the data's reward table), against the in-memory character service of tests/fake_node_store.h whose call waits at a
//  gate.  Each run: the player earned experience (and reputation with the node) earlier in the session, so that his progress is dirty, then the action goes out, then the session
//  ends or goes on, then the store answers.  The tests skip themselves without a real content.db.
// ============================================================================
#include "login/login_service.h"

#include <future>

namespace nxp {

using aoc::worldd::tests::FakeNodeStore;
namespace nb = world::node_buildings;
namespace bo = world::buy_orders;

enum class Kind { Crate, Delivery };
enum class Outcome { Commit, Refuse, LoseAnswer };

constexpr int64_t kPlot = 9101;
constexpr int64_t kRewardTable = 6064633985909391360ll;   // Player_Construction_Contribution_Reward: node currency and Adventuring experience
constexpr const char* kTicket = "cccccccccccccccccccccccccccccccc";
constexpr uint64_t kSession = 91;

/// The store's calls wait here while the gate is closed: the action is out.
struct Gate {
    std::mutex              mu;
    std::condition_variable cv;
    bool                    on = false;
    int                     entered = 0;
    void hold() {
        std::unique_lock<std::mutex> lock(mu);
        if (!on) return;
        ++entered;
        cv.notify_all();
        cv.wait(lock, [&] { return !on; });
    }
    void install(FakeNodeStore& store) {
        store.before_save = [this](int64_t) { hold(); };
        store.before_coupled = [this] { hold(); };
    }
    void close() {
        std::lock_guard<std::mutex> lock(mu);
        on = true;
        entered = 0;
    }
    void open() {
        {
            std::lock_guard<std::mutex> lock(mu);
            on = false;
        }
        cv.notify_all();
    }
    bool wait_entered(int milliseconds_limit) {
        std::unique_lock<std::mutex> lock(mu);
        return cv.wait_for(lock, std::chrono::milliseconds(milliseconds_limit), [&] { return entered > 0; });
    }
};

/// A log-in's services: every ticket is its character's own, and the character is read once the barrier lets the log-in go on.
struct LoginGateway : svc::GatewayApi {
    svc::RedeemResult redeem_ticket(const std::string&, const std::string& character_id, uint32_t) override {
        svc::RedeemResult result;
        result.status = svc::CallStatus::Ok;
        result.account_id = 3;
        result.character_id = character_id;
        return result;
    }
};
struct LoginCharacters : svc::CharacterApi {
    svc::Character record;
    std::mutex     mu;
    int            reads = 0;
    explicit LoginCharacters(svc::Character r) : record(std::move(r)) {}
    svc::CharacterResult get_character(const std::string& id) override {
        {
            std::lock_guard<std::mutex> lock(mu);
            ++reads;
        }
        svc::CharacterResult result;
        result.status = svc::CallStatus::Ok;
        result.character = record;
        result.character.id = id;
        result.character.account_id = 3;
        return result;
    }
    svc::CallStatus save_position(const std::string&, const svc::Position&) override { return svc::CallStatus::Ok; }
    int loaded() {
        std::lock_guard<std::mutex> lock(mu);
        return reads;
    }
};

const svc::Experience* adventuring(const svc::Progress& p) {
    for (const svc::Experience& e : p.experience) {
        if (e.leveling_type_guid == content::kGuidAdventuring) return &e;
    }
    return nullptr;
}

const svc::NodeReputation* row_of(const svc::Progress& p, int64_t node) {
    for (const svc::NodeReputation& r : p.node_reputation) {
        if (r.node_guid == node) return &r;
    }
    return nullptr;
}

int64_t vouchers_in(const std::vector<svc::InventoryItem>& items) {
    int64_t n = 0;
    for (const svc::InventoryItem& it : items) n += it.item_record_id == nsh::kVoucher ? it.quantity : 0;
    return n;
}

bool crate_in(const std::vector<svc::InventoryItem>& items) {
    for (const svc::InventoryItem& it : items) {
        if (it.container == svc::ItemContainer::Equipment && it.slot == static_cast<int32_t>(items::equip::CargoHold)) return true;
    }
    return false;
}

struct Out {
    bool    ran = false;
    int64_t gain = 0;   // the Adventuring experience the character service holds above what the player had before the action
};

/// One run (see the header).  `ended`: the session ends while the action is out (and the player logs in again 100 ms later, when the action is committed).
Out run(Kind kind, Outcome outcome, bool ended) {
    Out out;
    nsh::Data* d = nsh_data();
    if (!d || !ws_real_db()) {
        std::printf("  [skip] no real content.db: the Sheriff tests are skipped\n");
        return out;
    }
    const std::string tag = std::string(kind == Kind::Crate ? "a crate" : "a delivery") + (outcome == Outcome::Commit ? ", stored" : outcome == Outcome::Refuse ? ", refused" : ", answer lost") +
                            (ended ? ", session ended: " : ", session goes on: ");
#define NXP(cond, text) do { const std::string nxp_message = tag + (text); CHECK(cond, nxp_message.c_str()); } while (0)
    const int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const nb::Building* factory = nullptr;
    const nb::Building* empty = nullptr;
    for (size_t i = 0; i < nb::kBuildings_count; ++i) {
        if (std::string(nb::kBuildings[i].name) == "Construction_Support_Factory_Building") factory = &nb::kBuildings[i];
        if (std::string(nb::kBuildings[i].name) == "Construction_EmptyPlot_Building") empty = &nb::kBuildings[i];
    }
    const bo::Recipe* recipe = nullptr;
    for (const bo::Recipe& x : bo::kRecipes) {
        if (std::string(x.name) == "Commodity_RVR_Spirits_T1_1") recipe = &x;
    }
    NXP(factory && empty && recipe, "(the data's Factory, empty plot and potion order recipe)");
    if (!factory || !empty || !recipe) return out;
    world::PlotInfo plot;
    plot.plot = kPlot;
    plot.building = empty->guid;
    plot.empty_building = empty->guid;
    plot.candidates = {factory->guid};
    int64_t need = 0;
    {
        world::NodeElection trial;
        nb::purchase(trial, plot, factory->guid, now, /*free=*/true, /*skip=*/false);
        const nb::CostList needs = nb::needs(trial.buildings, plot);
        if (!needs.empty()) need = needs.front().first;
    }
    NXP(need != 0, "(the site needs a crate of something)");
    if (need == 0) return out;
    const world::MayorGuid order_guid{11, 12, 13, 14};
    FakeNodeStore store;
    Gate gate;
    {
        world::Elections seed{d->election_rules.value_or(world::ElectionRules{})};
        const world::ElectionPerson me{3, kCyb, "cyb", 1000};
        seed.set_citizen(nsh::kJoeva, me);
        seed.change_node(nsh::kJoeva, [&](world::NodeElection& e) {
            e.treasury = 1000;
            if (kind == Kind::Crate) {
                nb::purchase(e, plot, factory->guid, now, /*free=*/true, /*skip=*/false);
            } else {
                world::NodeBuyOrder o;
                o.guid = order_guid;
                o.commodity = recipe->commodity;
                o.recipe = recipe->recipe;
                o.reward = kRewardTable;   // (a reward table that rolls experience)
                o.reward_quantity = 1;
                o.created_ms = now;
                o.expires_ms = now + 86400000;
                o.materials = {{nsh::kVoucher, 1}};
                o.contribution_limit = 2;
                o.requested = 3;
                e.buy_orders.active.push_back(o);
            }
            return true;
        });
        svc::NodeState s = world::to_node_state(nsh::kJoeva, *seed.node(nsh::kJoeva), 1);
        store.citizens[nsh::kJoeva] = s.citizens;
        s.citizens.clear();
        store.put(s);
    }
    gate.install(store);
    svc::Character who = nsh_character(30, 8);
    if (kind == Kind::Crate) {
        svc::InventoryItem crate;
        crate.container = svc::ItemContainer::Equipment;
        crate.slot = static_cast<int32_t>(items::equip::CargoHold);
        crate.item_record_id = need;
        crate.instance_guid = "00000000000000000000000000c0a7e1";
        crate.quantity = 1;
        who.items.push_back(crate);
    }
    const svc::Character record = who;
    Harness h(std::move(who), true, true, ws_real_db());
    if (!h.s) return out;
    const NshSheriff sheriff = nsh_prepare(h, *d, &store, rst::quick());
    if (sheriff.id == 0) return out;
    world::Elections* el = h.fx.world->elections();
    NXP(el && el->node(nsh::kJoeva), "(Joeva's node comes from the store)");
    if (!el || !el->node(nsh::kJoeva)) return out;
    h.fx.world->set_node_plots_for_test(nsh::kJoeva, {plot});
    h.s->set_citizenship_for_test(svc::Citizenship{nsh::kJoeva, kCyb, now, now + 14LL * 86400000, 0});
    h.s->run_citizenship_for_test(h.conn);
    const auto coupled = [&] {
        std::lock_guard<std::mutex> lock(store.mu());
        return store.coupled;
    };

    // the player earned experience and reputation earlier in the session: his progress is dirty, and a final save of it would carry them
    h.t += milliseconds(500);
    h.s->earn_xp_for_test(h.conn, 40, h.t);
    if (kind == Kind::Crate) h.s->earn_reputation_for_test(h.conn, nsh::kJoeva, 100);
    const int64_t xp_before = h.s->progress().xp;
    const int level_before = h.s->progress().level;
    const double rep_before = h.s->node_reputation(nsh::kJoeva);
    NXP(h.s->progress_changed() && xp_before > 0 && (kind == Kind::Delivery || rep_before > 0), "(the player's progress is dirty: experience, and reputation for a crate, earned before the action)");
    const size_t saves_before = h.sink.progress.size();
    const size_t bag_saves_before = h.sink.inventories.size();
    const int calls_before = coupled();
    NXP(saves_before >= 1, "(the earlier gains were handed to the saver)");

    // the action goes out and waits at the store
    store.refuse_coupled = outcome == Outcome::Refuse ? 1 : 0;
    store.lose_answers = outcome == Outcome::LoseAnswer ? 1 : 0;
    gate.close();
    h.t += milliseconds(500);
    if (kind == Kind::Crate) {
        const world::WorldActor* npc = h.fx.world->registry().find(sheriff.id);
        if (!npc) return out;
        h.s->open_contribution_window(h.conn, *npc, h.t);
    } else {
        h.s->open_buy_orders_for_test(nsh::kJoeva);
        std::optional<svc::InventoryItem> stack;
        for (const svc::InventoryItem& it : h.s->inventory().items()) {
            if (it.item_record_id == nsh::kVoucher && it.quantity >= 3) stack = it;
        }
        const auto words = stack ? items::guid_of(stack->instance_guid) : std::nullopt;
        NXP(stack && words, "(the player carries a stack of Tax Receipts for the order)");
        if (!stack || !words) return out;
        nsh_pc_call(h, "ServerFulfillActiveBuyOrder", [&](const schema::RpcSchema& rs, repl::RpcParams& p) {
            repl::ArrayValue combo;
            repl::ElementState e;
            e.values[1] = repl::Value::i64(static_cast<int32_t>(words->a));
            e.values[2] = repl::Value::i64(static_cast<int32_t>(words->b));
            e.values[3] = repl::Value::i64(static_cast<int32_t>(words->c));
            e.values[4] = repl::Value::i64(static_cast<int32_t>(words->d));
            e.values[5] = repl::Value::i64(2);
            e.values[6] = repl::Value::u64(static_cast<uint64_t>(repl::ItemLocation::Backpack));
            combo.elements.push_back(std::move(e));
            repl::set_rpc_param(rs, p, "NodeGuid", repl::Value::i64(nsh::kJoeva));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.A", repl::Value::i64(11));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.B", repl::Value::i64(12));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.C", repl::Value::i64(13));
            repl::set_rpc_param(rs, p, "RequestedBuyOrderGuid.D", repl::Value::i64(14));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.ItemCombination", repl::Value(combo));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.OriginalNumToFulfill", repl::Value::i64(2));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.AdjustedNumToFulfill", repl::Value::i64(2));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.A", repl::Value::i64(7));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.B", repl::Value::i64(8));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.C", repl::Value::i64(9));
            repl::set_rpc_param(rs, p, "FulfillmentCombo.TransactionId.D", repl::Value::i64(10));
        });
    }
    NXP(gate.wait_entered(3000) && h.s->node_job_in_flight(), "the action's call is out: the store's call is held and the session waits for its answer");
    const bool committed = outcome != Outcome::Refuse;

    if (ended) {
        // the player leaves with the call out: nothing of his progress goes to the saver now, and the world says he has a write without an answer
        h.s->finish("the client left");
        h.s.reset();
        NXP(h.sink.progress.size() == saves_before, "the session's last progress save is not handed to the saver while the call is out (the world writes it when it has the answer)");
        NXP(h.fx.world->character_writes_pending(kCyb), "the world says the character has a write without an answer (the barrier a log-in waits on)");
        if (committed && outcome == Outcome::Commit) {
            // and logs in again 100 ms later: the log-in waits, and goes on once the world has the answer and has written the progress
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            LoginGateway gateway;
            LoginCharacters characters(record);
            LoginService service(gateway, characters);
            LoginService::Barrier barrier;
            PlayerWorld* world = h.fx.world.get();
            barrier.redeemed = [world](uint64_t session, const std::string& who_is) { world->login_began(who_is, session); };
            barrier.writes_pending = [world](const std::string& who_is) { return world->character_writes_pending(who_is); };
            barrier.bound = std::chrono::seconds(10);
            barrier.poll = std::chrono::milliseconds(2);
            service.set_barrier(std::move(barrier));
            std::future<LoginResult> login = std::async(std::launch::async, [&] { return service.login(LoginRequest{kCyb, kTicket}, 7, kSession); });
            bool marked = false;
            for (int i = 0; i < 3000 && !marked; ++i) {
                marked = h.fx.world->login_pending(kCyb);
                if (!marked) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            NXP(marked, "the log-in redeemed its ticket and marked the character");
            NXP(login.wait_for(milliseconds(150)) != std::future_status::ready && characters.loaded() == 0, "the log-in is held: nothing of the character is read while the action has no answer");
            gate.open();
            bool went_on = false;
            for (int i = 0; i < 5000 && !went_on; ++i) {
                h.fx.world->poll_node_state();   // (the world's thread takes the writer's answer and writes the progress; the log-in goes on after it has)
                went_on = login.wait_for(milliseconds(0)) == std::future_status::ready;
                if (!went_on) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            NXP(went_on, "the log-in goes on once the action is answered and the world has written the progress");
            if (!login.valid() || !went_on) return out;
            const LoginResult result = login.get();
            h.fx.world->login_ended(kSession);
            NXP(result.accepted && characters.loaded() == 1, "it is accepted and the character is read once");
        } else {
            gate.open();
            bool done = false;
            for (int i = 0; i < 5000 && !done; ++i) {
                h.fx.world->poll_node_state();
                done = !h.fx.world->character_writes_pending(kCyb);
                if (!done) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            NXP(done, "the action is answered and the world has written what the session ended with");
        }
        for (int i = 0; i < 20; ++i) h.fx.world->poll_node_state();
        NXP(!h.fx.world->character_writes_pending(kCyb), "nothing is pending any more");
        NXP(h.sink.progress.size() == saves_before + 1 && h.sink.inventories.size() == bag_saves_before + 1,
            "the world wrote the progress and the bags the session ended with once each, after the answer");
    } else {
        gate.open();
        NXP(nsh_pump(h, [&] { return !h.s->node_job_in_flight(); }), "the action has its answer");
        for (int i = 0; i < 10; ++i) h.step();
    }

    // what the character service holds, and what the saver was last given
    std::optional<FakeNodeStore::Progress> stored;
    std::optional<svc::NodeReputation> stored_rep;
    int64_t calls = 0;
    FakeNodeStore::CoupledCall first{}, second{};
    size_t log_size = 0;
    {
        std::lock_guard<std::mutex> lock(store.mu());
        if (store.progress.count(kCyb)) stored = store.progress[kCyb];
        const auto rep = store.reputation.find({kCyb, nsh::kJoeva});
        if (rep != store.reputation.end()) stored_rep = rep->second;
        calls = store.coupled;
        log_size = store.coupled_log.size();
        if (log_size >= 2) {
            first = store.coupled_log[log_size - 2];
            second = store.coupled_log[log_size - 1];
        }
    }
    if (committed || ended) {   // (a live session whose action was refused has nothing new to hand over: its progress is the one it handed over before)
        NXP(h.sink.progress.size() > saves_before, "the saver was given the character's progress after the answer");
        if (h.sink.progress.size() <= saves_before) return out;
    }
    const svc::Progress& last = h.sink.progress.back().second;
    const svc::Experience* last_xp = adventuring(last);
    NXP(last_xp != nullptr, "(the saver's progress holds the Adventuring row)");
    if (!last_xp) return out;
    const std::vector<svc::InventoryItem>* bags = h.sink.inventories.empty() ? nullptr : &h.sink.inventories.back().items;
    if (committed) {
        NXP(stored && stored->leveling_type_guid == content::kGuidAdventuring && stored->xp > xp_before && stored->level >= level_before,
            "the call stored the level and the Adventuring experience: more than the player had");
        if (!stored) return out;
        out.gain = stored->xp - xp_before;
        NXP(last_xp->xp == stored->xp && last.level == stored->level && last_xp->debt == stored->debt,
            "the progress the saver was last given is the one the call stored: the experience once, not taken back and not given twice");
        if (kind == Kind::Crate) {
            const svc::NodeReputation* row = row_of(last, nsh::kJoeva);
            NXP(stored_rep && last.replace_node_reputation && row && std::fabs(row->reputation - stored_rep->reputation) < 1.0 && stored_rep->reputation > rep_before + 100.0,
                "the reputation row the call stored is in the progress too (the list goes whole)");
        }
        NXP(calls == calls_before + (outcome == Outcome::LoseAnswer ? 2 : 1), "one call, or two with the same key when the answer was lost");
        if (outcome == Outcome::LoseAnswer) {
            NXP(first.key == second.key && first.committed && second.duplicate && !second.committed, "the call was made twice with the same key: the first committed and its answer was lost, the second was answered \"done before\"");
        }
        if (!ended) {
            NXP(h.s->progress().xp == stored->xp && h.s->progress().level == stored->level, "the session took the level and the experience when the store had them");
        }
        if (bags) {
            NXP(kind == Kind::Crate ? !crate_in(*bags) : vouchers_in(*bags) == 6, "the bags the saver has are the committed ones (the crate is given, or two Tax Receipts of eight are)");
        }
    } else {
        NXP(!stored && last_xp->xp == xp_before && last.level == level_before && calls == calls_before + 1, "the store refused: it holds no level and experience of the action, the saver's progress is as it was");
        if (kind == Kind::Crate) {
            const svc::NodeReputation* row = row_of(last, nsh::kJoeva);
            NXP(!stored_rep && row && std::fabs(row->reputation - rep_before) < 1.0, "and the reputation is as it was");
        }
        if (!ended) NXP(h.s->progress().xp == xp_before && h.s->progress().level == level_before, "the session's experience is as it was");
        if (bags) {
            NXP(kind == Kind::Crate ? crate_in(*bags) : vouchers_in(*bags) == 8, "the crate is back on the player's back, or the eight Tax Receipts are back in the bags");
        }
    }
    out.ran = true;
#undef NXP
    return out;
}

}  // namespace nxp

/// A crate given to a construction, the player leaves while the call is out (and logs in 100 ms later), the store takes it: his level and experience are the call's, once.
void test_nxp_crate_session_ends_and_the_store_takes_it() {
    std::printf("a crate with its experience and reputation: the session ends with the call out, the store takes it, a log-in 100 ms later finds the new experience once\n");
    const nxp::Out live = nxp::run(nxp::Kind::Crate, nxp::Outcome::Commit, /*ended=*/false);
    const nxp::Out ended = nxp::run(nxp::Kind::Crate, nxp::Outcome::Commit, /*ended=*/true);
    CHECK(!live.ran || !ended.ran || (live.gain > 0 && live.gain == ended.gain), "the same experience whether the session went on or ended: the crate's, once");
}
AOC_REGISTER_TEST(test_nxp_crate_session_ends_and_the_store_takes_it);

/// The same with a store that refuses: the experience and reputation as they were, the crate back.
void test_nxp_crate_session_ends_and_the_store_refuses() {
    std::printf("a crate with its experience: the session ends with the call out, the store refuses it: the experience as it was, the crate back\n");
    nxp::run(nxp::Kind::Crate, nxp::Outcome::Refuse, /*ended=*/true);
    nxp::run(nxp::Kind::Crate, nxp::Outcome::Refuse, /*ended=*/false);
}
AOC_REGISTER_TEST(test_nxp_crate_session_ends_and_the_store_refuses);

/// The same with an answer lost after the commit, asked again with the same key: the experience once.
void test_nxp_crate_session_ends_and_the_answer_is_lost() {
    std::printf("a crate with its experience: the session ends with the call out, its answer is lost after the commit and asked again with the same key: the experience once\n");
    const nxp::Out commit = nxp::run(nxp::Kind::Crate, nxp::Outcome::Commit, /*ended=*/true);
    const nxp::Out lost = nxp::run(nxp::Kind::Crate, nxp::Outcome::LoseAnswer, /*ended=*/true);
    CHECK(!commit.ran || !lost.ran || (lost.gain > 0 && lost.gain == commit.gain), "the experience of the lost answer is the crate's, once (not twice)");
}
AOC_REGISTER_TEST(test_nxp_crate_session_ends_and_the_answer_is_lost);

/// A delivery to a buy order whose reward table rolls experience: the level and the experience are in the call, in a live session and in an ended one.
void test_nxp_delivery_carries_its_experience() {
    std::printf("a delivery whose reward rolls Adventuring experience: the call carries the level and the experience, in a live session and in one that ended\n");
    const nxp::Out live = nxp::run(nxp::Kind::Delivery, nxp::Outcome::Commit, /*ended=*/false);
    const nxp::Out ended = nxp::run(nxp::Kind::Delivery, nxp::Outcome::Commit, /*ended=*/true);
    CHECK(!live.ran || !ended.ran || (live.gain > 0 && live.gain == ended.gain), "the same experience whether the session went on or ended");
    nxp::run(nxp::Kind::Delivery, nxp::Outcome::Refuse, /*ended=*/true);
}
AOC_REGISTER_TEST(test_nxp_delivery_carries_its_experience);
