// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/fake_node_store.h: a node state service in memory, with the rules of the real one (the character process's nodestate package): a node has a version, a save names the
//  version it was made from and the parts it replaces, a stale save writes nothing, an import is for an empty store only.  A test makes it fail (unavailable, refused), makes
//  it change a node behind a world's back (another world server), and reads what each call was and on which thread it was made.
// ============================================================================
#pragma once

#include "svc/node_state.h"
#include "svc/node_vassal_tax.h"

#include <algorithm>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

namespace aoc::worldd::tests {

class FakeNodeStore : public svc::NodeStateApi, public svc::VassalTaxApi {
public:
    struct SaveCall {
        int64_t         node = 0, expected = 0;
        uint32_t        parts = 0;
        std::thread::id thread;
        svc::CallStatus answer = svc::CallStatus::Ok;
        bool            stale = false;
    };

    // ---- what the store holds (read and write under mu() in a test that has the worker running)
    std::map<int64_t, svc::NodeState> nodes;                   // by node: the version is the store's
    std::map<int64_t, std::vector<svc::NodePerson>> citizens;   // the account citizenship: node -> citizens (a node with some and no row loads at version 0)

    // ---- what the next calls do
    int  fail_loads = 0;      // the next loads answer Unavailable
    int  fail_saves = 0;      // the next saves answer Unavailable
    int  refuse_saves = 0;    // the next saves answer Refused (the node's rules)
    int  fail_imports = 0;    // the next imports answer Unavailable
    bool down = false;        // every call answers Unavailable
    /// Called with the store's lock NOT held, before a save is looked at: a test makes it wait (a gate) or change a node behind the world's back.
    std::function<void(int64_t node)> before_save;

    // ---- what was asked
    int loads = 0, saves = 0, imports = 0, versions_asked = 0, treasuries = 0;
    std::vector<SaveCall> save_log;
    std::vector<std::thread::id> call_threads;   // the thread of every call, in order

    // ---- the character service's side of the coupled calls (SaveInventoryAndNode): what it holds of a character, kept by the call
    struct Bags {
        std::vector<svc::InventoryItem> items;
        std::vector<svc::WalletEntry>   wallet;
        std::vector<svc::ProcessingJob> jobs;
        std::vector<int64_t>            recipes;
        std::vector<svc::WarehouseItem> warehouse;
    };
    std::map<std::string, Bags>                          bags;           // by character: the bags the last coupled call that wrote them gave
    std::map<std::string, std::pair<int64_t, std::string>> characters;   // by character id: its account and its name (a test tells the store about the characters it uses)
    std::map<std::string, svc::Citizenship>              citizenship;    // by character: the account's citizenship the last coupled call that set it gave
    std::map<std::string, std::set<std::string>>         keys;           // by character: the action keys of the calls that committed
    std::map<std::pair<std::string, int64_t>, svc::NodeReputation> reputation;   // by character and node
    struct Progress {
        int32_t level = 0;
        int64_t leveling_type_guid = 0, xp = 0, debt = 0;
    };
    std::map<std::string, Progress> progress;   // by character: the level and the experience row of the last coupled call that wrote them
    int  fail_coupled = 0;      // the next coupled calls answer Unavailable and write nothing (the call never arrived, or rolled back)
    int  lose_answers = 0;      // the next coupled calls COMMIT and then answer Unavailable (the deadline passed after the commit: the ambiguous case)
    int  refuse_coupled = 0;    // the next coupled calls answer Refused (a rule of the store) and write nothing
    /// Called with the store's lock NOT held, before a coupled call is looked at (a test makes it wait).
    std::function<void()> before_coupled;
    struct CoupledCall {
        std::string     character, key;
        std::thread::id thread;
        svc::CallStatus answer = svc::CallStatus::Ok;
        bool            duplicate = false, committed = false, stale = false, write_bags = false;
        int64_t         node = 0, treasury_node = 0, treasury_delta = 0;
    };
    std::vector<CoupledCall> coupled_log;
    int coupled = 0;   // calls made

    // ---- the vassal tax (svc/node_vassal_tax.h): the service's table of due times (node_vassal_tax) and its call, with the rules of the real one (the character process's
    // nodestate.RunVassalTaxes): a row is made the first time a vassal is seen with a lord (due one period from now), a node with no lord loses it, a new lord starts it again, a shorter
    // period brings it forward, a vassal that is due pays a share of its treasury (rounded down) to its lord with both versions bumped and its due time moved on, all in the one call
    std::map<int64_t, std::pair<int64_t, int64_t>> tax_rows;   // by vassal: its lord and its next due time
    int fail_vassal_tax = 0;                                   // the next calls answer Unavailable and write nothing
    int vassal_calls = 0;                                      // calls made
    struct VassalCall {
        svc::VassalTaxRequest request;
        svc::CallStatus       answer = svc::CallStatus::Ok;
        int                   paid = 0;   // payments of more than 0 copper
        std::thread::id       thread;
    };
    std::vector<VassalCall> vassal_log;
    /// Called with the store's lock NOT held, before the call is looked at (a test makes it wait).
    std::function<void()> before_vassal_tax;

    FakeNodeStore();
    ~FakeNodeStore() override;

    std::mutex& mu() { return mu_; }

    svc::NodeLoadResult load_nodes() override;
    svc::NodeVersionsResult list_node_versions() override;
    svc::NodeSaveResult save_node(int64_t node, int64_t expected, uint32_t parts, const svc::NodeState& state) override;
    svc::NodeTreasuryResult add_treasury(int64_t node, int64_t delta) override;
    svc::NodeCoupledResult save_inventory_and_node(const svc::NodeCoupledRequest& r) override;
    svc::NodeImportResult import_nodes(const std::vector<svc::NodeState>& list) override;
    svc::VassalTaxResult run_vassal_taxes(const svc::VassalTaxRequest& request) override;

    /// Another world server changes a node: its treasury grows by `copper` and its version goes up by 1.
    void change_behind(int64_t node, int64_t copper);

    /// Puts a node in the store as it is (version as given), for a test's start.
    void put(const svc::NodeState& s);

    /// A copy of the store's nodes.
    std::map<int64_t, svc::NodeState> snapshot();

    int save_calls();

    /// How many calls were made on `thread`.
    size_t calls_on(std::thread::id thread);

    /// The parts of `src` that `parts` names, written into `dst` (a part is replaced whole).
    static void apply_parts(svc::NodeState& dst, const svc::NodeState& src, uint32_t parts);

private:
    std::mutex mu_;
};

#if !defined(AOC_FAKE_NODE_STORE_EXTERN) || defined(AOC_FAKE_NODE_STORE_IMPL)
#ifdef AOC_FAKE_NODE_STORE_IMPL
#define AOC_FNS_INLINE
#else
#define AOC_FNS_INLINE inline
#endif

AOC_FNS_INLINE FakeNodeStore::FakeNodeStore() = default;
AOC_FNS_INLINE FakeNodeStore::~FakeNodeStore() = default;

AOC_FNS_INLINE svc::NodeLoadResult FakeNodeStore::load_nodes() {
    std::lock_guard<std::mutex> lock(mu_);
    ++loads;
    call_threads.push_back(std::this_thread::get_id());
    if (down || fail_loads > 0) {
        if (fail_loads > 0) --fail_loads;
        return {svc::CallStatus::Unavailable, "the store is down", {}};
    }
    svc::NodeLoadResult r;
    r.status = svc::CallStatus::Ok;
    std::map<int64_t, svc::NodeState> all = nodes;
    for (auto& [node, s] : all) {
        const auto c = citizens.find(node);
        s.citizens = c == citizens.end() ? std::vector<svc::NodePerson>{} : c->second;
    }
    for (const auto& [node, list] : citizens) {
        if (all.count(node) == 0) {
            svc::NodeState s;
            s.node = node;
            s.citizens = list;
            all[node] = s;
        }
    }
    for (auto& [node, s] : all) r.nodes.push_back(s);
    return r;
}

AOC_FNS_INLINE svc::NodeVersionsResult FakeNodeStore::list_node_versions() {
    std::lock_guard<std::mutex> lock(mu_);
    ++versions_asked;
    call_threads.push_back(std::this_thread::get_id());
    if (down) return {svc::CallStatus::Unavailable, "the store is down", {}};
    svc::NodeVersionsResult r;
    r.status = svc::CallStatus::Ok;
    for (const auto& [node, s] : nodes) r.versions.emplace_back(node, s.version);
    return r;
}

AOC_FNS_INLINE svc::NodeSaveResult FakeNodeStore::save_node(int64_t node, int64_t expected, uint32_t parts, const svc::NodeState& state) {
    if (before_save) before_save(node);
    std::lock_guard<std::mutex> lock(mu_);
    ++saves;
    call_threads.push_back(std::this_thread::get_id());
    SaveCall call{node, expected, parts, std::this_thread::get_id(), svc::CallStatus::Ok, false};
    svc::NodeSaveResult r;
    const auto done = [&](svc::CallStatus status, const char* why, bool stale) {
        call.answer = status;
        call.stale = stale;
        save_log.push_back(call);
        r.status = status;
        r.reason = why;
        r.stale = stale;
        return r;
    };
    if (down || fail_saves > 0) {
        if (fail_saves > 0) --fail_saves;
        return done(svc::CallStatus::Unavailable, "the store is down", false);
    }
    if (refuse_saves > 0) {
        --refuse_saves;
        return done(svc::CallStatus::Refused, "the node breaks a rule of the store", false);
    }
    if (parts == 0 || (parts & ~svc::kNodeAllParts) != 0 || state.node != node) return done(svc::CallStatus::Refused, "no such parts", false);
    const auto it = nodes.find(node);
    if (expected == 0) {
        if ((parts & svc::kNodeCore) == 0) return done(svc::CallStatus::Refused, "making a node needs its core part", false);
        if (it != nodes.end()) return done(svc::CallStatus::Failed, "stale", true);
    } else {
        if (it == nodes.end()) return done(svc::CallStatus::NotFound, "no row", false);
        if (it->second.version != expected) return done(svc::CallStatus::Failed, "stale", true);
    }
    svc::NodeState& dst = nodes[node];
    if (expected == 0) {
        dst = svc::NodeState{};
        dst.node = node;
        dst.version = 0;
    }
    apply_parts(dst, state, parts);
    dst.citizens.clear();
    r.new_version = ++dst.version;
    call.answer = svc::CallStatus::Ok;
    save_log.push_back(call);
    r.status = svc::CallStatus::Ok;
    return r;
}

AOC_FNS_INLINE svc::NodeTreasuryResult FakeNodeStore::add_treasury(int64_t node, int64_t delta) {
    std::lock_guard<std::mutex> lock(mu_);
    ++treasuries;
    call_threads.push_back(std::this_thread::get_id());
    const auto it = nodes.find(node);
    if (down) return {svc::CallStatus::Unavailable, "the store is down", 0, 0};
    if (it == nodes.end()) return {svc::CallStatus::NotFound, "no row", 0, 0};
    it->second.treasury = std::max<int64_t>(0, it->second.treasury + delta);
    return {svc::CallStatus::Ok, "", ++it->second.version, it->second.treasury};
}

AOC_FNS_INLINE svc::NodeCoupledResult FakeNodeStore::save_inventory_and_node(const svc::NodeCoupledRequest& r) {
    if (before_coupled) before_coupled();
    std::lock_guard<std::mutex> lock(mu_);
    ++coupled;
    call_threads.push_back(std::this_thread::get_id());
    CoupledCall call;
    call.character = r.character_id;
    call.key = r.action_key;
    call.thread = std::this_thread::get_id();
    call.write_bags = r.write_bags;
    call.node = r.node;
    call.treasury_node = r.treasury_node;
    call.treasury_delta = r.treasury_delta;
    svc::NodeCoupledResult out;
    const auto done = [&](svc::CallStatus status, const char* why) {
        call.answer = status;
        out.status = status;
        out.reason = why;
        coupled_log.push_back(call);
        return out;
    };
    if (down || fail_coupled > 0) {
        if (fail_coupled > 0) --fail_coupled;
        return done(svc::CallStatus::Unavailable, "the store is down");
    }
    if (refuse_coupled > 0) {
        --refuse_coupled;
        return done(svc::CallStatus::Refused, "the store refuses it");
    }
    const auto versions_of = [&] {
        std::vector<std::pair<int64_t, int64_t>> v;
        if (r.node != 0) v.emplace_back(r.node, nodes.count(r.node) ? nodes[r.node].version : 0);
        if (r.treasury_node != 0 && r.treasury_node != r.node) v.emplace_back(r.treasury_node, nodes.count(r.treasury_node) ? nodes[r.treasury_node].version : 0);
        return v;
    };
    if (keys[r.character_id].count(r.action_key) != 0) {   // the key was used before: nothing is written now
        call.duplicate = true;
        out.duplicate = true;
        out.versions = versions_of();
        out.treasury = r.treasury_node != 0 && nodes.count(r.treasury_node) ? nodes[r.treasury_node].treasury : 0;
        return done(svc::CallStatus::Ok, "");
    }
    // every rule is looked at before anything is written: a refusal leaves the character and the nodes as they were
    if (r.node != 0) {
        const auto it = nodes.find(r.node);
        if (r.expected_version == 0 ? it != nodes.end() : (it == nodes.end() || it->second.version != r.expected_version)) {
            call.stale = true;
            out.stale = true;
            return done(svc::CallStatus::Failed, "stale");
        }
        if (r.parts == 0 || (r.parts & ~svc::kNodeAllParts) != 0 || (r.expected_version == 0 && (r.parts & svc::kNodeCore) == 0)) return done(svc::CallStatus::Refused, "no such parts");
    }
    if (r.treasury_node != 0 && (r.treasury_delta <= 0 || nodes.count(r.treasury_node) == 0)) return done(svc::CallStatus::NotFound, "no row");
    // the transaction
    if (r.write_bags) bags[r.character_id] = Bags{r.items, r.wallet, r.jobs, r.known_recipes, r.warehouse};
    if (r.set_citizenship) {
        citizenship[r.character_id] = r.citizenship;
        // the node's citizens are the account citizenships joined with the characters (the real service does it in its read): the account of a character a test told this store about
        const auto who = characters.find(r.character_id);
        if (who != characters.end()) {
            const int64_t account = who->second.first;
            for (auto& [n, list] : citizens) {
                list.erase(std::remove_if(list.begin(), list.end(), [&](const svc::NodePerson& p) { return p.account == account; }), list.end());
            }
            if (r.citizenship.node_guid != 0) {
                const std::string primary = r.citizenship.primary_character_id.empty() ? r.character_id : r.citizenship.primary_character_id;
                const auto named = characters.find(primary);
                citizens[r.citizenship.node_guid].push_back(svc::NodePerson{account, primary, named != characters.end() ? named->second.second : who->second.second, r.citizenship.joined_ms});
            }
        }
    }
    if (r.node != 0) {
        svc::NodeState& dst = nodes[r.node];
        if (r.expected_version == 0) {
            dst = svc::NodeState{};
            dst.node = r.node;
        }
        apply_parts(dst, r.state, r.parts);
        dst.citizens.clear();
        ++dst.version;
    }
    if (r.treasury_node != 0) {
        svc::NodeState& dst = nodes[r.treasury_node];
        dst.treasury += r.treasury_delta;
        ++dst.version;
        out.treasury = dst.treasury;
    }
    if (r.set_reputation) reputation[{r.character_id, r.reputation.node_guid}] = r.reputation;
    if (r.set_progress) progress[r.character_id] = Progress{r.level, r.leveling_type_guid, r.xp, r.debt};
    keys[r.character_id].insert(r.action_key);
    call.committed = true;
    out.versions = versions_of();
    if (lose_answers > 0) {   // committed, and the answer never came
        --lose_answers;
        return done(svc::CallStatus::Unavailable, "the deadline passed");
    }
    return done(svc::CallStatus::Ok, "");
}

AOC_FNS_INLINE svc::NodeImportResult FakeNodeStore::import_nodes(const std::vector<svc::NodeState>& list) {
    std::lock_guard<std::mutex> lock(mu_);
    ++imports;
    call_threads.push_back(std::this_thread::get_id());
    if (down || fail_imports > 0) {
        if (fail_imports > 0) --fail_imports;
        return {svc::CallStatus::Unavailable, "the store is down", 0, false};
    }
    if (!nodes.empty()) return {svc::CallStatus::Refused, "the database holds nodes already", 0, true};
    for (svc::NodeState s : list) {
        s.version = 1;
        s.citizens.clear();
        nodes[s.node] = s;
    }
    return {svc::CallStatus::Ok, "", static_cast<int32_t>(list.size()), false};
}

AOC_FNS_INLINE svc::VassalTaxResult FakeNodeStore::run_vassal_taxes(const svc::VassalTaxRequest& r) {
    if (before_vassal_tax) before_vassal_tax();
    std::lock_guard<std::mutex> lock(mu_);
    ++vassal_calls;
    call_threads.push_back(std::this_thread::get_id());
    VassalCall call;
    call.request = r;
    call.thread = std::this_thread::get_id();
    svc::VassalTaxResult out;
    const auto done = [&](svc::CallStatus status, const char* why) {
        call.answer = status;
        out.status = status;
        out.reason = why;
        vassal_log.push_back(call);
        return out;
    };
    if (down || fail_vassal_tax > 0) {
        if (fail_vassal_tax > 0) --fail_vassal_tax;
        return done(svc::CallStatus::Unavailable, "the store is down");
    }
    if (r.now_ms < 0 || r.period_ms < 1 || r.rate_ppm < 1 || r.rate_ppm > 1000000) return done(svc::CallStatus::Refused, "the run breaks a rule of the store");
    std::vector<svc::VassalLink> links = r.links;
    std::sort(links.begin(), links.end(), [](const svc::VassalLink& a, const svc::VassalLink& b) { return a.node < b.node; });
    for (size_t i = 0; i < links.size(); ++i) {
        if (links[i].node == 0 || links[i].lord < 0 || links[i].lord == links[i].node || (i > 0 && links[i].node == links[i - 1].node)) return done(svc::CallStatus::Refused, "a link breaks a rule of the store");
    }
    const int64_t next = r.now_ms + r.period_ms;
    for (const svc::VassalLink& l : links) {
        if (l.lord == 0) out.removed += static_cast<int32_t>(tax_rows.erase(l.node));
    }
    std::vector<size_t> owing;
    for (const svc::VassalLink& l : links) {
        if (l.lord == 0) continue;
        svc::VassalTaxState st;
        st.node = l.node;
        st.lord = l.lord;
        const auto row = tax_rows.find(l.node);
        if (row == tax_rows.end()) {
            tax_rows[l.node] = {l.lord, next};
            st.due_ms = next;
            ++out.started;
        } else if (row->second.first != l.lord) {
            row->second = {l.lord, next};
            st.due_ms = next;
            ++out.restarted;
        } else if (row->second.second > next) {
            row->second.second = next;
            st.due_ms = next;
            ++out.pulled;
        } else {
            st.due_ms = row->second.second;
            if (row->second.second <= r.now_ms) owing.push_back(out.states.size());
        }
        // a game master's switch: every vassal that has a lord pays in this call (one made or moved above included)
        if (r.force_due && std::find(owing.begin(), owing.end(), out.states.size()) == owing.end()) owing.push_back(out.states.size());
        out.states.push_back(st);
    }
    for (const size_t i : owing) {
        svc::VassalTaxState& st = out.states[i];
        const auto vassal = nodes.find(st.node);
        const int64_t held = vassal == nodes.end() ? 0 : vassal->second.treasury;
        const uint64_t whole = 1000000, t = static_cast<uint64_t>(std::max<int64_t>(held, 0)), p = r.rate_ppm;
        const int64_t amount = static_cast<int64_t>(t / whole * p + (t % whole) * p / whole);
        if (amount > 0) {
            svc::NodeState& lord = nodes[st.lord];
            lord.node = st.lord;
            vassal->second.treasury -= amount;
            ++vassal->second.version;
            lord.treasury += amount;
            ++lord.version;
            st.node_treasury = vassal->second.treasury;
            st.node_version = vassal->second.version;
            st.lord_treasury = lord.treasury;
            st.lord_version = lord.version;
            ++call.paid;
        }
        st.due = true;
        st.amount = amount;
        st.due_ms = next;
        tax_rows[st.node].second = next;
    }
    out.status = svc::CallStatus::Ok;
    call.answer = svc::CallStatus::Ok;
    vassal_log.push_back(call);
    return out;
}

AOC_FNS_INLINE void FakeNodeStore::change_behind(int64_t node, int64_t copper) {
    std::lock_guard<std::mutex> lock(mu_);
    nodes[node].node = node;
    nodes[node].treasury += copper;
    ++nodes[node].version;
}

AOC_FNS_INLINE void FakeNodeStore::put(const svc::NodeState& s) {
    std::lock_guard<std::mutex> lock(mu_);
    nodes[s.node] = s;
}

AOC_FNS_INLINE std::map<int64_t, svc::NodeState> FakeNodeStore::snapshot() {
    std::lock_guard<std::mutex> lock(mu_);
    return nodes;
}

AOC_FNS_INLINE int FakeNodeStore::save_calls() {
    std::lock_guard<std::mutex> lock(mu_);
    return saves;
}

AOC_FNS_INLINE size_t FakeNodeStore::calls_on(std::thread::id thread) {
    std::lock_guard<std::mutex> lock(mu_);
    size_t n = 0;
    for (const std::thread::id& t : call_threads) n += t == thread ? 1 : 0;
    return n;
}

AOC_FNS_INLINE void FakeNodeStore::apply_parts(svc::NodeState& dst, const svc::NodeState& src, uint32_t parts) {
    if (parts & svc::kNodeCore) {
        dst.election_state = src.election_state;
        dst.phase_started_ms = src.phase_started_ms;
        dst.phase_ends_ms = src.phase_ends_ms;
        dst.first = src.first;
        dst.dues_disabled = src.dues_disabled;
        dst.dues_anchor_ms = src.dues_anchor_ms;
        dst.treasury = src.treasury;
        dst.stocked = src.stocked;
        dst.buy_order_serial = src.buy_order_serial;
        dst.next_upkeep_ms = src.next_upkeep_ms;
        dst.next_income_ms = src.next_income_ms;
        dst.mayor = src.mayor;
        dst.mayor_message = src.mayor_message;
    }
    if (parts & svc::kNodeTaxes) dst.taxes = src.taxes;
    if (parts & svc::kNodeStores) dst.stores = src.stores;
    if (parts & svc::kNodeNews) dst.news = src.news;
    if (parts & svc::kNodeCandidates) dst.candidates = src.candidates;
    if (parts & svc::kNodeBallots) dst.ballots = src.ballots;
    if (parts & svc::kNodeOrders) dst.buy_orders = src.buy_orders;
    if (parts & svc::kNodePlots) dst.plots = src.plots;
    if (parts & svc::kNodeCommissions) {
        dst.commission_hand = src.commission_hand;
        dst.commissions = src.commissions;
    }
}

#undef AOC_FNS_INLINE
#endif

}  // namespace aoc::worldd::tests
