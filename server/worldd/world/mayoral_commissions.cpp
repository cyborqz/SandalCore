// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/mayoral_commissions.cpp: see mayoral_commissions.h
// ============================================================================
#include "world/mayoral_commissions.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdio>

namespace aoc::worldd::world {

namespace {

struct Db {
    sqlite3* db = nullptr;
    ~Db() {
        if (db) sqlite3_close(db);
    }
};

struct Stmt {
    sqlite3_stmt* s = nullptr;
    ~Stmt() {
        if (s) sqlite3_finalize(s);
    }
};

std::string text_of(sqlite3_stmt* st, int col) {
    const unsigned char* t = sqlite3_column_text(st, col);
    return t ? reinterpret_cast<const char*>(t) : "";
}

}  // namespace

std::optional<MayoralData> MayoralData::load(const std::string& path, std::string& error) {
    Db db;
    if (sqlite3_open_v2(path.c_str(), &db.db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        error = "cannot open " + path + ": " + (db.db ? sqlite3_errmsg(db.db) : "out of memory");
        return std::nullopt;
    }
    MayoralData out;
    {
        Stmt st;
        if (sqlite3_prepare_v2(db.db,
                               "SELECT m.guid, m.name, m.region, m.kind, m.level, m.money_cost, m.completion_count, m.cooldown_ms, m.expiration_ms, m.reputation, m.currency_expr, m.reward_id, "
                               "c.quest_guid, c.disabled FROM commission_mayoral m JOIN commission c ON c.guid = m.guid ORDER BY m.guid",
                               -1, &st.s, nullptr) != SQLITE_OK) {
            error = path + " has no commission_mayoral table (" + sqlite3_errmsg(db.db) + "): rebuild it with this checkout's contentc";
            return std::nullopt;
        }
        while (sqlite3_step(st.s) == SQLITE_ROW) {
            MayoralRecord r;
            r.guid = sqlite3_column_int64(st.s, 0);
            r.name = text_of(st.s, 1);
            r.region = text_of(st.s, 2);
            r.kind = text_of(st.s, 3);
            r.level = sqlite3_column_int64(st.s, 4);
            r.money_cost = sqlite3_column_int64(st.s, 5);
            r.completion_count = sqlite3_column_int64(st.s, 6);
            r.cooldown_ms = sqlite3_column_int64(st.s, 7);
            r.expiration_ms = sqlite3_column_int64(st.s, 8);
            r.reputation = sqlite3_column_int64(st.s, 9);
            r.currency_expr = sqlite3_column_int64(st.s, 10);
            r.reward_id = sqlite3_column_int64(st.s, 11);
            r.twin = sqlite3_column_int64(st.s, 12);
            r.disabled = sqlite3_column_int64(st.s, 13) != 0;
            out.records[r.guid] = std::move(r);
        }
    }
    {
        // the node's base modification (Verra_NodeBase_L3) gives the hand's and the active list's sizes; the other modifications of the table add relics' slots, which are not asked here
        Stmt st;
        if (sqlite3_prepare_v2(db.db, "SELECT max(commission_hand_slots), max(commission_slots) FROM node_modification WHERE name LIKE 'Verra_NodeBase_L%'", -1, &st.s, nullptr) == SQLITE_OK &&
            sqlite3_step(st.s) == SQLITE_ROW) {
            const int hand = sqlite3_column_int(st.s, 0), slots = sqlite3_column_int(st.s, 1);
            if (hand > 0) out.hand_slots = hand;
            if (slots > 0) out.commission_slots = slots;
        }
    }
    return out;
}

std::string region_of_node(const std::string& name) {
    const size_t a = name.find('_');
    if (a == std::string::npos) return {};
    const size_t b = name.find('_', a + 1);
    if (b == std::string::npos) return {};
    return name.substr(a + 1, b - a - 1);
}

namespace mayoral {

std::string guid_hex(const MayorGuid& g) {
    char buf[40];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", g.a, g.b, g.c, g.d);
    return buf;
}

size_t running(const NodeMayoral& n) {
    return static_cast<size_t>(std::count_if(n.commissions.begin(), n.commissions.end(), [](const MayoralCommission& c) { return c.ended_ms == 0; }));
}

const MayoralCommission* find(const NodeMayoral& n, const MayorGuid& g) {
    for (const MayoralCommission& c : n.commissions) {
        if (c.guid == g) return &c;
    }
    return nullptr;
}

bool is_running(const NodeMayoral& n, int64_t record) {
    return std::any_of(n.commissions.begin(), n.commissions.end(), [&](const MayoralCommission& c) { return c.commission == record && c.ended_ms == 0; });
}

bool is_cooling(const NodeMayoral& n, const MayoralData& d, int64_t record, int64_t now_ms, int64_t* until) {
    const MayoralRecord* r = d.find(record);
    if (!r) return false;
    bool cooling = false;
    int64_t latest = 0;
    for (const MayoralCommission& c : n.commissions) {
        if (c.commission != record || c.ended_ms == 0) continue;
        const int64_t end = c.ended_ms + r->cooldown_ms;
        if (end > now_ms && end > latest) {
            latest = end;
            cooling = true;
        }
    }
    if (cooling && until) *until = latest;
    return cooling;
}

std::vector<int64_t> pool(const NodeMayoral& n, const MayoralData& d, const std::string& region, int64_t now_ms, const std::function<bool(const MayoralRecord&)>& usable) {
    std::vector<int64_t> out;
    if (region.empty()) return out;
    for (const auto& [guid, r] : d.records) {   // (by guid)
        if (r.war() || r.twin == 0) continue;   // (the record's own switch is not read: retail's hands hold records it has off; the twin quest's switch is `usable`)
        if (r.region != region) continue;   // (the two records of region ANY are a template and a test record: no node's)
        if (usable && !usable(r)) continue;
        if (is_running(n, guid) || is_cooling(n, d, guid, now_ms)) continue;
        out.push_back(guid);
    }
    return out;
}

void draw_hand(NodeMayoral& n, const MayoralData& d, const std::string& region, int64_t now_ms, const std::function<bool(const MayoralRecord&)>& usable, MayoralDice& dice) {
    std::vector<int64_t> left = pool(n, d, region, now_ms, usable);
    const size_t want = std::min<size_t>(left.size(), d.hand_slots > 0 ? static_cast<size_t>(d.hand_slots) : 0);
    n.hand.clear();
    for (size_t i = 0; i < want; ++i) {   // a partial Fisher-Yates: the next record is one of the ones not drawn yet, each as likely as another
        const size_t pick = i + static_cast<size_t>(dice.below(left.size() - i));
        std::swap(left[i], left[pick]);
        n.hand.push_back(left[i]);
    }
    n.hand_drawn = true;
    n.last_reroll_ms = now_ms;   // (the time of the draw: the offer refreshes 24 hours after it)
}

int64_t next_refresh_ms(const NodeMayoral& n) { return n.hand_drawn && n.last_reroll_ms != 0 ? n.last_reroll_ms + kRefreshPeriodMs : 0; }

bool refresh_due(const NodeMayoral& n, int64_t now_ms) { return n.hand_drawn && (n.last_reroll_ms == 0 || now_ms >= n.last_reroll_ms + kRefreshPeriodMs); }

bool refresh(NodeMayoral& n, const MayoralData& d, const std::string& region, int64_t now_ms, const std::function<bool(const MayoralRecord&)>& usable, MayoralDice& dice) {
    if (!refresh_due(n, now_ms)) return false;
    draw_hand(n, d, region, now_ms, usable, dice);   // (the commissions bought are not touched; the ones that run are not in the pool)
    return true;
}

const char* buy_name(Buy b) {
    switch (b) {
        case Buy::Ok: return "bought";
        case Buy::UnknownRecord: return "the record is not a commission the mayor can buy";
        case Buy::NotInHand: return "the record is not in the hand";
        case Buy::NoSlot: return "no slot is free";
        case Buy::NoMoney: return "the treasury does not hold the price";
    }
    return "?";
}

Buy buy(NodeMayoral& n, const MayoralData& d, int64_t record, int64_t& treasury, int64_t now_ms, MayoralDice& dice, MayorGuid* made) {
    const MayoralRecord* r = d.find(record);
    if (!r || r->war()) return Buy::UnknownRecord;
    const auto at = std::find(n.hand.begin(), n.hand.end(), record);
    if (at == n.hand.end()) return Buy::NotInHand;
    if (running(n) >= static_cast<size_t>(std::max(0, d.commission_slots))) return Buy::NoSlot;
    if (treasury < r->money_cost) return Buy::NoMoney;
    MayoralCommission c;
    do {   // (a guid is 128 random bits, never zero, and not the guid of a commission the node holds)
        c.guid = MayorGuid{static_cast<uint32_t>(dice.next()), static_cast<uint32_t>(dice.next()), static_cast<uint32_t>(dice.next()), static_cast<uint32_t>(dice.next())};
    } while (c.guid.zero() || find(n, c.guid));
    c.commission = record;
    c.bought_ms = now_ms;
    c.expires_ms = now_ms + r->expiration_ms;
    treasury -= r->money_cost;
    n.hand.erase(at);
    if (made) *made = c.guid;
    n.commissions.push_back(std::move(c));
    return Buy::Ok;
}

std::vector<Ended> sweep(NodeMayoral& n, const MayoralData& d, int64_t now_ms, size_t* forgotten) {
    std::vector<Ended> out;
    for (MayoralCommission& c : n.commissions) {
        if (c.ended_ms != 0) continue;
        const MayoralRecord* r = d.find(c.commission);
        const bool full = r && static_cast<int64_t>(c.done.size()) >= r->completion_count;
        if (c.expires_ms <= now_ms) {
            c.ended_ms = std::max<int64_t>(1, c.expires_ms);   // (it ended when its time ran out)
            c.completed = full;
        } else if (full) {
            c.ended_ms = now_ms;
            c.completed = true;
        } else {
            continue;
        }
        out.push_back(Ended{c.guid, c.commission, c.completed, c.ended_ms});
    }
    size_t gone = 0;
    const auto old = [&](const MayoralCommission& c) { return c.ended_ms != 0 && c.ended_ms + kPastKeepMs <= now_ms; };
    gone += static_cast<size_t>(std::count_if(n.commissions.begin(), n.commissions.end(), old));
    n.commissions.erase(std::remove_if(n.commissions.begin(), n.commissions.end(), old), n.commissions.end());
    // (a commission that finished complete less than kBoonLimitMs ago may still give a node modification: it is never the one that goes, even when the node holds more than kMaxKept)
    const auto gives = [&](const MayoralCommission& c) { return c.completed && c.ended_ms != 0 && c.ended_ms + kBoonLimitMs > now_ms; };
    while (n.commissions.size() > kMaxKept) {   // (the oldest ended one goes first; a running one is never forgotten)
        auto oldest = n.commissions.end();
        for (auto it = n.commissions.begin(); it != n.commissions.end(); ++it) {
            if (it->ended_ms != 0 && !gives(*it) && (oldest == n.commissions.end() || it->ended_ms < oldest->ended_ms)) oldest = it;
        }
        if (oldest == n.commissions.end()) break;
        n.commissions.erase(oldest);
        ++gone;
    }
    if (forgotten) *forgotten = gone;
    return out;
}

const char* take_name(Take t) {
    switch (t) {
        case Take::Ok: return "taken";
        case Take::NoCommission: return "the node holds no such commission";
        case Take::Ended: return "the commission ended";
        case Take::Expired: return "the commission ran out of time";
        case Take::Full: return "the commission has all its hand-ins";
        case Take::AlreadyDone: return "the character handed it in already";
    }
    return "?";
}

Take can_take(const NodeMayoral& n, const MayoralData& d, const MayorGuid& g, const std::string& character, int64_t now_ms) {
    const MayoralCommission* c = find(n, g);
    if (!c) return Take::NoCommission;
    if (c->ended_ms != 0) return Take::Ended;
    if (c->expires_ms <= now_ms) return Take::Expired;
    const MayoralRecord* r = d.find(c->commission);
    if (r && static_cast<int64_t>(c->done.size()) >= r->completion_count) return Take::Full;
    if (c->done.count(character) != 0) return Take::AlreadyDone;
    return Take::Ok;
}

bool count_hand_in(NodeMayoral& n, const MayorGuid& g, const std::string& character) {
    for (MayoralCommission& c : n.commissions) {
        if (c.guid == g) return c.done.insert(character).second;
    }
    return false;
}

}  // namespace mayoral
}  // namespace aoc::worldd::world
