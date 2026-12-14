// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/loot_vote.cpp: the vote on a change of a group's loot rules (see world/loot_vote.h)
// ============================================================================
#include "world/loot_vote.h"

#include <algorithm>

namespace aoc::worldd::group_loot {

Vote::Vote(const Rules& proposed, const Guid& leader, std::vector<Guid> asked, double now) : proposed_(proposed), leader_(leader), started_(now) {
    for (const Guid& g : asked) {
        const bool known = g == leader_ || std::any_of(answers_.begin(), answers_.end(), [&](const Answer& a) { return a.guid == g; });
        if (!known) answers_.push_back({g, 0});
    }
    settle();
}

std::vector<Guid> Vote::asked() const {
    std::vector<Guid> out;
    for (const Answer& a : answers_) out.push_back(a.guid);
    return out;
}

size_t Vote::yes() const { return 1 + static_cast<size_t>(std::count_if(answers_.begin(), answers_.end(), [](const Answer& a) { return a.said == 1; })); }   // (the leader's)
size_t Vote::no() const { return static_cast<size_t>(std::count_if(answers_.begin(), answers_.end(), [](const Answer& a) { return a.said == 2; })); }
size_t Vote::waiting() const { return static_cast<size_t>(std::count_if(answers_.begin(), answers_.end(), [](const Answer& a) { return a.said == 0; })); }

void Vote::settle() {
    if (outcome_ != Outcome::Running) return;   // a vote that ended keeps what it came to
    const size_t need = needed();
    if (yes() >= need) outcome_ = Outcome::Passed;
    else if (yes() + waiting() < need) outcome_ = Outcome::Failed;   // it cannot reach it any more
}

Vote::Answered Vote::answer(const Guid& who, bool yes, const Rules& rules) {
    Answered result;
    result.outcome = outcome_;
    if (outcome_ != Outcome::Running || !(rules == proposed_)) return result;
    const auto at = std::find_if(answers_.begin(), answers_.end(), [&](const Answer& a) { return a.guid == who; });
    if (at == answers_.end() || at->said != 0) return result;   // not asked, or answered already: the first answer stands
    at->said = yes ? 1 : 2;
    result.counted = true;
    settle();
    result.outcome = outcome_;
    return result;
}

Vote::Outcome Vote::member_left(const Guid& who) {
    if (outcome_ != Outcome::Running) return outcome_;
    answers_.erase(std::remove_if(answers_.begin(), answers_.end(), [&](const Answer& a) { return a.guid == who; }), answers_.end());
    settle();
    return outcome_;
}

Vote::Outcome Vote::tick(double now) {
    if (outcome_ == Outcome::Running && now >= started_ + kVoteSeconds) outcome_ = Outcome::Failed;
    return outcome_;
}

}  // namespace aoc::worldd::group_loot
