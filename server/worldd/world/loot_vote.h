// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/loot_vote.h  (social: the vote on a change of a group's loot rules)
//
//  The leader proposes new rules and every other member is asked; the leader counts as a yes.  It passes as soon as the yes votes reach 80% of the members, rounded up
//  (2 of 2, 3 of 3, 4 of 4, 4 of 5, 7 of 8, 32 of 40: GroupConstants' ratio 0.8, rounded up so that a small group has to agree whole), and it fails as soon as it cannot
//  reach that any more, or when the game's vote window (120 s, which declines by itself) and some air have run out: 125 s after it started.
//
//  An answer counts once for each member who was asked and only when it names exactly the rules that are being voted on; a member who was not asked (he joined
//  later) has no vote and does not count; a member who leaves is taken out and the count is made again.  Alone in the group the proposal passes at once.
//
//  Plain values only (character GUIDs, the clock), so a vote can be held inside a group and goes with it; nothing here sends anything or reads a clock.
// ============================================================================
#pragma once

#include "world/group_loot.h"

#include <cstdint>
#include <vector>

namespace aoc::worldd::group_loot {

/// The seconds a vote runs: the game's own 120 s of the vote window, from its data, and some air.
inline constexpr double kVoteSeconds = 125.0;

class Vote {
public:
    enum class Outcome : uint8_t { Running, Passed, Failed };

    /// A vote on `proposed` that `leader` started at `now` (the world's clock); `asked` are the other members.
    Vote(const Rules& proposed, const Guid& leader, std::vector<Guid> asked, double now);

    const Rules& proposed() const { return proposed_; }
    const Guid&  leader() const { return leader_; }
    double       started() const { return started_; }
    /// The members who were asked and are still in the group.
    std::vector<Guid> asked() const;

    /// The members counted: the leader and those asked.
    size_t members() const { return 1 + answers_.size(); }
    /// The yes votes that make it pass: 80% of the members, rounded up.
    size_t needed() const { return (members() * 4 + 4) / 5; }
    size_t yes() const;
    size_t no() const;
    size_t waiting() const;

    /// Where the vote stands now (a vote that has ended keeps its outcome).
    Outcome outcome() const { return outcome_; }

    /// `who` answered with `rules`: counted only for a member who was asked, who has not answered, and with exactly the proposed rules.  `counted` says whether it was.
    struct Answered {
        bool    counted = false;
        Outcome outcome = Outcome::Running;
    };
    Answered answer(const Guid& who, bool yes, const Rules& rules);

    /// `who` left the group: taken out, the count made again.
    Outcome member_left(const Guid& who);

    /// The clock reached `now`: the vote fails when kVoteSeconds have passed.
    Outcome tick(double now);

private:
    struct Answer {
        Guid guid{};
        int  said = 0;   // 0 not yet, 1 yes, 2 no
    };
    void settle();

    Rules               proposed_;
    Guid                leader_{};
    double              started_ = 0;
    std::vector<Answer> answers_;   // the members who were asked
    Outcome             outcome_ = Outcome::Running;
};

}  // namespace aoc::worldd::group_loot
