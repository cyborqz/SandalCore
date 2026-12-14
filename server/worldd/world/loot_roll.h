// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/loot_roll.h  (social: the roll of a group for one stack of a corpse)
//
//  A party member clicks an Uncommon or better item on a corpse, every member who shares the corpse is asked to Need, Greed or Pass, and the highest number wins.  This unit holds one
//  such roll and nothing else: values in, values out, no session, no group, no corpse and no pointer to any of them.  The people in it are character GUIDs and the names they had when
//  they were asked; "who is in the world now" is a function the caller hands over at each question, never something a roll keeps.
//
//    asked        the members who were sent the roll window (the corpse's sharers who were in the world), once each
//    method       Roll or Pass (1: Need is not offered, so a player can Greed or Pass) or Need or Greed (2)
//    numbers      a Need or a Greed gets a number from 1 to 100, and no two members get the same number for one stack, so there is never a tie; Pass has 0
//    the end      every asked member has answered or is not in the world, or the roll's time and 5 s more are over (the game's own window passes by itself when its timer reaches 0;
//                 the 5 s are for the way); a member who has not answered is a Pass
//    the winner   the highest Need; without a Need the highest Greed; only among members who are in the world at that moment; none: everyone passed
//
//  The RollBook is the open rolls of one world, found by the corpse and the slot, or by the transaction the window answers with.
//
//  Two numbers are single numbers in one place each: the time a member has to choose (kRollSeconds) and the 60 s after which a corpse is free for everyone who shares it
//  (kHolderSeconds, world/loot_claim.h).  Header and source only; the rules that give a group its rolls are world/group_loot.h.
// ============================================================================
#pragma once

#include "svc/services.h"
#include "world/loot_claim.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd::loot {

/// The seconds a member has to choose Need, Greed or Pass.  The game's own number is not known: 60 s is the one chosen here, and this is the one place to change it.
inline constexpr double kRollSeconds = 60.0;
/// The seconds after the roll's time that the server still waits for an answer on its way (the game's window passes by itself when its timer reaches 0).
inline constexpr double kRollAirSeconds = 5.0;
/// The seconds a won item's grant is tried again while the winner's bags are committing something else; after them the bag counts as full.
inline constexpr double kSettleSeconds = 5.0;
/// A roll that nobody ended is taken away this long after its last moment (a world with no player to serve it).
inline constexpr double kRollStaleSeconds = 10.0;

/// ELootRollType as the game numbers it: what a member chose.
enum class RollType : uint8_t { Need = 0, Greed = 1, Pass = 2 };
/// The most a number off the wire may be and still name a roll type (the game knows three).
inline constexpr uint64_t kRollTypeMax = 2;

/// The loot rules' numbers a roll is made for: Roll or Pass hides Need, Need or Greed offers all three.
enum class RollMethod : uint8_t { RollOrPass = 1, NeedOrGreed = 2 };

/// The stack a roll is for: where it lies and what it is, as plain values.
struct RollStack {
    uint64_t corpse = 0;      // the corpse's actor id
    size_t   slot = 0;
    Guid     item_guid{};     // the stack's instance guid as the loot window shows it: the roll window's rows are keyed by it
    int64_t  item = 0;        // the item record
    int64_t  quantity = 0;
    int      quality = 1;
    std::vector<svc::ItemCustomData> custom_data;   // the stack's per-item data (a sportfish's length and weight): the roll's window and lines show the item with it
};

/// A member who was asked: his character GUID and the name he had.
struct RollMember {
    Guid        guid{};
    std::string name;
};

/// How a roll came out.
struct RollOutcome {
    bool        won = false;               // false: everyone passed
    Guid        winner{};
    std::string winner_name;
    RollType    type = RollType::Pass;
    int         value = 0;
};

/// The source of a roll's numbers: any 32-bit number; the roll makes a number from 1 to 100 of it (and steps on to the next free one when it was given already).
using RollNumbers = std::function<uint32_t()>;

class Roll {
public:
    /// Whether a character is in the world now.  An empty function: everybody is.
    using InWorld = std::function<bool(const Guid&)>;

    /// One asked member and his answer.
    struct Entry {
        RollMember who;
        bool       answered = false;
        RollType   type = RollType::Pass;
        int        value = 0;             // 1 to 100 for Need and Greed, 0 for Pass
    };

    /// A roll of `stack` by `method`, that the `asked` members were sent at `start` (the world's clock) and have `seconds` to answer.  `transaction` is what the window's answers carry.
    /// An empty `numbers` gives every member the same draw, which the roll steps on from (a test's, never a server's).
    Roll(const RollStack& stack, RollMethod method, const Guid& transaction, std::vector<RollMember> asked, double start, double seconds, RollNumbers numbers = {});

    const RollStack&          stack() const { return stack_; }
    RollMethod                method() const { return method_; }
    const Guid&               transaction() const { return transaction_; }
    double                    start() const { return start_; }
    double                    seconds() const { return seconds_; }
    /// The roll's last moment: its time and the air.
    double                    deadline() const { return start_ + seconds_ + kRollAirSeconds; }
    const std::vector<Entry>& members() const { return entries_; }
    const Entry*              entry_of(const Guid& who) const;
    bool                      was_asked(const Guid& who) const { return entry_of(who) != nullptr; }
    bool                      has_answered(const Guid& who) const;
    size_t                    answered_count() const;

    /// What an answer came to.
    struct Answer {
        bool        counted = false;
        RollType    type = RollType::Pass;
        int         value = 0;            // the number he rolled (0 for a Pass)
        const char* why = "";             // when not counted: the reason, in plain words (for the log)
    };
    /// `who` answered `type` for the roll window of `transaction` and `item` (the stack's GUID).  Counted only for a member who was asked, once, with the roll's own transaction and
    /// item, before the roll ended; Need is not counted under Roll or Pass.
    Answer answer(const Guid& who, const Guid& transaction, const Guid& item, RollType type);

    /// The roll's end, or nullopt while it runs.  It ends when every member who was asked has answered or is not in the world at `now`, or at the last moment.  The first call that finds it
    /// over decides it (the winner is chosen among the members in the world at that call) and every later call gives the same outcome.
    std::optional<RollOutcome> finish(double now, const InWorld& in_world);
    bool                       ended() const { return outcome_.has_value(); }
    /// The outcome of an ended roll (an everyone-passed outcome before it has ended).
    const RollOutcome&         outcome() const { return outcome_ ? *outcome_ : none_; }

    /// An ended roll whose item waits for its winner's bags: until when the grant is tried again (0: no wait has begun).
    double settle_until() const { return settle_until_; }
    void   set_settle_until(double at) { settle_until_ = at; }

private:
    int  draw() const;
    bool number_used(int value) const;
    RollOutcome pick(const InWorld& in_world) const;

    RollStack                  stack_;
    RollMethod                 method_;
    Guid                       transaction_{};
    double                     start_ = 0;
    double                     seconds_ = 0;
    RollNumbers                numbers_;
    std::vector<Entry>         entries_;
    std::optional<RollOutcome> outcome_;
    RollOutcome                none_;
    double                     settle_until_ = 0;
};

/// The open rolls of a world: found by the stack they are for or by their transaction, a roll never found twice.  A roll stays in the book from its start until the session layer has settled
/// its stack (the item given, kept or free again): the corpse that holds the stack is not closed while one is in it.
class RollBook {
public:
    /// Adds the roll; the reference is good until the next add or erase and must not be kept.
    Roll& add(Roll roll);
    Roll*       find(uint64_t corpse, size_t slot);
    const Roll* find(uint64_t corpse, size_t slot) const;
    Roll*       find_transaction(const Guid& transaction);
    /// Whether a roll for a stack of this corpse is in the book.
    bool open_on(uint64_t corpse) const;
    /// The (corpse, slot) of every roll, the oldest first: a list of values, so that the book may change while it is walked.
    std::vector<std::pair<uint64_t, size_t>> keys() const;
    void   erase(uint64_t corpse, size_t slot);
    size_t size() const { return rolls_.size(); }
    bool   empty() const { return rolls_.empty(); }

    /// Takes away the rolls that nobody ended in time (their last moment and kRollStaleSeconds are past) and returns their stacks.
    std::vector<RollStack> expire(double now);

    /// A new transaction: never all zero, never one this book gave before.
    Guid next_transaction();

    /// The source of the numbers the rolls of this book roll with.  Unset, it is a random engine seeded when it is first needed; a test sets its own.
    void        set_numbers(RollNumbers numbers) { numbers_ = std::move(numbers); }
    RollNumbers numbers();

private:
    std::vector<Roll> rolls_;
    uint64_t          serial_ = 0;
    RollNumbers       numbers_;
};

/// A group's rules for a corpse, as the death left them: the eight numbers the loot window carries (the default rule, then Common to Artifact) and the members who share the corpse,
/// by character GUID.  Empty for a corpse no group shares.
struct Share {
    std::array<uint8_t, 8> rules{};
    std::vector<Guid>      members;
    bool                   shared() const { return !members.empty(); }
};

}  // namespace aoc::worldd::loot
