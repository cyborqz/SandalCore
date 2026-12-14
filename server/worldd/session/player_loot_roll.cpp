// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_loot_roll.cpp  (social: the rolls of a group for the stacks of a corpse)
//
//  A group's rules (session/player_group_loot.cpp) mark the stacks the group rolls for: a stack whose rarity is on Roll or Pass or Need or Greed, not Glint, on a corpse that two or more of its
//  members share, for the first 60 s after the death.  Those stacks are shown in the loot window with the check off and the corpse's rules in the window, which is what makes the game's client
//  ask for a roll when a member clicks one (or presses Collect All).
//
//  The click.  ServerStartGroupRollForLoot is checked like a take (the window is open, the corpse is near, the slot and the item fit) and the stack must still be one the group rolls for.  Every
//  member who shares the corpse (the GUIDs the corpse kept at the death) and is in the world is sent the game's roll window once (ClientRequestRollOnGroupItem), with one transaction for the
//  roll, the item as the loot window shows it, and the roll's time on his own synchronized clock; the client counts it down and passes by itself when it reaches 0.  A click on a stack that is
//  being rolled is ignored: nobody is sent the window twice.
//
//  The answers.  ServerRollForItem is counted once for a member who was asked, with the roll's transaction and item; Need is not counted under Roll or Pass.  Each counted answer is a line to every
//  member who was asked and is in the world (ClientCalloutPlayerRollMessage: who chose what and rolled what).  The roll ends when everybody who is in the world has answered, or its time and 5 s
//  are over; a member who left the world and has not answered is a Pass and cannot win.  The closing line, the winner's (the client takes the roll's row away with it) or "everyone passed", goes
//  to every member who was asked and is in the world, and then:
//    won           the item goes into the winner's bag as a take does (Aftermath::take, then the grant; put_back when it fails), wherever he is, and every open window of the corpse loses the stack
//    a full bag    (or a crate) the stack stays in the corpse as his alone for as long as the corpse lies, and he reads where it is; a bag that is committing something else is tried again each
//                  tick for 5 s, and then counts as full
//    all passed    the stack is free for everyone who shares the corpse
//  The corpse waits for its rolls (combat/aftermath.cpp) and stays 60 s after a roll that left a stack in it.
//
//  The window.  The game's loot window lists a stack for a player when its check is off (a stack the group rolls for, which every member who shares the corpse is listed, also while its roll runs) or
//  its check is on and his GUID is in its list (a stack he may take); it leaves the other stacks out and closes itself when it lists none.  That is ONE decision (loot_mode, mode_is_listed): it
//  fills the payload, it refuses an open that would list nothing, it counts what is left in a window after a take (loot_window_lists: what the last payload listed that is still in the corpse),
//  and it decides what an open window does when the corpse changes.  What an open window shows is kept, and each tick compared with what the corpse is now: when a roll ended, a winner's bag
//  was full, or the 60 s of a turn or of the rolls ran out, the window is sent again, once, when something in it is the player's (it also takes off the lock the game's client puts on a slot that was
//  clicked); when nothing in it is his any more it is closed as a take closes it, and the server never opens a window by itself.  A roll that starts, and a member's answer, change nothing in
//  a window: a stack that is rolled for is listed before, while and (when it is passed on) after its roll.
//
//  Nothing here holds a pointer to a session, a group or a corpse from one tick to the next: the rolls and the corpse's share hold GUIDs and ids, and each is looked up again where it is used.
//  Everything runs on the network thread.  Nothing is saved.
// ============================================================================
#include "session/player_session.h"

#include "content/content_db.h"
#include "protocol/repl/item_rpc.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/storage_rpc.h"
#include "session/loot_window.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;
using protocol::emit::FIntrepidNetworkGUID;

repl::GuidValue loot_guid(uint64_t npc, size_t slot) {
    uint64_t s = npc * 0x9E3779B97F4A7C15ull + slot * 0xBF58476D1CE4E5B9ull + 0x5851F42D4C957F2Dull;
    const auto next = [&s]() {
        s += 0x9E3779B97F4A7C15ull;
        uint64_t z = s;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return z ^ (z >> 31);
    };
    repl::GuidValue g;
    const uint64_t a = next(), b = next();
    g.a = static_cast<uint32_t>(a);
    g.b = static_cast<uint32_t>(a >> 32);
    g.c = static_cast<uint32_t>(b);
    g.d = static_cast<uint32_t>(b >> 32) | 1u;   // never the zero guid
    return g;
}

namespace {

/// The stack's GUID as the four words a roll holds.
loot::Guid item_words(uint64_t npc, size_t slot) {
    const repl::GuidValue g = loot_guid(npc, slot);
    return loot::Guid{g.a, g.b, g.c, g.d};
}

/// The creation time a loot window gives its items: the wall clock in whole seconds.
int64_t created_ms() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count() * 1000; }

/// The item of a stack as the loot window shows it, and as a roll's window and lines name it.
repl::ItemInstance item_of(uint64_t npc, size_t slot, int64_t item, int64_t quantity, int quality, const std::vector<svc::ItemCustomData>& custom_data, const content::ContentDb& db, int64_t created) {
    std::string err;
    const auto rec = db.item(item, err);
    svc::InventoryItem it;
    it.container = svc::ItemContainer::Backpack;
    it.item_record_id = item;
    it.instance_guid = items::guid_hex(loot_guid(npc, slot));
    it.quantity = static_cast<int32_t>(std::min<int64_t>(quantity, 1 << 20));
    it.quality = quality;
    it.durability = rec ? rec->max_durability_at(it.quality) : 0.0f;
    it.created_at_ms = created;
    it.custom_data = custom_data;
    return items::to_instance(it);
}

/// A word of a client call's GUID parameter (int32), or nullopt when the call carries another kind of value there.
std::optional<uint32_t> call_word(const repl::ClientRpc& rpc, const std::string& path) {
    const auto v = repl::rpcf::int_or(repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, path), 0);
    if (!v) return std::nullopt;
    return static_cast<uint32_t>(*v);
}

/// The four words of the GUID parameter `prefix` of a client call, or nullopt.
std::optional<loot::Guid> call_guid(const repl::ClientRpc& rpc, const std::string& prefix) {
    loot::Guid g{};
    for (size_t i = 0; i < 4; ++i) {
        const auto w = call_word(rpc, prefix + "." + "ABCD"[i]);
        if (!w) return std::nullopt;
        g[i] = *w;
    }
    return g;
}

}  // namespace

// ---- who may take what -------------------------------------------------------------------------------------------------------------

bool PlayerSession::loot_has_right(const combat::Corpse& corpse) const {
    if (corpse.is_pile || corpse.rights.count(pb_.setup().guids.pawn.ObjectId)) return true;
    const loot::Guid me = pb_.setup().character_guid;
    return std::any_of(corpse.loot.begin(), corpse.loot.end(), [&](const combat::LootStack& s) { return !s.taken && s.claim.holder == me; });
}

PlayerSession::LootVerdict PlayerSession::loot_verdict(const combat::Corpse& corpse, size_t slot) const {
    const combat::LootStack& s = corpse.loot[slot];
    const double clock = npc_world_ ? npc_world_->world_clock() : 0.0;
    const bool fought = corpse.is_pile || corpse.rights.count(pb_.setup().guids.pawn.ObjectId) != 0;
    const loot::Guid me = pb_.setup().character_guid;
    if (!fought && !(s.claim.holder == me)) return LootVerdict::NoRight;   // (a pawn that is new after a relog takes what names him, and nothing else)
    if (s.rolling) return LootVerdict::Rolling;
    if (corpse.to_roll(slot, clock)) return LootVerdict::ToRoll;   // (the window asks for a roll of such a stack; a take of it is a forged one)
    if (!loot_may_take(s)) return LootVerdict::Another;
    return LootVerdict::Ok;
}

void PlayerSession::say_loot_refused(LootVerdict why) {
    if (why == LootVerdict::Another) say_loot_not_yours();
    else if (why == LootVerdict::Rolling) send_party_line(*this, "Your group is still rolling for that item.");
}

// ---- the window --------------------------------------------------------------------------------------------------------------------

uint8_t PlayerSession::loot_mode(const combat::Corpse& corpse, size_t slot, double clock) const {
    const combat::LootStack& s = corpse.loot[slot];
    if (s.taken) return kLootGone;
    if (corpse.to_roll(slot, clock)) return kLootRoll;
    return loot_may_take(s) ? kLootTake : kLootTheirs;
}

bool PlayerSession::send_loot_window(Connection& conn, const combat::Corpse& corpse, const world::WorldActor& actor) {
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!db) return false;
    const double clock = npc_world_ ? npc_world_->world_clock() : 0.0;
    repl::StoragePayload data;
    data.maximum_items = static_cast<int32_t>(corpse.loot.size());
    data.client_retrieve_only = true;
    const repl::GuidValue me{pb_.setup().character_guid[0], pb_.setup().character_guid[1], pb_.setup().character_guid[2], pb_.setup().character_guid[3]};
    const int64_t created = created_ms();
    std::vector<uint8_t> view(corpse.loot.size(), kLootGone);
    size_t listed = 0;   // (what the game's window will list for him: the count loot_slots_listed gives, from the same decision)
    for (size_t i = 0; i < corpse.loot.size(); ++i) {
        repl::StorageSlot slot;
        const combat::LootStack& s = corpse.loot[i];
        if (!s.taken) {
            slot.item = item_of(corpse.npc, i, s.item, s.quantity, s.quality, s.custom_data, *db, created);
            slot.slot = static_cast<int32_t>(i);
            view[i] = loot_mode(corpse, i, clock);
            listed += mode_is_listed(view[i]) ? 1 : 0;
            if (view[i] == kLootRoll) {
                slot.check_loot_permission = false;   // (the check off: a click on it asks for a roll, by the rules the window carries)
            } else {
                slot.check_loot_permission = true;
                slot.loot_permission.push_back(loot_permission_of(s, me));   // (the opener's GUID for a stack he may take, the holder's for another member's)
            }
        }
        data.storage.push_back(std::move(slot));
    }
    if (listed == 0) return false;   // (the game closes a window that lists nothing: none is sent, and the server never opens one)
    repl::LootAllocation allocation;   // (the game's recorded rules, unless the corpse has a stack the group rolls for)
    if (corpse.has_roll(clock)) {
        allocation.default_method = corpse.share.rules[0];
        for (size_t i = 0; i < 7; ++i) allocation.by_rarity[i] = corpse.share.rules[1 + i];
    }
    const FIntrepidNetworkGUID loot_actor_guid = actor.actor.guid;
    queue("ClientReceiveLootStoragePayload", [loot_actor_guid, data, allocation](bootstrap::PlayerBootstrap& pb) { return pb.loot_payload(loot_actor_guid, data, allocation); }, conn, /*must_build=*/true);
    loot_view_ = std::move(view);
    loot_view_npc_ = corpse.npc;
    return true;
}

bool PlayerSession::loot_corpse_going(const combat::Corpse& corpse) const {
    const combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    return after && corpse.about_to_go(npc_world_->world_clock(), after->rolls().open_on(corpse.npc));
}

void PlayerSession::close_loot_window_with_corpse(Connection& conn) {
    if (!corpse_window_open() || !npc_world_) return;   // (a broken-open crate's window is not a corpse's: it is left alone)
    const combat::Aftermath* after = npc_world_->aftermath();
    const combat::Corpse* corpse = after ? after->corpse_of(loot_actor_) : nullptr;
    if (!corpse) {   // (it went already, between two ticks: the client cannot be told any more, and the server forgets the window)
        loot_actor_ = 0;
        return;
    }
    if (!loot_corpse_going(*corpse)) return;
    const world::WorldActor* actor = registry_ ? registry_->find(loot_actor_) : nullptr;
    if (actor && corpse->parts) {
        if (!room_for(1)) return;   // (tried again at the next tick, while the corpse is still there)
        const FIntrepidNetworkGUID loot_actor_guid = actor->actor.guid;
        queue("ClientRemoveListenerFromStorage", [loot_actor_guid](bootstrap::PlayerBootstrap& pb) { return pb.loot_listener_removed(loot_actor_guid); }, conn, /*must_build=*/true);
    }
    spdlog::log(level_for(roll_logged_), "[session] {}: the loot window of {} is closed: the corpse is about to go", name(), corpse->name);
    loot_actor_ = 0;
}

size_t PlayerSession::loot_window_lists(const combat::Corpse& corpse) const {
    if (loot_view_npc_ != corpse.npc || loot_view_.size() != corpse.loot.size()) return loot_slots_listed(corpse);
    size_t n = 0;
    for (size_t i = 0; i < corpse.loot.size(); ++i) n += !corpse.loot[i].taken && mode_is_listed(loot_view_[i]) ? 1 : 0;
    return n;
}

void PlayerSession::refresh_loot_window(Connection& conn, Clock::time_point now) {
    (void)now;
    if (!corpse_window_open() || !npc_world_ || !registry_) return;
    const combat::Aftermath* after = npc_world_->aftermath();
    const combat::Corpse* corpse = after ? after->corpse_of(loot_actor_) : nullptr;
    const world::WorldActor* actor = registry_->find(loot_actor_);
    if (!corpse || !corpse->parts || !actor || corpse->remaining() == 0 || loot_view_.size() != corpse->loot.size()) return;
    const GoodPosition at = checker_.good();
    if (std::hypot(actor->x - at.x, actor->y - at.y) > kInteractRangeCm) return;   // (he walked away from it: nothing is sent to a window he cannot be looking at)
    const double clock = npc_world_->world_clock();
    bool changed = false;
    for (size_t i = 0; i < corpse->loot.size() && !changed; ++i) {
        if (corpse->loot[i].taken) continue;   // (a stack another player took left this window by its removal event)
        changed = loot_mode(*corpse, i, clock) != loot_view_[i];
    }
    if (!changed) return;
    if (loot_slots_listed(*corpse) == 0) {   // nothing in it is his any more (a winner's stack kept for him alone, the roll's stack given away): the window is closed as a take closes it, and never opened again
        if (!room_for(1)) return;   // (tried again at the next tick: the window still shows what it showed)
        const FIntrepidNetworkGUID loot_actor_guid = actor->actor.guid;
        queue("ClientRemoveListenerFromStorage", [loot_actor_guid](bootstrap::PlayerBootstrap& pb) { return pb.loot_listener_removed(loot_actor_guid); }, conn, /*must_build=*/true);
        loot_actor_ = 0;
        loot_view_.clear();
        loot_view_npc_ = 0;
        ++loot_closed_;
        spdlog::log(level_for(roll_logged_), "[session] {}: the loot window of {} is closed: nothing in it is his any more", name(), corpse->name);
        return;
    }
    if (!room_for(2)) return;
    ++loot_refreshed_;
    spdlog::log(level_for(roll_logged_), "[session] {}: the loot window of {} is sent again: a stack is not what it showed", name(), corpse->name);
    send_loot_window(conn, *corpse, *actor);
}

// ---- the lines of a roll ------------------------------------------------------------------------------------------------------------

PlayerSession* PlayerSession::loot_member_of(const std::array<uint32_t, 4>& guid) const {
    ChatEntry* e = ChatEntry::joined(world_, guid);
    return e && e->self && e->reachable() ? e->self : nullptr;
}

void PlayerSession::receive_roll_line(const bootstrap::LootRollLine& line) {
    if (roll_outbox_.size() >= kMaxRollLinesWaiting) {
        ++roll_lines_dropped_;
        return;
    }
    roll_outbox_.push_back(line);
    if (chat_entry_.connection) flush_roll_lines(*chat_entry_.connection);   // (at once, when the reply queue has room)
}

void PlayerSession::flush_roll_lines(Connection& conn) {
    while (!roll_outbox_.empty()) {
        if (!chat_entry_.reachable()) {   // (loading, ended or going away: nothing more reaches him)
            roll_lines_dropped_ += roll_outbox_.size();
            roll_outbox_.clear();
            return;
        }
        if (!room_for(1)) return;   // (the line stays first and is tried again at the next tick)
        const bootstrap::LootRollLine line = std::move(roll_outbox_.front());
        roll_outbox_.pop_front();
        queue("ClientCalloutPlayerRollMessage", [line](bootstrap::PlayerBootstrap& pb) { return pb.loot_roll_line(line); }, conn, /*must_build=*/true);
    }
}

void PlayerSession::send_roll_line_to_all(const loot::Roll& roll, const bootstrap::LootRollLine& line) {
    for (const loot::Roll::Entry& e : roll.members()) {
        if (PlayerSession* member = loot_member_of(e.who.guid)) member->receive_roll_line(line);
    }
}

// ---- the click --------------------------------------------------------------------------------------------------------------------

void PlayerSession::on_loot_roll_start(const repl::ClientRpc& rpc, Clock::time_point now) {
    if (!within_budget(roll_start_budget_, "ServerStartGroupRollForLoot", now)) return;
    const auto refuse = [&](const std::string& why) {
        ++roll_refused_;
        spdlog::log(level_for(roll_refused_logged_), "[session] {}: a start of a loot roll is refused: {}", name(), why);
    };
    const repl::Value* named = rpc.call.decoded ? repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "LootComponent") : nullptr;
    const FIntrepidNetworkGUID* component = named ? named->get_if<FIntrepidNetworkGUID>() : nullptr;
    const auto slot_number = rpc.call.decoded ? repl::rpcf::int_or(repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "Slot"), 0) : std::nullopt;
    const auto item_guid = rpc.call.decoded ? call_guid(rpc, "ItemGuid") : std::nullopt;
    if (!rpc.call.decoded || !component || !slot_number || !item_guid) return refuse("the call does not read (" + std::to_string(rpc.call.param_bits) + " parameter bits)");
    combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!after || !db || !registry_ || loot_actor_ == 0) return refuse("no loot window is open");
    const combat::Corpse* corpse = after->corpse_of(loot_actor_);
    const world::WorldActor* actor = registry_->find(loot_actor_);
    if (!corpse || !corpse->parts || !actor) return refuse("the corpse is gone");
    if (component->ObjectId != corpse->parts->loot_component) return refuse("it names the loot of another corpse");
    const GoodPosition at = checker_.good();
    if (std::hypot(actor->x - at.x, actor->y - at.y) > kInteractRangeCm) return refuse("the corpse is too far");
    if (!loot_has_right(*corpse)) return refuse("the player may not take from it");
    if (*slot_number < 0 || static_cast<size_t>(*slot_number) >= corpse->loot.size()) return refuse("it names a slot that is none");
    const size_t slot = static_cast<size_t>(*slot_number);
    const combat::LootStack& stack = corpse->loot[slot];
    if (stack.taken) return refuse("the stack was taken already");
    if (!(*item_guid == item_words(corpse->npc, slot))) return refuse("the item is not the stack of its slot");
    if (stack.rolling) return;   // (it is being rolled for: ignored without a line, and nobody is sent the window again)
    const double clock = npc_world_->world_clock();
    if (!corpse->to_roll(slot, clock)) return refuse("the group does not roll for that stack (now)");
    const loot::Guid me = pb_.setup().character_guid;
    if (std::find(corpse->share.members.begin(), corpse->share.members.end(), me) == corpse->share.members.end()) return refuse("he does not share the corpse");

    // who is asked: every member who shares the corpse and is in the world, with room for the window; one who is loading or gone is not
    std::vector<loot::RollMember> asked;
    std::vector<PlayerSession*> askers;   // (for this call only)
    for (const loot::Guid& g : corpse->share.members) {
        ChatEntry* e = ChatEntry::joined(world_, g);
        PlayerSession* member = e ? e->self : nullptr;
        if (!member || !e->reachable() || !member->room_for(2)) continue;
        asked.push_back({g, member->name()});
        askers.push_back(member);
    }
    if (std::none_of(asked.begin(), asked.end(), [&](const loot::RollMember& m) { return m.guid == me; })) return refuse("his own window cannot be sent the roll");

    loot::RollStack where;
    where.corpse = corpse->npc;
    where.slot = slot;
    where.item_guid = *item_guid;
    where.item = stack.item;
    where.quantity = stack.quantity;
    where.quality = stack.quality;
    where.custom_data = stack.custom_data;
    const loot::RollMethod method = stack.roll == 1 ? loot::RollMethod::RollOrPass : loot::RollMethod::NeedOrGreed;
    loot::RollBook& book = after->rolls();
    const loot::Guid transaction = book.next_transaction();
    const size_t members = asked.size();
    loot::Roll roll(where, method, transaction, std::move(asked), clock, loot::kRollSeconds, book.numbers());
    if (!after->begin_roll(std::move(roll), clock)) return refuse("the roll did not begin");

    bootstrap::LootRollRequest request;
    request.transaction = transaction;
    request.item = item_of(corpse->npc, slot, stack.item, stack.quantity, stack.quality, stack.custom_data, *db, created_ms());
    request.default_rule = corpse->share.rules[0];
    request.method = stack.roll;
    request.lifetime = static_cast<float>(loot::kRollSeconds);
    for (PlayerSession* member : askers) {
        bootstrap::LootRollRequest mine = request;
        mine.start_time = member->sync_now(now);   // (the clock of the member's own client: it counts down from the roll's time)
        member->queue("ClientRequestRollOnGroupItem", [mine](bootstrap::PlayerBootstrap& pb) { return pb.loot_roll_request(mine); }, *member->chat_entry_.connection, /*must_build=*/true);
    }
    ++roll_starts_;
    spdlog::log(level_for(roll_logged_), "[session] {}: starts a roll for {} of {}: {} member(s) asked, {} s", name(), corpse->name, stack.quantity > 1 ? std::to_string(stack.quantity) + " items" : std::string("one item"),
                members, loot::kRollSeconds);
}

// ---- the answer ---------------------------------------------------------------------------------------------------------------------

void PlayerSession::on_loot_roll_answer(const repl::ClientRpc& rpc, Clock::time_point now) {
    if (!within_budget(roll_answer_budget_, "ServerRollForItem", now)) return;
    const auto refuse = [&](const std::string& why) {
        ++roll_refused_;
        spdlog::log(level_for(roll_refused_logged_), "[session] {}: an answer to a loot roll is ignored: {}", name(), why);
    };
    const auto transaction = rpc.call.decoded ? call_guid(rpc, "TransactionId") : std::nullopt;
    const auto item = rpc.call.decoded ? call_guid(rpc, "ItemID") : std::nullopt;
    const auto type = rpc.call.decoded ? repl::rpcf::uint_or(repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "RollType"), 0) : std::nullopt;
    if (!rpc.call.decoded || !transaction || !item || !type) return refuse("the call does not read (" + std::to_string(rpc.call.param_bits) + " parameter bits)");
    if (*type > loot::kRollTypeMax) return refuse("a roll type of " + std::to_string(*type) + " is none the game knows");
    combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!after || !db) return refuse("the world has no rolls");
    loot::Roll* roll = after->rolls().find_transaction(*transaction);
    if (!roll) return refuse("no roll has that transaction");
    const loot::Guid me = pb_.setup().character_guid;
    const loot::Roll::Answer answer = roll->answer(me, *transaction, *item, static_cast<loot::RollType>(*type));
    if (!answer.counted) return refuse(answer.why);
    // what he chose and rolled, to everyone who was asked and is in the world
    bootstrap::LootRollLine line;
    line.player = me;
    if (const loot::Roll::Entry* entry = roll->entry_of(me)) line.name = entry->who.name;
    line.type = static_cast<uint8_t>(answer.type);
    line.value = answer.value;
    const loot::RollStack& stack = roll->stack();
    line.item = item_of(stack.corpse, stack.slot, stack.item, stack.quantity, stack.quality, stack.custom_data, *db, created_ms());
    send_roll_line_to_all(*roll, line);
    spdlog::log(level_for(roll_logged_), "[session] {}: chooses {} for a loot roll{}", name(), answer.type == loot::RollType::Need ? "Need" : answer.type == loot::RollType::Greed ? "Greed" : "Pass",
                answer.value > 0 ? " and rolls " + std::to_string(answer.value) : std::string());
    serve_loot_rolls(now);   // (the last answer ends the roll at once)
}

// ---- the end -------------------------------------------------------------------------------------------------------------------------

void PlayerSession::run_loot_rolls(Connection& conn, Clock::time_point now) {
    flush_roll_lines(conn);
    serve_loot_rolls(now);
    close_loot_window_with_corpse(conn);   // (before the refresh: a window that closes is not sent again)
    refresh_loot_window(conn, now);
}

void PlayerSession::serve_loot_rolls(Clock::time_point now) {
    combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    if (!after || after->rolls().empty()) return;
    const double clock = npc_world_->world_clock();
    const loot::Roll::InWorld in_world = [this](const loot::Guid& who) { return loot_holder_in_world(who); };
    for (const auto& key : after->rolls().keys()) {   // (a list of values: the book changes as the rolls are settled)
        loot::Roll* roll = after->rolls().find(key.first, key.second);
        if (!roll) continue;
        if (!roll->ended()) {
            if (!roll->finish(clock, in_world)) continue;
            announce_roll_end(*roll);
        }
        settle_loot_roll(key.first, key.second, now);
    }
}

void PlayerSession::announce_roll_end(const loot::Roll& roll) {
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    if (!db) return;
    const loot::RollOutcome& outcome = roll.outcome();
    const loot::RollStack& stack = roll.stack();
    bootstrap::LootRollLine line;
    line.item = item_of(stack.corpse, stack.slot, stack.item, stack.quantity, stack.quality, stack.custom_data, *db, created_ms());
    if (outcome.won) {
        line.victory = true;
        line.player = outcome.winner;
        line.name = outcome.winner_name;
        line.type = static_cast<uint8_t>(outcome.type);
        line.value = outcome.value;
    } else {
        line.type = static_cast<uint8_t>(loot::RollType::Pass);   // (the zero GUID and a Pass that is no victory: "everyone passed")
    }
    send_roll_line_to_all(roll, line);
    spdlog::log(level_for(roll_logged_), "[session] a loot roll for {} of corpse {} is over: {}", stack.quantity > 1 ? std::to_string(stack.quantity) + " items" : std::string("one item"), stack.corpse,
                outcome.won ? outcome.winner_name + " won with " + std::to_string(outcome.value) : std::string("everyone passed"));
}

void PlayerSession::settle_loot_roll(uint64_t npc, size_t slot, Clock::time_point now) {
    combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    loot::Roll* roll = after ? after->rolls().find(npc, slot) : nullptr;
    if (!roll || !roll->ended()) return;
    const loot::RollOutcome outcome = roll->outcome();
    const double clock = npc_world_->world_clock();
    const std::array<uint32_t, 4> nobody{};
    using End = combat::Aftermath::RollEnd;
    const combat::Corpse* corpse = after->corpse_of(npc);
    if (!outcome.won || !corpse || slot >= corpse->loot.size() || corpse->loot[slot].taken) {
        after->end_roll(npc, slot, End::Free, nobody, clock);   // (everyone passed, or the corpse is gone: nothing is given)
        return;
    }
    PlayerSession* winner = loot_member_of(outcome.winner);
    if (!winner) {   // (he left the world between the closing line and now: the stack waits for him)
        after->end_roll(npc, slot, End::Kept, outcome.winner, clock);
        return;
    }
    const char* kept_text = nullptr;
    if (winner->bags_commit_pending() || winner->world_bags_saving() || !winner->room_for(6)) {   // (his bags are committing or being saved by the world for something else, or his reply queue is full: tried again each tick for 5 s)
        if (roll->settle_until() == 0.0) roll->set_settle_until(clock + loot::kSettleSeconds);
        if (clock < roll->settle_until()) return;
        kept_text = "Your bags are full. Your item is waiting in the corpse.";   // (after the 5 s: as a full bag)
    } else {
        switch (winner->grant_rolled_stack(npc, slot, now)) {
            case RollGrant::Given:
                after->end_roll(npc, slot, End::Won, nobody, clock);
                return;
            case RollGrant::Gone:
                after->end_roll(npc, slot, End::Free, nobody, clock);
                return;
            case RollGrant::Full: kept_text = "Your bags are full. Your item is waiting in the corpse."; break;
            case RollGrant::Crate: kept_text = "You won a crate. It is waiting in the corpse."; break;
        }
    }
    after->end_roll(npc, slot, End::Kept, outcome.winner, clock);   // (his alone for as long as the corpse lies)
    if (kept_text) send_party_line(*winner, kept_text);
    spdlog::log(level_for(roll_logged_), "[session] {}: won a stack he could not take: it waits in the corpse for him", winner->name());
}

PlayerSession::RollGrant PlayerSession::grant_rolled_stack(uint64_t npc, size_t slot, Clock::time_point now) {
    combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    const combat::Corpse* corpse = after ? after->corpse_of(npc) : nullptr;
    const world::WorldActor* actor = registry_ ? registry_->find(npc) : nullptr;
    Connection* conn = chat_entry_.connection;
    if (!after || !db || !corpse || !corpse->parts || !actor || !conn || slot >= corpse->loot.size() || corpse->loot[slot].taken) return RollGrant::Gone;
    const auto crate_info = item_catalog().info(corpse->loot[slot].item);
    if (crate_info && crate_info->cargo_crate() && corpse->loot[slot].quantity == 1) return RollGrant::Crate;   // (a crate goes on the back, and does not go to a player who is elsewhere)
    const combat::LootStack* stack = after->take(npc, slot);   // (the one place a stack leaves a corpse)
    if (!stack) return RollGrant::Gone;
    std::string err;
    const auto rec = db->item(stack->item, err);
    const int32_t max_stack = rec ? std::max(1, rec->max_stack_size) : 1;
    const int64_t created = created_ms();
    std::vector<svc::InventoryItem> fresh;
    int64_t left = stack->quantity;
    while (left > 0) {
        svc::InventoryItem it;
        it.container = svc::ItemContainer::Backpack;
        it.item_record_id = stack->item;
        it.instance_guid = fresh_guid();
        for (const svc::InventoryItem& other : fresh) {
            if (other.instance_guid == it.instance_guid) it.instance_guid = fresh_guid();
        }
        it.quantity = static_cast<int32_t>(std::min<int64_t>(left, max_stack));
        it.quality = stack->quality;
        it.durability = rec ? rec->max_durability_at(it.quality) : 0.0f;
        it.created_at_ms = created;
        it.custom_data = stack->custom_data;
        left -= it.quantity;
        fresh.push_back(std::move(it));
    }
    const items::Outcome got = inventory_.grant(std::move(fresh), item_catalog());
    if (!got.ok) {
        after->put_back(npc, slot);   // (his bags have no room: the stack goes back, and stays his)
        return RollGrant::Full;
    }
    std::vector<bootstrap::LootRemoval> removed;
    removed.push_back({static_cast<int32_t>(slot), item_of(npc, slot, stack->item, stack->quantity, stack->quality, stack->custom_data, *db, created)});
    inventory_dirty_ = true;
    inventory_changed_ = true;
    ++items_applied_;
    ++loot_taken_;
    const FIntrepidNetworkGUID container = corpse->parts->container_guid;
    if (loot_actor_ == npc) {   // (his own loot window is open on this corpse: it loses the stack too)
        queue("ClientReceiveStorageEvent (loot)", [container, removed](bootstrap::PlayerBootstrap& pb) { return pb.loot_removed(container, removed); }, *conn, /*must_build=*/true);
    }
    std::vector<bootstrap::ItemEvent> adds = item_events_for(got);
    add_item_toasts(adds, /*removals=*/false);   // (every Add of the bag carries the "Acquired" popup of the item feed)
    for (size_t at = 0; at < adds.size(); at += bootstrap::kMaxEventsPerChain) {
        const std::vector<bootstrap::ItemEvent> part(adds.begin() + static_cast<std::ptrdiff_t>(at), adds.begin() + static_cast<std::ptrdiff_t>(std::min(adds.size(), at + bootstrap::kMaxEventsPerChain)));
        queue("ClientReceiveStorageEvent", [part](bootstrap::PlayerBootstrap& pb) { return pb.item_events(part); }, *conn, /*must_build=*/true);
    }
    spdlog::log(level_for(loot_logged_), "[session] {}: wins a loot roll for a stack of {}: {} storage event(s) into the bag", name(), corpse->name, got.events.size());
    loot_taken_here(*corpse, *actor, removed);   // (the other players at this corpse lose the stack from their windows too, and the last take closes them all)
    const bool emptied = corpse->remaining() == 0;
    if (loot_actor_ == npc && (emptied || loot_window_lists(*corpse) == 0)) {   // (his own window closes when the corpse is empty, and when nothing left in what his client lists: as a take closes it)
        const FIntrepidNetworkGUID loot_actor_guid = actor->actor.guid;
        queue("ClientRemoveListenerFromStorage", [loot_actor_guid](bootstrap::PlayerBootstrap& pb) { return pb.loot_listener_removed(loot_actor_guid); }, *conn, /*must_build=*/true);
        loot_actor_ = 0;
    }
    if (emptied) after->emptied(npc, npc_world_->world_clock());
    quest_notified(*conn, "LootItem", 1, now);   // (the Destiny task that asks for loot: a stack taken)
    return RollGrant::Given;
}

// ---- the calls ----------------------------------------------------------------------------------------------------------------------

/// The client calls of the group's loot rolls (session/rpc_table.h).
void PlayerSession::register_loot_roll_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerStartGroupRollForLoot", [](PlayerSession& s, const RpcContext& c) { s.on_loot_roll_start(c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerRollForItem", [](PlayerSession& s, const RpcContext& c) { s.on_loot_roll_answer(c.rpc, c.now); });
}

}}  // namespace aoc::worldd
