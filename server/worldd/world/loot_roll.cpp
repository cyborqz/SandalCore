// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/loot_roll.cpp: the roll of a group for one stack of a corpse (see world/loot_roll.h)
// ============================================================================
#include "world/loot_roll.h"

#include <algorithm>
#include <memory>
#include <random>

namespace aoc::worldd::loot {

namespace {

/// The numbers a roll can give: 1 to 100.
constexpr int kLowest = 1, kHighest = 100;

bool present(const Roll::InWorld& in_world, const Guid& who) { return !in_world || in_world(who); }

/// Need before Greed.
int rank_of(RollType type) { return type == RollType::Need ? 2 : 1; }

}  // namespace

Roll::Roll(const RollStack& stack, RollMethod method, const Guid& transaction, std::vector<RollMember> asked, double start, double seconds, RollNumbers numbers)
    : stack_(stack), method_(method), transaction_(transaction), start_(start), seconds_(seconds), numbers_(std::move(numbers)) {
    for (RollMember& m : asked) {
        if (entry_of(m.guid)) continue;   // (a member is asked once)
        Entry e;
        e.who = std::move(m);
        entries_.push_back(std::move(e));
    }
}

const Roll::Entry* Roll::entry_of(const Guid& who) const {
    const auto it = std::find_if(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.who.guid == who; });
    return it == entries_.end() ? nullptr : &*it;
}

bool Roll::has_answered(const Guid& who) const {
    const Entry* e = entry_of(who);
    return e && e->answered;
}

size_t Roll::answered_count() const {
    return static_cast<size_t>(std::count_if(entries_.begin(), entries_.end(), [](const Entry& e) { return e.answered; }));
}

bool Roll::number_used(int value) const {
    return std::any_of(entries_.begin(), entries_.end(), [&](const Entry& e) { return e.answered && e.type != RollType::Pass && e.value == value; });
}

int Roll::draw() const {
    const uint32_t raw = numbers_ ? numbers_() : 0u;
    int value = kLowest + static_cast<int>(raw % static_cast<uint32_t>(kHighest - kLowest + 1));
    // a number that was given already: the next free one (a roll has a hundred numbers and a group at most forty members)
    for (int tried = 0; tried < kHighest && number_used(value); ++tried) value = value == kHighest ? kLowest : value + 1;
    return value;
}

Roll::Answer Roll::answer(const Guid& who, const Guid& transaction, const Guid& item, RollType type) {
    Answer a;
    a.type = type;
    if (outcome_) {
        a.why = "the roll is over";
        return a;
    }
    Entry* entry = nullptr;
    for (Entry& e : entries_) {
        if (e.who.guid == who) entry = &e;
    }
    if (!entry) {
        a.why = "he was not asked";
        return a;
    }
    if (entry->answered) {
        a.why = "he answered already";
        return a;
    }
    if (!(transaction == transaction_)) {
        a.why = "it names another roll";
        return a;
    }
    if (!(item == stack_.item_guid)) {
        a.why = "it names another item";
        return a;
    }
    if (type == RollType::Need && method_ == RollMethod::RollOrPass) {
        a.why = "Need is not offered under Roll or Pass";
        return a;
    }
    entry->answered = true;
    entry->type = type;
    entry->value = type == RollType::Pass ? 0 : draw();
    a.counted = true;
    a.value = entry->value;
    return a;
}

RollOutcome Roll::pick(const InWorld& in_world) const {
    RollOutcome out;
    const Entry* best = nullptr;
    for (const Entry& e : entries_) {
        if (!e.answered || e.type == RollType::Pass || !present(in_world, e.who.guid)) continue;   // (a member who is gone cannot win)
        if (!best || rank_of(e.type) > rank_of(best->type) || (rank_of(e.type) == rank_of(best->type) && e.value > best->value)) best = &e;
    }
    if (best) {
        out.won = true;
        out.winner = best->who.guid;
        out.winner_name = best->who.name;
        out.type = best->type;
        out.value = best->value;
    }
    return out;
}

std::optional<RollOutcome> Roll::finish(double now, const InWorld& in_world) {
    if (outcome_) return outcome_;
    if (now < deadline()) {
        for (const Entry& e : entries_) {
            if (!e.answered && present(in_world, e.who.guid)) return std::nullopt;   // somebody who is here has still to choose
        }
    }
    outcome_ = pick(in_world);
    return outcome_;
}

// ---- the open rolls of a world ----------------------------------------------------------------------------------------------------

Roll& RollBook::add(Roll roll) {
    rolls_.push_back(std::move(roll));
    return rolls_.back();
}

Roll* RollBook::find(uint64_t corpse, size_t slot) {
    for (Roll& r : rolls_) {
        if (r.stack().corpse == corpse && r.stack().slot == slot) return &r;
    }
    return nullptr;
}

const Roll* RollBook::find(uint64_t corpse, size_t slot) const {
    for (const Roll& r : rolls_) {
        if (r.stack().corpse == corpse && r.stack().slot == slot) return &r;
    }
    return nullptr;
}

Roll* RollBook::find_transaction(const Guid& transaction) {
    for (Roll& r : rolls_) {
        if (r.transaction() == transaction) return &r;
    }
    return nullptr;
}

bool RollBook::open_on(uint64_t corpse) const {
    return std::any_of(rolls_.begin(), rolls_.end(), [&](const Roll& r) { return r.stack().corpse == corpse; });
}

std::vector<std::pair<uint64_t, size_t>> RollBook::keys() const {
    std::vector<std::pair<uint64_t, size_t>> out;
    out.reserve(rolls_.size());
    for (const Roll& r : rolls_) out.emplace_back(r.stack().corpse, r.stack().slot);
    return out;
}

void RollBook::erase(uint64_t corpse, size_t slot) {
    rolls_.erase(std::remove_if(rolls_.begin(), rolls_.end(), [&](const Roll& r) { return r.stack().corpse == corpse && r.stack().slot == slot; }), rolls_.end());
}

std::vector<RollStack> RollBook::expire(double now) {
    std::vector<RollStack> gone;
    for (auto it = rolls_.begin(); it != rolls_.end();) {
        if (now >= it->deadline() + kRollStaleSeconds) {
            gone.push_back(it->stack());
            it = rolls_.erase(it);
        } else {
            ++it;
        }
    }
    return gone;
}

Guid RollBook::next_transaction() {
    uint64_t s = ++serial_ * 0x9E3779B97F4A7C15ull + 0x2545F4914F6CDD1Dull;
    const auto next = [&s]() {
        s += 0x9E3779B97F4A7C15ull;
        uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    };
    const uint64_t a = next(), b = next();
    return Guid{static_cast<uint32_t>(a), static_cast<uint32_t>(a >> 32), static_cast<uint32_t>(b), static_cast<uint32_t>(b >> 32) | 1u};   // (never the zero guid)
}

RollNumbers RollBook::numbers() {
    if (!numbers_) {
        // a random engine of the book's own, seeded from the machine's entropy: a number nobody can know before it is drawn
        std::random_device entropy;
        std::seed_seq seed{entropy(), entropy(), entropy(), entropy()};
        auto engine = std::make_shared<std::mt19937_64>(seed);
        numbers_ = [engine]() { return static_cast<uint32_t>((*engine)() >> 32); };
    }
    return numbers_;
}

}  // namespace aoc::worldd::loot
