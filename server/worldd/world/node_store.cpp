// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
#include "world/node_store.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>

namespace aoc::worldd::world {

namespace {

constexpr size_t kMaxRanked = 3;            // RankedChoiceVoteCountLimit (the table's CHECK)
constexpr size_t kMaxHand = 64;             // the mayor's hand (nodestate.MaxHand)
constexpr size_t kMaxCommissions = 512;     // the commissions a node keeps (nodestate.MaxCommissions)
constexpr size_t kMaxNewsKept = 32;         // Elections::kMaxNews
constexpr size_t kMaxMessageBytes = 512;
constexpr size_t kMaxNameBytes = 128;
constexpr int32_t kMaxFlat = 1000000;

bool is_id(const std::string& s) {   // 32 lower-case hex digits
    return s.size() == 32 && std::all_of(s.begin(), s.end(), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool is_id_or_empty(const std::string& s) { return s.empty() || is_id(s); }

bool has_nul(const std::string& s) { return s.find('\0') != std::string::npos; }

svc::NodePerson person_of(const ElectionPerson& p) { return svc::NodePerson{p.account, p.character_id, p.name, p.at_ms}; }
ElectionPerson election_person_of(const svc::NodePerson& p) { return ElectionPerson{p.account, p.character_id, p.name, p.at_ms}; }

std::vector<svc::NodeItemQty> qty_rows(const std::map<int64_t, int32_t>& m) {
    std::vector<svc::NodeItemQty> out;
    for (const auto& [item, quantity] : m) out.push_back({item, quantity});
    return out;
}

std::map<int64_t, int32_t> qty_map(const std::vector<svc::NodeItemQty>& rows) {
    std::map<int64_t, int32_t> out;
    for (const svc::NodeItemQty& r : rows) out[r.item] = r.quantity;
    return out;
}

}  // namespace

svc::NodeState to_node_state(int64_t node, const NodeElection& e, int64_t version) {
    svc::NodeState s;
    s.node = node;
    s.version = version;
    s.election_state = static_cast<int32_t>(e.state);
    s.phase_started_ms = e.phase_started_ms;
    s.phase_ends_ms = e.phase_ends_ms;
    s.first = e.first;
    s.dues_disabled = e.dues_disabled;
    s.dues_anchor_ms = e.dues_anchor_ms;
    s.treasury = e.treasury;
    s.stocked = e.stocked;
    s.buy_order_serial = e.buy_orders.serial;
    s.next_upkeep_ms = e.buildings.next_upkeep_ms;
    s.next_income_ms = e.buildings.next_income_ms;
    s.mayor = person_of(e.mayor);
    s.mayor_message = e.mayor_message;
    for (const ElectionPerson& c : e.candidates) s.candidates.push_back(person_of(c));
    for (const auto& [account, ranked] : e.votes) {
        svc::NodeBallot b;
        const auto voter = e.voters.find(account);
        b.voter = voter != e.voters.end() ? person_of(voter->second) : svc::NodePerson{account, "", "", 0};
        b.voter.account = account;
        b.ranked = ranked;
        s.ballots.push_back(std::move(b));
    }
    for (const auto& [account, c] : e.citizens) s.citizens.push_back(person_of(c));
    std::sort(s.citizens.begin(), s.citizens.end(), [](const svc::NodePerson& a, const svc::NodePerson& b) {   // (the service's order: by when they joined, then by account)
        return a.at_ms != b.at_ms ? a.at_ms < b.at_ms : a.account < b.account;
    });
    for (const auto& [tag, rate] : e.taxes) s.taxes.push_back({tag, rate.percent, rate.flat});
    for (const NodeNews& w : e.news) s.news.push_back({w.type, w.at_ms, w.mayor, w.plot, w.building, w.commission, w.building_state});
    for (const auto& [item, quantity] : e.stored) s.stores.push_back({item, quantity});
    for (const NodeBuyOrder& o : e.buy_orders.active) {
        svc::NodeBuyOrderRow r;
        r.guid = {o.guid.a, o.guid.b, o.guid.c, o.guid.d};
        r.commodity = o.commodity;
        r.recipe = o.recipe;
        r.reward = o.reward;
        r.created_ms = o.created_ms;
        r.expires_ms = o.expires_ms;
        r.contribution_limit = o.contribution_limit;
        r.requested = o.requested;
        r.fulfilled = o.fulfilled;
        r.reward_quantity = o.reward_quantity;
        r.node_cost = o.node_cost;
        for (const auto& [item, per_unit] : o.materials) r.materials.push_back({item, per_unit});
        for (const auto& [character, g] : o.given) r.given.push_back({character, g.units, g.since_ms});
        s.buy_orders.push_back(std::move(r));
    }
    for (const auto& [plot, p] : e.buildings.plots) {
        svc::NodePlotRow r;
        r.plot = plot;
        r.building = p.building;
        r.state = p.state;
        r.phase_started_ms = p.phase_started_ms;
        r.phase_ends_ms = p.phase_ends_ms;
        r.complete_ms = p.complete_ms;
        r.built_ms = p.built_ms;
        r.given = qty_rows(p.given);
        r.ranks = p.ranks;
        r.exp_state = p.exp_state;
        r.exp_type = p.exp_type;
        r.exp_rank = p.exp_rank;
        r.exp_started_ms = p.exp_started_ms;
        r.exp_ends_ms = p.exp_ends_ms;
        r.exp_given = qty_rows(p.exp_given);
        for (const auto& [account, yes] : p.votes) r.votes.push_back({account, yes});
        s.plots.push_back(std::move(r));
    }
    s.commission_hand = {e.mayoral.hand_drawn, e.mayoral.last_reroll_ms, e.mayoral.hand};
    for (const MayoralCommission& c : e.mayoral.commissions) {
        svc::NodeMayoralCommissionRow r;
        r.guid = {c.guid.a, c.guid.b, c.guid.c, c.guid.d};
        r.commission = c.commission;
        r.bought_ms = c.bought_ms;
        r.expires_ms = c.expires_ms;
        r.ended_ms = c.ended_ms;
        r.completed = c.completed;
        r.done.assign(c.done.begin(), c.done.end());   // (a set: sorted)
        s.commissions.push_back(std::move(r));
    }
    return s;
}

NodeElection from_node_state(const svc::NodeState& s) {
    NodeElection e;
    e.state = static_cast<ElectionState>(std::clamp<int32_t>(s.election_state, 0, 4));
    e.phase_started_ms = s.phase_started_ms;
    e.phase_ends_ms = s.phase_ends_ms;
    e.first = s.first;
    e.dues_disabled = s.dues_disabled;
    e.dues_anchor_ms = s.dues_anchor_ms;
    e.treasury = s.treasury;
    e.stocked = s.stocked;
    e.buy_orders.serial = s.buy_order_serial;
    e.buildings.next_upkeep_ms = s.next_upkeep_ms;
    e.buildings.next_income_ms = s.next_income_ms;
    if (s.mayor.account != 0) e.mayor = election_person_of(s.mayor);
    e.mayor_message = s.mayor_message;
    for (const svc::NodePerson& c : s.candidates) e.candidates.push_back(election_person_of(c));
    for (const svc::NodeBallot& b : s.ballots) {
        e.votes[b.voter.account] = b.ranked;
        e.voters[b.voter.account] = election_person_of(b.voter);
    }
    for (const svc::NodePerson& c : s.citizens) {
        if (c.account != 0) e.citizens[c.account] = election_person_of(c);
    }
    for (const svc::NodeTaxRate& t : s.taxes) e.taxes[t.tag] = TaxOverride{t.percent, t.flat};
    for (const svc::NodeNewsRow& w : s.news) {
        e.news.push_back(NodeNews{static_cast<uint8_t>(w.type), w.at_ms, w.mayor, w.plot, w.building, w.commission, static_cast<uint8_t>(w.building_state)});
    }
    for (const svc::NodeStoreRow& r : s.stores) e.stored[r.item] = r.quantity;
    for (const svc::NodeBuyOrderRow& r : s.buy_orders) {
        NodeBuyOrder o;
        o.guid = MayorGuid{r.guid[0], r.guid[1], r.guid[2], r.guid[3]};
        o.commodity = r.commodity;
        o.recipe = r.recipe;
        o.reward = r.reward;
        o.created_ms = r.created_ms;
        o.expires_ms = r.expires_ms;
        o.contribution_limit = r.contribution_limit;
        o.requested = r.requested;
        o.fulfilled = r.fulfilled;
        o.reward_quantity = r.reward_quantity;
        o.node_cost = r.node_cost;
        for (const svc::NodeOrderMaterial& m : r.materials) o.materials.emplace_back(m.item, m.per_unit);
        for (const svc::NodeOrderGiven& g : r.given) o.given[g.character_id] = BuyOrderGiven{g.units, g.since_ms};
        e.buy_orders.active.push_back(std::move(o));
    }
    for (const svc::NodePlotRow& r : s.plots) {
        PlotState p;
        p.building = r.building;
        p.state = static_cast<uint8_t>(r.state);
        p.phase_started_ms = r.phase_started_ms;
        p.phase_ends_ms = r.phase_ends_ms;
        p.complete_ms = r.complete_ms;
        p.built_ms = r.built_ms;
        p.given = qty_map(r.given);
        p.ranks = r.ranks;
        p.exp_state = static_cast<uint8_t>(r.exp_state);
        p.exp_type = static_cast<uint8_t>(r.exp_type);
        p.exp_rank = r.exp_rank;
        p.exp_started_ms = r.exp_started_ms;
        p.exp_ends_ms = r.exp_ends_ms;
        p.exp_given = qty_map(r.exp_given);
        for (const svc::NodePlotVote& v : r.votes) p.votes[v.account] = v.yes;
        e.buildings.plots[r.plot] = std::move(p);
    }
    e.mayoral.hand_drawn = s.commission_hand.drawn;
    e.mayoral.last_reroll_ms = s.commission_hand.last_reroll_ms;
    e.mayoral.hand = s.commission_hand.hand;
    for (const svc::NodeMayoralCommissionRow& r : s.commissions) {
        MayoralCommission c;
        c.guid = MayorGuid{r.guid[0], r.guid[1], r.guid[2], r.guid[3]};
        c.commission = r.commission;
        c.bought_ms = r.bought_ms;
        c.expires_ms = r.expires_ms;
        c.ended_ms = r.ended_ms;
        c.completed = r.completed;
        c.done.insert(r.done.begin(), r.done.end());
        e.mayoral.commissions.push_back(std::move(c));
    }
    return e;
}

uint32_t changed_parts(const NodeElection& before, const NodeElection& after) {
    uint32_t parts = 0;
    if (before.state != after.state || before.phase_started_ms != after.phase_started_ms || before.phase_ends_ms != after.phase_ends_ms || before.first != after.first ||
        before.dues_disabled != after.dues_disabled || before.dues_anchor_ms != after.dues_anchor_ms || before.treasury != after.treasury || before.stocked != after.stocked ||
        before.buy_orders.serial != after.buy_orders.serial || before.buildings.next_upkeep_ms != after.buildings.next_upkeep_ms ||
        before.buildings.next_income_ms != after.buildings.next_income_ms || !(before.mayor == after.mayor) || before.mayor_message != after.mayor_message) {
        parts |= svc::kNodeCore;
    }
    if (!(before.taxes == after.taxes)) parts |= svc::kNodeTaxes;
    if (!(before.stored == after.stored)) parts |= svc::kNodeStores;
    if (!(before.news == after.news)) parts |= svc::kNodeNews;
    if (!(before.candidates == after.candidates)) parts |= svc::kNodeCandidates;
    if (!(before.votes == after.votes) || !(before.voters == after.voters)) parts |= svc::kNodeBallots;
    if (!(before.buy_orders.active == after.buy_orders.active)) parts |= svc::kNodeOrders;
    if (!(before.buildings.plots == after.buildings.plots)) parts |= svc::kNodePlots;
    if (!(before.mayoral == after.mayoral)) parts |= svc::kNodeCommissions;
    return parts;
}

void copy_parts(NodeElection& dst, const NodeElection& src, uint32_t parts) {
    if (parts & svc::kNodeCore) {
        dst.state = src.state;
        dst.phase_started_ms = src.phase_started_ms;
        dst.phase_ends_ms = src.phase_ends_ms;
        dst.first = src.first;
        dst.dues_disabled = src.dues_disabled;
        dst.dues_anchor_ms = src.dues_anchor_ms;
        dst.treasury = src.treasury;
        dst.stocked = src.stocked;
        dst.buy_orders.serial = src.buy_orders.serial;
        dst.buildings.next_upkeep_ms = src.buildings.next_upkeep_ms;
        dst.buildings.next_income_ms = src.buildings.next_income_ms;
        dst.mayor = src.mayor;
        dst.mayor_message = src.mayor_message;
    }
    if (parts & svc::kNodeTaxes) dst.taxes = src.taxes;
    if (parts & svc::kNodeStores) dst.stored = src.stored;
    if (parts & svc::kNodeNews) dst.news = src.news;
    if (parts & svc::kNodeCandidates) dst.candidates = src.candidates;
    if (parts & svc::kNodeBallots) {
        dst.votes = src.votes;
        dst.voters = src.voters;
    }
    if (parts & svc::kNodeOrders) dst.buy_orders.active = src.buy_orders.active;
    if (parts & svc::kNodePlots) dst.buildings.plots = src.buildings.plots;
    if (parts & svc::kNodeCommissions) dst.mayoral = src.mayoral;
}

uint32_t apply_stored_parts(NodeElection& live, const NodeElection& before, const NodeElection& after, uint32_t parts) {
    const uint32_t meanwhile = changed_parts(before, live) & parts;
    const int64_t live_treasury = live.treasury;
    const std::map<int64_t, int32_t> live_stored = live.stored;
    copy_parts(live, after, parts);
    if (meanwhile & svc::kNodeCore) live.treasury = std::max<int64_t>(0, live_treasury + (after.treasury - before.treasury));
    if (meanwhile & svc::kNodeStores) {
        std::map<int64_t, int32_t> merged = live_stored;
        for (const auto& [item, quantity] : after.stored) {
            const auto was = before.stored.find(item);
            merged[item] = static_cast<int32_t>(std::clamp<int64_t>(int64_t{merged[item]} + quantity - (was == before.stored.end() ? 0 : was->second), 0, INT32_MAX));
        }
        for (const auto& [item, quantity] : before.stored) {
            if (after.stored.count(item) == 0) merged[item] = static_cast<int32_t>(std::clamp<int64_t>(int64_t{merged[item]} - quantity, 0, INT32_MAX));   // (the change used it up)
        }
        for (auto it = merged.begin(); it != merged.end();) it = it->second <= 0 ? merged.erase(it) : std::next(it);
        live.stored = std::move(merged);
    }
    return meanwhile;
}

namespace {

/// Counts a change and keeps going.
struct Tally {
    size_t n = 0;
    void operator++() { ++n; }
};

template <class T, class Pred>
void erase_if_counted(std::vector<T>& v, Pred bad, Tally& t) {
    const size_t before = v.size();
    v.erase(std::remove_if(v.begin(), v.end(), bad), v.end());
    t.n += before - v.size();
}

void clamp_counted(int64_t& v, int64_t lo, int64_t hi, Tally& t) {
    const int64_t c = std::clamp(v, lo, hi);
    if (c != v) {
        v = c;
        ++t;
    }
}

void clamp_counted32(int32_t& v, int32_t lo, int32_t hi, Tally& t) {
    const int32_t c = std::clamp(v, lo, hi);
    if (c != v) {
        v = c;
        ++t;
    }
}

void clean_person(svc::NodePerson& p, Tally& t) {
    if (!is_id_or_empty(p.character_id) || has_nul(p.character_id)) {
        p.character_id.clear();
        ++t;
    }
    if (p.name.size() > kMaxNameBytes || has_nul(p.name)) {
        p.name.resize(std::min(p.name.size(), kMaxNameBytes));
        p.name.erase(std::remove(p.name.begin(), p.name.end(), '\0'), p.name.end());
        ++t;
    }
    clamp_counted(p.at_ms, 0, INT64_MAX, t);
}

}  // namespace

size_t sanitize(svc::NodeState& s) {
    Tally t;
    clamp_counted32(s.election_state, 0, 4, t);
    clamp_counted(s.phase_started_ms, 0, INT64_MAX, t);
    clamp_counted(s.phase_ends_ms, 0, INT64_MAX, t);
    clamp_counted(s.dues_anchor_ms, 0, INT64_MAX, t);
    clamp_counted(s.treasury, 0, INT64_MAX, t);
    clamp_counted(s.next_upkeep_ms, 0, INT64_MAX, t);
    clamp_counted(s.next_income_ms, 0, INT64_MAX, t);
    if (s.buy_order_serial > static_cast<uint64_t>(INT64_MAX)) {
        s.buy_order_serial = static_cast<uint64_t>(INT64_MAX);
        ++t;
    }
    if (s.mayor.account <= 0) {
        if (s.mayor.account != 0 || !s.mayor.character_id.empty() || !s.mayor.name.empty() || s.mayor.at_ms != 0) ++t;
        s.mayor = svc::NodePerson{};
    } else {
        clean_person(s.mayor, t);
    }
    if (s.mayor_message.size() > kMaxMessageBytes || has_nul(s.mayor_message)) {
        s.mayor_message.resize(std::min(s.mayor_message.size(), kMaxMessageBytes));
        s.mayor_message.erase(std::remove(s.mayor_message.begin(), s.mayor_message.end(), '\0'), s.mayor_message.end());
        ++t;
    }
    // the candidates: an account stands once
    {
        std::set<int64_t> seen;
        erase_if_counted(s.candidates, [&](const svc::NodePerson& p) { return p.account <= 0 || !seen.insert(p.account).second; }, t);
        for (svc::NodePerson& p : s.candidates) clean_person(p, t);
    }
    // the ballots: an account votes once, for one to three candidates
    {
        std::set<int64_t> seen;
        erase_if_counted(s.ballots, [&](const svc::NodeBallot& b) { return b.voter.account <= 0 || !seen.insert(b.voter.account).second; }, t);
        for (svc::NodeBallot& b : s.ballots) {
            clean_person(b.voter, t);
            const size_t before = b.ranked.size();
            b.ranked.erase(std::remove_if(b.ranked.begin(), b.ranked.end(), [](const std::string& id) { return !is_id(id); }), b.ranked.end());
            if (b.ranked.size() > kMaxRanked) b.ranked.resize(kMaxRanked);
            t.n += before - b.ranked.size();
        }
        erase_if_counted(s.ballots, [](const svc::NodeBallot& b) { return b.ranked.empty(); }, t);
    }
    // the taxes: a NodeTax tag, a fraction of the price, a flat amount in range, once
    {
        std::set<std::string> seen;
        erase_if_counted(s.taxes, [&](const svc::NodeTaxRate& r) {
            return r.tag.rfind("NodeTax", 0) != 0 || r.tag.size() > 200 || has_nul(r.tag) || !seen.insert(r.tag).second;
        }, t);
        for (svc::NodeTaxRate& r : s.taxes) {
            const float p = std::isnan(r.percent) ? 0.0f : std::clamp(r.percent, 0.0f, 1.0f);
            if (!(p == r.percent)) {
                r.percent = p;
                ++t;
            }
            clamp_counted32(r.flat, 0, kMaxFlat, t);
        }
    }
    // the news: the newest 32
    if (s.news.size() > kMaxNewsKept) {
        t.n += s.news.size() - kMaxNewsKept;
        s.news.erase(s.news.begin(), s.news.begin() + static_cast<std::ptrdiff_t>(s.news.size() - kMaxNewsKept));
    }
    for (svc::NodeNewsRow& w : s.news) {
        clamp_counted32(w.type, 0, 255, t);
        clamp_counted32(w.building_state, 0, 255, t);
        clamp_counted(w.at_ms, 0, INT64_MAX, t);
        if (w.mayor.size() > kMaxNameBytes || has_nul(w.mayor)) {
            w.mayor.resize(std::min(w.mayor.size(), kMaxNameBytes));
            w.mayor.erase(std::remove(w.mayor.begin(), w.mayor.end(), '\0'), w.mayor.end());
            ++t;
        }
    }
    // the stores: an item with something of it
    {
        std::set<int64_t> seen;
        erase_if_counted(s.stores, [&](const svc::NodeStoreRow& r) { return r.item == 0 || r.quantity <= 0 || !seen.insert(r.item).second; }, t);
    }
    // the buy orders: a guid, a recipe, a request, what was delivered within it
    {
        std::set<std::array<uint32_t, 4>> seen;
        erase_if_counted(s.buy_orders, [&](const svc::NodeBuyOrderRow& r) { return r.guid == std::array<uint32_t, 4>{} || r.recipe == 0 || r.requested <= 0 || !seen.insert(r.guid).second; }, t);
        for (svc::NodeBuyOrderRow& r : s.buy_orders) {
            clamp_counted32(r.fulfilled, 0, r.requested, t);
            clamp_counted32(r.contribution_limit, 0, INT32_MAX, t);
            clamp_counted32(r.reward_quantity, 0, INT32_MAX, t);
            clamp_counted(r.created_ms, 0, INT64_MAX, t);
            clamp_counted(r.expires_ms, 0, INT64_MAX, t);
            clamp_counted(r.node_cost, 0, INT64_MAX, t);
            erase_if_counted(r.materials, [](const svc::NodeOrderMaterial& m) { return m.item == 0 || m.per_unit <= 0; }, t);
            std::set<std::string> gave;
            erase_if_counted(r.given, [&](const svc::NodeOrderGiven& g) { return !is_id(g.character_id) || g.units < 0 || g.since_ms < 0 || !gave.insert(g.character_id).second; }, t);
        }
    }
    // the plots
    {
        std::set<int64_t> seen;
        erase_if_counted(s.plots, [&](const svc::NodePlotRow& r) { return r.plot == 0 || !seen.insert(r.plot).second; }, t);
        for (svc::NodePlotRow& r : s.plots) {
            clamp_counted32(r.state, 0, 7, t);
            clamp_counted32(r.exp_state, 0, 10, t);
            clamp_counted32(r.exp_type, 0, 2, t);
            for (int64_t* v : {&r.phase_started_ms, &r.phase_ends_ms, &r.complete_ms, &r.built_ms, &r.exp_started_ms, &r.exp_ends_ms}) clamp_counted(*v, 0, INT64_MAX, t);
            for (std::vector<svc::NodeItemQty>* list : {&r.given, &r.exp_given}) {
                erase_if_counted(*list, [](const svc::NodeItemQty& q) { return q.item == 0 || q.quantity < 0; }, t);
            }
            std::set<int64_t> voted;
            erase_if_counted(r.votes, [&](const svc::NodePlotVote& v) { return v.account <= 0 || !voted.insert(v.account).second; }, t);
        }
    }
    // the mayor's commissions: a hand of at most 64 records, each once; a commission with a guid, a record and times, once; who handed it in, by character id, once
    {
        std::set<int64_t> in_hand;
        erase_if_counted(s.commission_hand.hand, [&](int64_t record) { return record == 0 || !in_hand.insert(record).second; }, t);
        if (s.commission_hand.hand.size() > kMaxHand) {
            t.n += s.commission_hand.hand.size() - kMaxHand;
            s.commission_hand.hand.resize(kMaxHand);
        }
        clamp_counted(s.commission_hand.last_reroll_ms, 0, INT64_MAX, t);
        std::set<std::array<uint32_t, 4>> seen;
        erase_if_counted(s.commissions, [&](const svc::NodeMayoralCommissionRow& r) { return r.guid == std::array<uint32_t, 4>{} || r.commission == 0 || !seen.insert(r.guid).second; }, t);
        if (s.commissions.size() > kMaxCommissions) {
            t.n += s.commissions.size() - kMaxCommissions;
            s.commissions.erase(s.commissions.begin(), s.commissions.begin() + static_cast<std::ptrdiff_t>(s.commissions.size() - kMaxCommissions));   // (the oldest bought go)
        }
        for (svc::NodeMayoralCommissionRow& r : s.commissions) {
            clamp_counted(r.bought_ms, 0, INT64_MAX, t);
            clamp_counted(r.expires_ms, 0, INT64_MAX, t);
            clamp_counted(r.ended_ms, 0, INT64_MAX, t);
            if (r.completed && r.ended_ms == 0) {
                r.completed = false;
                ++t;
            }
            std::set<std::string> gave;
            erase_if_counted(r.done, [&](const std::string& id) { return !is_id(id) || !gave.insert(id).second; }, t);
        }
    }
    return t.n;
}

std::optional<std::vector<svc::NodeState>> import_file_nodes(const std::string& path, const ElectionRules& rules, const std::function<void(Elections&)>& prune,
                                                              std::string& error, size_t* dropped) {
    error.clear();
    if (dropped) *dropped = 0;
    if (path.empty()) return std::nullopt;
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return std::nullopt;
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    in.close();
    Elections file(rules);
    if (!file.from_json(text, error)) {
        // moved aside, so that it is not tried again at every start and nothing it holds is lost
        const int64_t unix_s = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const std::string aside = path + ".unreadable-" + std::to_string(unix_s);
        std::error_code moved;
        std::filesystem::rename(path, aside, moved);
        if (moved) {
            spdlog::error("[nodes] the elections file {} does not read ({}) and cannot be moved aside ({}): it is left where it is, and no node is imported from it", path, error, moved.message());
        } else {
            spdlog::error("[nodes] the elections file {} does not read ({}): it is kept as {}, and no node is imported from it", path, error, aside);
        }
        return std::vector<svc::NodeState>{};
    }
    if (prune) prune(file);
    std::vector<svc::NodeState> out;
    size_t left_out = 0;
    for (const auto& [node, e] : file.all()) {
        if (node == 0) continue;
        svc::NodeState s = to_node_state(node, e, 0);
        s.citizens.clear();   // (the account citizenship holds them)
        left_out += sanitize(s);
        out.push_back(std::move(s));
    }
    if (dropped) *dropped = left_out;
    return out;
}

}  // namespace aoc::worldd::world
