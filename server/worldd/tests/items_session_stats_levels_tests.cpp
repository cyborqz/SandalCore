// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_stats_levels_tests.cpp: stats, D1 leveling and G2 professions session tests
// ============================================================================
#include "items_session_fixture.h"

static void test_stats_at_the_join() {
    std::printf("stats: the join gives the client the engine's stats\n");
    Harness h;
    const sg::CharacterStats* cs = h.s->character_stats();
    CHECK(cs && cs->started() && cs->class_enum() == 2 && cs->level() == 1 && cs->values().size() == 466, "the session has the Bard's 466 stats at level 1");
    std::string why;
    CHECK(stats_match(h, &why), "the client's arrays are those stats, every value's float bits");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    CHECK(h.mirror.stat_items[kArrays[0]].size() == 335 && h.mirror.stat_items[kArrays[1]].size() == 96 && h.mirror.stat_items[kArrays[2]].size() == 11,
          "335 Owner, 96 OwnerProxy and 11 EveryoneProxy items");
    const auto value = [&](int64_t guid) { return cs && cs->find(guid) ? cs->find(guid)->value : -1.f; };
    constexpr int64_t kHealth = 108986352686712ll, kMaxHealth = 108986356618873ll;
    CHECK(value(kHealth) == value(kMaxHealth) && value(kMaxHealth) > 0, "Health starts at its maximum");
    CHECK(h.mirror.stat_updates.empty() || h.mirror.stat_updates.size() <= 2, "(the join is the arrays' first state: no later update has changed a stat)");
    CHECK(h.s->stat_updates() == 0 && h.s->stat_updates_failed() == 0, "no gear change yet, no failure");
}

static void test_stats_follow_the_chest() {
    std::printf("stats: the chest piece off and on\n");
    Harness h;
    const std::vector<sg::WornItem> before = bs::worn_items_of(h.s->inventory());
    const sg::CharacterStats* cs = h.s->character_stats();
    const std::vector<sg::StatValue> at_join = cs->values();
    const size_t updates = h.mirror.stat_updates.size();
    h.request_both(item_used(4, 2, guid_n(102)), item_activate(4, 2, guid_n(102)));
    CHECK(h.mirror.stat_updates.size() == updates + 1 && h.s->stat_updates() == 1, "taking it off sends one stat update");
    std::string why;
    CHECK(stats_match(h, &why), "the client's arrays are the session's stats again");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    if (h.mirror.stat_updates.size() == updates + 1) {
        const Mirror::StatUpdate& u = h.mirror.stat_updates.back();
        const auto want = engine_diff(h, before, without_slot(before, 2));
        CHECK(!want.empty() && u.changed == want && u.deleted == 0, "exactly the stats the engine says change, by array, none removed");
        std::printf("    the starter chest changes %zu Owner, %zu OwnerProxy and %zu EveryoneProxy stats (retail's chest piece: 30, 14 and 2)\n",
                    u.changed.count(kArrays[0]) ? u.changed.at(kArrays[0]).size() : 0, u.changed.count(kArrays[1]) ? u.changed.at(kArrays[1]).size() : 0,
                    u.changed.count(kArrays[2]) ? u.changed.at(kArrays[2]).size() : 0);
        CHECK(changed_total(u) == 2 && u.changed.count(kArrays[0]) && u.changed.count(kArrays[1]),
              "the starter chest has one stat, so one Owner stat and the OwnerProxy stat derived from it change, and no other (retail's chest pieces have many)");
        const std::vector<int64_t> mitigation = {109183607068294ll};   // PhysicalMitigationRating: the chest's own stat
        bool has = u.changed.count(kArrays[0]) && u.changed.at(kArrays[0]).count(mitigation[0]);
        CHECK(has, "the chest's own stat (the physical mitigation rating) is one of them");
        const sg::StatValue* now = cs->find(mitigation[0]);
        const sg::StatValue* was = nullptr;
        for (const auto& v : at_join) was = v.guid == mitigation[0] ? &v : was;
        CHECK(now && was && was->value - now->value == 20.0f, "it is 20 lower: the chest's value");
    }
    // and on again: every stat is what it was at the join
    const size_t updates2 = h.mirror.stat_updates.size();
    h.request_both(item_used(3, 4, guid_n(102)), item_activate(3, 4, guid_n(102)));
    CHECK(h.mirror.stat_updates.size() == updates2 + 1 && stats_match(h), "putting it on sends the stats back, and the client agrees");
    bool restored = cs->values().size() == at_join.size();
    for (size_t i = 0; restored && i < at_join.size(); ++i) restored = at_join[i].guid == cs->values()[i].guid && bits_of(at_join[i].value) == bits_of(cs->values()[i].value);
    CHECK(restored, "every stat has the value it had at the join, to the bit");
    CHECK(h.s->stat_updates() == 2 && h.s->stat_updates_failed() == 0 && h.mirror.unreadable == 0, "two stat updates, none failed, everything read");
}

static void test_health_and_mana_clamp() {
    std::printf("stats: Health and Mana above a new maximum are clamped, below it they stay\n");
    Harness h(record_with(bard_wearing_heavy_chest()));
    const sg::CharacterStats* cs = h.s->character_stats();
    CHECK(stats_match(h), "(joined wearing the heavy chest: the client has the stats)");
    for (const char* name : {"Health", "Mana"}) {
        const int64_t cur = guid_named(h, name), max = guid_named(h, (std::string("Max") + name).c_str());
        CHECK(cur != 0 && max != 0 && cs->find(cur) && cs->find(max), (std::string(name) + " and Max" + name + " are stats of the Bard").c_str());
        CHECK(cs->find(cur)->value == cs->find(max)->value && cs->find(max)->value > 100, (std::string(name) + " starts at its maximum, which the heavy chest raised past 100").c_str());
    }
    const int64_t kHealth = guid_named(h, "Health"), kMaxHealth = guid_named(h, "MaxHealth"), kMana = guid_named(h, "Mana"), kMaxMana = guid_named(h, "MaxMana");
    const float max_health_with = cs->find(kMaxHealth)->value, max_mana_with = cs->find(kMaxMana)->value;
    // off: the maxima fall, so the current values are clamped to them
    h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
    const float health_without = cs->find(kHealth)->value, mana_without = cs->find(kMana)->value;
    CHECK(cs->find(kMaxHealth)->value < max_health_with && health_without == cs->find(kMaxHealth)->value, "taking it off: MaxHealth falls and Health is clamped to the new maximum");
    CHECK(cs->find(kMaxMana)->value < max_mana_with && mana_without == cs->find(kMaxMana)->value, "...and so are MaxMana and Mana");
    CHECK(stats_match(h), "the client's current values and maxima are the session's");
    const Mirror::StatUpdate& u = h.mirror.stat_updates.back();
    const std::set<int64_t>& everyone = u.changed.at(kArrays[2]);
    CHECK(everyone.count(kHealth) && everyone.count(kMaxHealth) && everyone.count(kMana) && everyone.count(kMaxMana), "Health, MaxHealth, Mana and MaxMana are all deltas of the EveryoneProxy array");
    // on again: the maxima rise, the current values stay
    h.request(item_used(3, 4, guid_n(102)), h.pawn_ch);
    CHECK(cs->find(kMaxHealth)->value == max_health_with && cs->find(kHealth)->value == health_without && health_without < max_health_with,
          "putting it on: MaxHealth is back up and Health stays where it is (no healing by gear)");
    CHECK(cs->find(kMaxMana)->value == max_mana_with && cs->find(kMana)->value == mana_without, "...and Mana too");
    CHECK(stats_match(h), "...and the client agrees");
    const std::set<int64_t>& later = h.mirror.stat_updates.back().changed.at(kArrays[2]);
    CHECK(later.count(kMaxHealth) && later.count(kMaxMana) && !later.count(kHealth) && !later.count(kMana), "the maxima are deltas, the current values are not");
}
// ~ CoA & C:Y:B ~

static void test_nothing_changes_nothing_sent() {
    std::printf("stats: a change of gear that moves no stat sends none\n");
    std::vector<svc::InventoryItem> items = bard_items();
    items.push_back(make_item(Bag, 4, fi::kCostume, 204));   // a costume: no stat block, no tag
    Harness h(record_with(items));
    CHECK(stats_match(h), "(the join)");
    const size_t updates = h.mirror.stat_updates.size(), held = h.mirror.held_updates.size();
    h.request(item_used(3, 4, guid_n(204)), h.pawn_ch);
    CHECK(h.s->inventory().at(Worn, 71) && h.mirror.held_updates.size() == held + 1, "the costume is worn: HeldItems and AppearanceIDs are updated");
    CHECK(h.mirror.stat_updates.size() == updates && h.s->stat_updates() == 0 && h.s->stat_updates_failed() == 0, "and no stat update is sent: no stat moved");
    CHECK(stats_match(h) && gear_matches(h), "the client's stats and gear are the session's");
    // a bag move changes no gear at all
    h.request(bag_move(h, repl::StorageEventType::Move, 1, 5, guid_n(201), 33), h.pc_ch);
    CHECK(h.mirror.stat_updates.size() == updates && h.s->stat_updates() == 0, "a move inside the bag does not touch the stats either");
}

static void test_stats_wait_for_the_window() {
    std::printf("stats: the deltas go out with the update when the pawn channel has room\n");
    Harness h;
    const size_t updates = h.mirror.stat_updates.size();
    const size_t room = Connection::kMaxUnackedReliable - h.conn.unacked_reliable(h.pawn_ch);
    clog_channel(h, h.pawn_ch, room);
    CHECK(h.conn.unacked_reliable(h.pawn_ch) == Connection::kMaxUnackedReliable, "(the pawn channel's window is full)");
    h.client_sends({h.client.actor(h.pawn_ch, item_used(4, 2, guid_n(102)), true)});
    CHECK(h.s->item_requests_applied() == 1 && h.s->stat_updates() == 1 && h.s->replies_pending() == 1 && h.mirror.stat_updates.size() == updates,
          "the chest comes off: the session's stats are changed at once, and the client has not heard yet: the update waits");
    CHECK(!stats_match(h), "(the client's arrays are still the old ones)");
    h.settle();
    CHECK(h.s->replies_pending() == 0 && !h.s->failed() && h.mirror.stat_updates.size() == updates + 1, "once the client acknowledges, one update goes out");
    CHECK(stats_match(h) && mirror_matches(h) && gear_matches(h) && h.mirror.unreadable == 0, "and the client's stats, storages and gear are the session's");
    // a second equip while the first still waits: the stats are one update, with both changes
    Harness g;
    clog_channel(g, g.pawn_ch, Connection::kMaxUnackedReliable - g.conn.unacked_reliable(g.pawn_ch));
    const size_t u0 = g.mirror.stat_updates.size();
    g.client_sends({g.client.actor(g.pawn_ch, item_used(4, 2, guid_n(102)), true)});
    g.client_sends({g.client.actor(g.pawn_ch, item_used(3, 3, guid_n(203)), true)});   // the heavy chest from bag slot 3 into Chest
    g.settle();
    CHECK(g.s->stat_updates() == 2 && g.mirror.stat_updates.size() <= u0 + 2 && stats_match(g) && gear_matches(g) && mirror_matches(g),
          "two equips behind a full window: the client ends with the session's stats, gear and storages");
}

static void test_stats_through_the_runtime() {
    std::printf("stats: MaxStamina goes through the ability runtime (a Rest has started it) and clamps its Stamina\n");
    constexpr int64_t kStamina = 6064629575339934476ll;
    std::vector<svc::InventoryItem> items = bard_items();
    for (svc::InventoryItem& it : items) {
        if (it.container == Bag && it.item_record_id == fi::kRingA) {   // ring A (MaxStamina +50), worn from the join
            it.container = Worn;
            it.slot = 10;
        }
    }
    Harness h(record_with(items));
    CHECK(client_stat(h, kStamina) == 150.0f && client_stat(h, content_fixture::kMaxStamina) == 150.0f && stats_match(h), "joined wearing ring A: Stamina and MaxStamina are 150 on the client");
    // a Rest starts the runtime and costs nothing
    const emit::FIntrepidNetworkGUID ability = h.s->bootstrap().setup().guids.ability;
    const svc::InventoryItem* scepter = h.s->inventory().at(Worn, 15);
    CHECK(h.s->abilities() && h.s->abilities()->stamina() == 150 && scepter != nullptr, "(the runtime exists from the first tick and started from the pawn values: Stamina 150)");
    if (!scepter) return;
    h.request(trigger_with_item(ability, content::kGuidRest, 5, 15, items::to_instance(*scepter), 4), h.pawn_ch);
    CHECK(h.s->abilities() && h.s->abilities()->stamina() == 150 && h.s->abilities()->max_stamina() == 150 && h.s->abilities()->resting(),
          "the runtime holds 150 and 150 and the Rest is on");
    // the ring comes off: MaxStamina 100, and the runtime clamps Stamina to it
    h.request(item_used(4, 10, guid_n(202)), h.pawn_ch);
    CHECK(h.s->item_requests_applied() == 1 && h.s->abilities()->max_stamina() == 100 && h.s->abilities()->stamina() == 100,
          "the ring off: the runtime's MaxStamina is 100 and its Stamina is clamped to 100");
    CHECK(client_stat(h, content_fixture::kMaxStamina) == 100.0f && client_stat(h, kStamina) == 100.0f && stats_match(h) && h.s->stat_updates() == 1 && !h.s->abilities_failed(),
          "the client has both at 100, the session's stats agree, one stat update, the abilities still on");
    // spend 50 on a Dodge, then put the ring back: the maximum rises, the Stamina is the runtime's and stays
    h.request(trigger_with_item(ability, content::kGuidDodge, 6, 15, items::to_instance(*scepter), 4), h.pawn_ch);
    const float after_dodge = client_stat(h, kStamina);
    CHECK(after_dodge <= 50.0f && h.s->abilities()->stamina() <= 50, "(a Dodge took 50 Stamina)");
    h.request(item_used(3, 2, guid_n(202)), h.pawn_ch);
    CHECK(h.s->abilities()->max_stamina() == 150 && client_stat(h, content_fixture::kMaxStamina) == 150.0f && h.s->abilities()->stamina() <= 50 &&
              client_stat(h, kStamina) == static_cast<float>(h.s->abilities()->stamina()) && h.mirror.unreadable == 0,
          "the ring back on: MaxStamina is 150 again and Stamina is not raised by it: the client's is the runtime's");
    CHECK(h.s->stat_updates_failed() == 0 && !h.s->failed(), "no stat update failed");
}

static void test_stats_follow_the_rod() {
    std::printf("stats: the fishing rod (a stat that replicates base and equipment) off and on\n");
    Harness h;
    const sg::CharacterStats* cs = h.s->character_stats();
    for (const char* name : kRodStats) {
        const sg::StatValue* v = cs->find(guid_named(h, name));
        CHECK(v && v->buckets() && v->replication == 1, (std::string(name) + ": an Owner stat that replicates base and equipment").c_str());
    }
    const int64_t power = guid_named(h, "Artisan_Gathering_Fishing_Sport_Power");
    const float base = cs->find(power)->base;
    CHECK(cs->find(power)->equip == 100.0f && cs->find(power)->value == base + 100.0f && stats_match(h), "at the join the rod's 100 is in Power's equipment, and the client's item has base, equipment and value");
    const size_t updates = h.mirror.stat_updates.size();
    h.request_both(item_used(4, 35, guid_n(135)), item_activate(4, 35, guid_n(135)));
    CHECK(h.mirror.stat_updates.size() == updates + 1, "the rod off: one stat update");
    std::string why;
    CHECK(stats_match(h, &why), "the client's arrays (value, base, equipment) are the session's after the rod is off");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    if (h.mirror.stat_updates.size() == updates + 1) {
        const Mirror::StatUpdate& u = h.mirror.stat_updates.back();
        const auto it = u.changed.find(kArrays[0]);
        CHECK(it != u.changed.end() && it->second.count(power) == 1 && u.deleted == 0, "Power is a delta of the Owner array");
        const auto lure = it != u.changed.end() ? it->second.count(guid_named(h, kRodStats[0])) : 0;
        CHECK(lure == 0, "and a bucket stat the rod does not touch is not");
    }
    CHECK(cs->find(power)->equip == 0 && cs->find(power)->value == base && client_stat(h, power) == base, "Power is its base again, on the client too");
    h.request_both(item_used(3, 4, guid_n(135)), item_activate(3, 4, guid_n(135)));
    CHECK(stats_match(h, &why), "and after it is back on");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    CHECK(cs->find(power)->equip == 100.0f && cs->find(power)->base == base && client_stat(h, power) == base + 100.0f, "Power has the rod's 100 in its equipment again, the base untouched");
}

/// A stat whose replication is 0 (no array of the pawn holds it: the real rods give Size_Small, Type_Fish01 ...) moves with gear next to the stats
/// that replicate. The session keeps it in its stats and sends nothing for it: it must not be looked up in the pawn's arrays (that fails, and the
/// whole update with it).
static void test_stats_of_replication_zero_are_not_sent() {
    std::printf("stats: a rod that moves a stat no array holds (Size_Small) next to Power\n");
    std::vector<svc::InventoryItem> items = bard_items();
    for (svc::InventoryItem& it : items) {
        if (it.container == Worn && it.slot == 35) it.item_record_id = fi::kSizeRod;
    }
    Harness h(record_with(items));
    const sg::CharacterStats* cs = h.s->character_stats();
    const int64_t power = content_fixture::kFishingPower, size = content_fixture::kSizeSmall;
    CHECK(cs->find(size) && cs->find(size)->replication == 0 && cs->find(size)->value == 7.0f && cs->find(power)->equip == 100.0f && stats_match(h),
          "joined wearing the size rod: Size_Small is 7 (replication 0), Power has its 100, and the client has what replicates");
    CHECK(std::isnan(client_stat(h, size)), "(the client's arrays hold no item for Size_Small)");
    const float base = cs->find(power)->base;
    const size_t updates = h.mirror.stat_updates.size();
    h.request_both(item_used(4, 35, guid_n(135)), item_activate(4, 35, guid_n(135)));
    CHECK(h.s->inventory().at(Worn, 35) == nullptr, "the rod is off");
    CHECK(h.s->stat_updates_failed() == 0 && h.s->stat_updates() == 1 && h.mirror.stat_updates.size() == updates + 1,
          "the rod off: no failed update, one update (Power moved)");
    std::string why;
    CHECK(cs->find(size)->value == 0.0f && cs->find(power)->equip == 0.0f && cs->find(power)->value == base && stats_match(h, &why),
          "Size_Small is 0 in the session, Power is its base, and the client has the session's stats");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    if (h.mirror.stat_updates.size() == updates + 1) {
        const Mirror::StatUpdate& u = h.mirror.stat_updates.back();
        const auto it = u.changed.find(kArrays[0]);
        CHECK(it != u.changed.end() && it->second.count(power) == 1 && it->second.count(size) == 0 && u.deleted == 0, "the update carries Power and no item for Size_Small");
    }
    CHECK(std::isnan(client_stat(h, size)), "and still no item for Size_Small on the client");
    h.request_both(item_used(3, 4, guid_n(135)), item_activate(3, 4, guid_n(135)));
    CHECK(h.s->stat_updates_failed() == 0 && h.s->stat_updates() == 2 && cs->find(size)->value == 7.0f && cs->find(power)->equip == 100.0f && stats_match(h, &why),
          "the rod back on: no failure, Size_Small is 7 again, Power has its 100, the client agrees");
    CHECK(!h.s->failed() && !h.s->abilities_failed() && h.mirror.unreadable == 0, "the session carries on");
}

/// Gear that moves only stats of replication 0: nothing is sent, nothing fails, and the session's stats are the new ones all the same (they are the
/// base of the next change).
static void test_gear_that_moves_only_unreplicated_stats() {
    std::printf("stats: ring B (it moves only Size_Small, a stat no array holds) on and off\n");
    std::vector<svc::InventoryItem> items = bard_items();
    items.push_back(make_item(Bag, 4, fi::kRingB, 212));
    Harness h(record_with(items));
    const sg::CharacterStats* cs = h.s->character_stats();
    const int64_t size = content_fixture::kSizeSmall;
    CHECK(cs->find(size) && cs->find(size)->value == 0.0f && stats_match(h), "(joined: Size_Small is 0)");
    const size_t updates = h.mirror.stat_updates.size();
    h.request(item_used(3, 4, guid_n(212)), h.pawn_ch);
    CHECK(h.s->inventory().at(Worn, 10) != nullptr, "ring B is worn (RingRight)");
    CHECK(h.s->stat_updates_failed() == 0 && h.s->stat_updates() == 0 && h.mirror.stat_updates.size() == updates, "no failed update, no stat update sent");
    CHECK(cs->find(size)->value == 7.0f && cs->find(size)->equip == 7.0f && stats_match(h), "Size_Small is 7 in the session all the same (the next diff starts from it)");
    h.request(item_used(4, 10, guid_n(212)), h.pawn_ch);
    CHECK(h.s->stat_updates_failed() == 0 && h.s->stat_updates() == 0 && h.mirror.stat_updates.size() == updates && cs->find(size)->value == 0.0f && stats_match(h),
          "ring B off: nothing failed, nothing sent, Size_Small is 0 again");
    CHECK(!h.s->failed() && h.mirror.unreadable == 0, "the session carries on");
}
// (CoA : C-Y-B)

/// Two earrings give Hook_Rate +150 and +200, a stat clamped to 100: wearing the second changes the equipment contribution (150 -> 350) and not the
/// value (100 either way). The client must hear of it all the same.
static void test_stats_equipment_changes_with_the_value_clamped() {
    std::printf("stats: a change of the equipment contribution alone (the value is clamped) is sent\n");
    std::vector<svc::InventoryItem> items = bard_items();
    items.push_back(make_item(Worn, 14, fi::kEarLeftFirst, 210));   // Hook_Rate +150: value 100, equipment 150
    items.push_back(make_item(Bag, 4, fi::kEarRightFirst, 211));    // Hook_Rate +200
    Harness h(record_with(items));
    const sg::CharacterStats* cs = h.s->character_stats();
    const int64_t hook = content_fixture::kHookRate;
    CHECK(cs->find(hook) && cs->find(hook)->value == 100.0f && cs->find(hook)->equip == 150.0f && stats_match(h),
          "joined wearing the first earring: Hook_Rate is 100 (clamped), its equipment 150, and the client has them");
    const float base_before = cs->find(hook)->base;
    const size_t updates = h.mirror.stat_updates.size();
    h.request(item_used(3, 4, guid_n(211)), h.pawn_ch);
    CHECK(cs->find(hook)->value == 100.0f && cs->find(hook)->equip == 350.0f && cs->find(hook)->base == base_before, "the second earring: still 100, the equipment 350, the base untouched");
    CHECK(h.mirror.stat_updates.size() == updates + 1 && h.s->stat_updates() == 1, "one stat update goes out, though no value moved");
    std::string why;
    CHECK(stats_match(h, &why), "and the client's equipment is 350, as the session's");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    CHECK(client_stat(h, hook) == 100.0f, "(the client's value is still 100)");
    // and back: the equipment falls to 200, the value stays
    h.request(item_used(4, 14, guid_n(210)), h.pawn_ch);
    CHECK(cs->find(hook)->value == 100.0f && cs->find(hook)->equip == 200.0f && stats_match(h, &why), "the first earring off: equipment 200, value 100, the client agrees");
}

/// Stamina is the ability runtime's: after two Dodges it is low, and a MaxStamina item coming off, which would make the engine clamp its own Stamina,
/// must not set the pawn's Stamina to the engine's value.
static void test_stamina_low_after_dodges_is_not_refilled_by_gear() {
    std::printf("stats: a ring of MaxStamina off while the runtime's Stamina is low (two Dodges)\n");
    constexpr int64_t kStamina = 6064629575339934476ll;
    std::vector<svc::InventoryItem> items = bard_items();
    for (svc::InventoryItem& it : items) {
        if (it.container == Bag && it.item_record_id == fi::kRingA) {   // ring A (MaxStamina +50), worn from the join
            it.container = Worn;
            it.slot = 10;
        }
    }
    Harness h(record_with(items));
    const emit::FIntrepidNetworkGUID ability = h.s->bootstrap().setup().guids.ability;
    const svc::InventoryItem* scepter = h.s->inventory().at(Worn, 15);
    CHECK(h.s->abilities() && scepter && h.s->abilities()->stamina() == 150, "(joined wearing ring A: Stamina 150, the runtime is up)");
    if (!scepter) return;
    h.request(trigger_with_item(ability, content::kGuidDodge, 6, 15, items::to_instance(*scepter), 4), h.pawn_ch);
    CHECK(h.s->abilities()->stamina() <= 100, "(the first Dodge took 50)");
    for (int i = 0; i < 40; ++i) h.step();   // 0.8 s: past the Dodge's 0.65 s cooldown
    h.request(trigger_with_item(ability, content::kGuidDodge, 7, 15, items::to_instance(*scepter), 4), h.pawn_ch);
    const double low = h.s->abilities()->stamina();
    CHECK(low <= 55, "(the second Dodge landed too: Stamina is about 50)");
    CHECK(client_stat(h, kStamina) == static_cast<float>(low), "(the client has the runtime's Stamina)");
    const size_t updates = h.s->stat_updates();
    h.request(item_used(4, 10, guid_n(202)), h.pawn_ch);
    CHECK(h.s->stat_updates() == updates + 1 && h.s->abilities()->max_stamina() == 100, "the ring off: MaxStamina is 100 in the runtime");
    CHECK(h.s->abilities()->stamina() <= low, "the runtime's Stamina is not raised (the engine's own would be 100)");
    CHECK(client_stat(h, kStamina) <= static_cast<float>(low) && client_stat(h, kStamina) == static_cast<float>(h.s->abilities()->stamina()),
          "and neither is the client's: it is the runtime's");
    CHECK(client_stat(h, content_fixture::kMaxStamina) == 100.0f && !h.s->abilities_failed() && h.s->stat_updates_failed() == 0, "MaxStamina is 100 on the client; nothing failed");
}

/// A stat program that faults for the worn gear (the shirt's Constitution +1e39 overflows a float32) gives stats that are not the character's:
/// the join refuses them (test_worldd_character_setup) and a gear change does not send them.
static void test_stats_of_a_faulted_run_are_not_sent() {
    std::printf("stats: a change of gear whose stat run faults sends nothing and leaves the stats as the client has them\n");
    std::vector<svc::InventoryItem> items = bard_items();
    items.push_back(make_item(Bag, 4, fi::kShirt, 205));
    Harness h(record_with(items));
    const sg::CharacterStats* cs = h.s->character_stats();
    const std::vector<sg::StatValue> at_join = cs->values();
    const size_t updates = h.mirror.stat_updates.size();
    CHECK(stats_match(h) && cs->faults() == 0, "(joined: the client has the stats, no fault)");
    h.request(item_used(3, 4, guid_n(205)), h.pawn_ch);
    CHECK(h.s->inventory().at(Worn, 19) != nullptr, "the shirt is worn (the item rules take it)");
    CHECK(h.s->stat_updates_failed() == 1 && h.s->stat_updates() == 0 && h.mirror.stat_updates.size() == updates, "its stat run faulted: counted as a failed update, nothing is sent");
    bool same = cs->values().size() == at_join.size();
    for (size_t i = 0; same && i < at_join.size(); ++i) same = bits_of(at_join[i].value) == bits_of(cs->values()[i].value);
    CHECK(same && cs->faults() == 0 && stats_match(h), "the session's stats are still the client's: the faulted values were not kept");
    CHECK(!h.s->failed() && h.mirror.unreadable == 0, "the session carries on");
    // taking the shirt off: the run is clean again and there is nothing to change
    h.request(item_used(4, 19, guid_n(205)), h.pawn_ch);
    CHECK(h.s->stat_updates_failed() == 1 && h.s->stat_updates() == 0 && stats_match(h), "the shirt off: no failure, no change");
}

/// The same when the clamp hides the overflow from the VALUE: the cursed earring gives Hook_Rate +1e39, a stat held to 100, so the value stays 100 and only
/// the equipment's sum (which the client is sent too) is beyond a float32. The run's fault must come from it, and nothing that is not a finite float
/// may reach the client's arrays or the session's stats (a stored infinity would make the character's next login refused).
static void test_equipment_overflow_behind_a_clamp_is_not_sent() {
    std::printf("stats: an equipment sum no float32 holds, behind a clamp (Hook_Rate), sends nothing\n");
    std::vector<svc::InventoryItem> items = bard_items();
    items.push_back(make_item(Bag, 4, fi::kCursedEarring, 206));
    Harness h(record_with(items));
    const sg::CharacterStats* cs = h.s->character_stats();
    const int64_t hook = content_fixture::kHookRate;
    const std::vector<sg::StatValue> at_join = cs->values();
    const size_t updates = h.mirror.stat_updates.size();
    CHECK(stats_match(h) && cs->faults() == 0 && cs->find(hook)->equip == 0.0f, "(joined: the client has the stats, no fault)");
    h.request(item_used(3, 4, guid_n(206)), h.pawn_ch);
    CHECK(h.s->inventory().at(Worn, 13) != nullptr, "the earring is worn (the item rules take it)");
    CHECK(h.s->stat_updates_failed() == 1 && h.s->stat_updates() == 0 && h.mirror.stat_updates.size() == updates,
          "its stat run faulted (the equipment's sum, though Hook_Rate's value is a clamped 100): a failed update, nothing is sent");
    bool same = cs->values().size() == at_join.size();
    for (size_t i = 0; same && i < at_join.size(); ++i) same = bits_of(at_join[i].value) == bits_of(cs->values()[i].value) && bits_of(at_join[i].equip) == bits_of(cs->values()[i].equip);
    CHECK(same && cs->faults() == 0 && stats_match(h), "the session's stats are still the client's");
    bool finite = true;
    for (const sg::StatValue& v : cs->values()) finite = finite && std::isfinite(v.value) && std::isfinite(v.base) && std::isfinite(v.equip);
    for (const auto& [name, arr] : h.mirror.stat_items) {
        for (const auto& [id, item] : arr) {
            finite = finite && std::isfinite(std::bit_cast<float>(item.value));
            if (item.extended) finite = finite && std::isfinite(std::bit_cast<float>(item.base)) && std::isfinite(std::bit_cast<float>(item.equipment));
        }
    }
    CHECK(finite, "and nothing in them or in the client's arrays is an infinity or a NaN");
    CHECK(!h.s->failed() && h.mirror.unreadable == 0, "the session carries on");
}

/// The pawn refuses a stat change (here: its Owner array has lost the item of a stat): the session's stats stay what the client has, so that the next
/// change of gear is a diff against what the client knows, and the ability runtime holds nothing the client was not told.
static void test_stats_refused_by_the_pawn_stay_the_clients() {
    std::printf("stats: a change the pawn's arrays cannot take is not committed to the session\n");
    constexpr int64_t kMitigation = 109183607068294ll;
    {
        Harness h;
        const sg::CharacterStats* cs = h.s->character_stats();
        const float before = cs->find(kMitigation)->value;
        const std::vector<sg::StatValue> at_join = cs->values();
        CHECK(drop_owner_stat_item(h, kMitigation), "(the pawn's Owner array lost the mitigation item)");
        const size_t updates = h.mirror.stat_updates.size();
        h.request_both(item_used(4, 2, guid_n(102)), item_activate(4, 2, guid_n(102)));
        CHECK(h.s->inventory().at(Worn, 2) == nullptr, "the chest is off (the item rules do not care)");
        CHECK(h.s->stat_updates_failed() == 1 && h.s->stat_updates() == 0, "the pawn refused the stats: a failed update");
        bool sent = false;   // (the pawn's array was cut by this test: the client is told of that deletion, and of no stat change)
        for (size_t i = updates; i < h.mirror.stat_updates.size(); ++i) sent = sent || !h.mirror.stat_updates[i].changed.empty();
        CHECK(!sent, "...and no stat value is sent");
        bool same = cs->values().size() == at_join.size();
        for (size_t i = 0; same && i < at_join.size(); ++i) same = bits_of(at_join[i].value) == bits_of(cs->values()[i].value);
        CHECK(same && cs->find(kMitigation)->value == before, "the session's stats are as the client has them (the chest's 20 is still in): not committed");
        CHECK(!h.s->failed(), "the session carries on");
    }
    // the same for a stat the ability runtime holds: ring A (MaxStamina +50) comes off and the pawn refuses; the runtime keeps 150
    {
        std::vector<svc::InventoryItem> items = bard_items();
        for (svc::InventoryItem& it : items) {
            if (it.container == Bag && it.item_record_id == fi::kRingA) {
                it.container = Worn;
                it.slot = 10;
            }
        }
        Harness h(record_with(items));
        const sg::CharacterStats* cs = h.s->character_stats();
        CHECK(h.s->abilities() && h.s->abilities()->max_stamina() == 150 && drop_owner_stat_item(h, content_fixture::kMaxStamina), "(joined with ring A; the pawn lost MaxStamina's item)");
        h.request(item_used(4, 10, guid_n(202)), h.pawn_ch);
        CHECK(h.s->inventory().at(Worn, 10) == nullptr && h.s->stat_updates_failed() == 1 && h.s->stat_updates() == 0, "the ring is off, the stat update failed");
        CHECK(h.s->abilities()->max_stamina() == 150 && h.s->abilities()->stamina() == 150, "the runtime holds MaxStamina 150 and Stamina 150 still: it takes back what the client was not told");
        CHECK(cs->find(content_fixture::kMaxStamina)->value == 150.0f, "and so do the session's stats");
        CHECK(!h.s->failed() && !h.s->abilities_failed(), "the session and its abilities carry on");
    }
}

static void test_d1_join_has_the_tracker() {
    std::printf("plan D1: the join carries the XPTracker\n");
    Harness h(record_with_scrolls());
    CHECK(h.mirror.unreadable == 0 && h.mirror.tracker_updates == 1, "the join's XPTracker chain reads: one tracker update");
    const auto xp = h.mirror.tracker.experience(adventuring_id());
    const auto debt = h.mirror.tracker.experience_debt(adventuring_id());
    CHECK(xp && *xp == 0 && debt && *debt == 0 && !h.mirror.tracker.purchased_ranks(universal_id()), "a new character: Adventuring 0 XP, debt 0, no Universal rank");
    CHECK(h.s->progress() == (leveling::Progress{1, 0, 0}) && h.s->class_id() == 2 && h.s->universal_ranks().empty(), "the session plays level 1, 0 XP, a Bard");
    CHECK(!h.got.empty() && h.got.back().channel == h.pc_ch && h.got.size() == 18, "the XPTracker is the join's last chain, on the PlayerController's channel (18 with this record's two Add chains)");
    CHECK(h.sink.progress.empty() && !h.s->progress_changed(), "nothing is saved at the join");
}

static void test_d1_level_scroll() {
    std::printf("plan D1: the level-10 scroll, then the level-25 scroll\n");
    Harness h(record_with_scrolls());
    const sg::CharacterStats* cs = h.s->character_stats();
    const float max_stamina_before = cs->find(content::kGuidMaxStamina)->value;
    const size_t chains = h.got.size();
    const size_t stat_updates = h.mirror.stat_updates.size();
    h.request_both(item_used(3, 4, guid_n(210)), item_activate(3, 4, guid_n(210)));
    CHECK(h.s->uses_applied() == 1 && h.s->uses_refused() == 0 && h.mirror.unreadable == 0, "the scroll is used: one use applied, everything the server sent reads");
    CHECK(h.s->progress() == (leveling::Progress{10, 418410, 0}) && h.s->levels_gained() == 9, "level 10, 418,410 XP (curve(10) + 10), no debt");
    CHECK(h.s->inventory().at(Bag, 4) == nullptr && mirror_matches(h), "the scroll is gone from bag slot 4, and the client's storages agree");
    const auto xp = h.mirror.tracker.experience(adventuring_id());
    const auto ranks = h.mirror.tracker.purchased_ranks(universal_id());
    CHECK(xp && *xp == 418410 && ranks && ranks->size() == 2 && (*ranks)[0].guid == gm::kSprint1Rank && (*ranks)[1].guid == gm::kStamBoost1Rank &&
              (*ranks)[0].type_id == content::kTypeSkillRank,
          "the client's XPTracker: Adventuring 418,410 and the Universal list with Sprint Training I and Endurance Training I");
    CHECK(h.mirror.level == 10 && h.mirror.level_ups == (std::vector<int>{10}), "the pawn's Level is 10 and BroadcastPlayLevelUpEffects(Adventuring, 10) was sent");
    CHECK(h.s->universal_ranks() == (std::vector<int64_t>{gm::kSprint1Rank, gm::kStamBoost1Rank}), "the session holds the two ranks");
    const auto calls = pc_calls_since(h, chains);
    CHECK(count_calls(calls, "ClientUpdateSkillOnActionbar") == 5 && count_calls(calls, "ClientReceiveStorageEvent") == 1,
          "five ClientUpdateSkillOnActionbar calls (Sprint Training I and Endurance Training I of the Universal tree, Flourish, Resonant Weapon and Fortissimo of the Bard's) and the one storage event (the Remove of the scroll)");
    CHECK(h.mirror.events.size() == 25 + 1 && h.mirror.events.back().type == static_cast<uint8_t>(repl::StorageEventType::Remove), "the event is a Remove");
    std::string why;
    CHECK(stats_match(h, &why) && h.mirror.stat_updates.size() == stat_updates + 1, "the stats of level 10 went out in one update and the client's arrays are the session's");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    const float max_stamina_after = cs->find(content::kGuidMaxStamina)->value;
    CHECK(max_stamina_after > max_stamina_before && cs->level() == 10 && cs->passives().size() == 1 && cs->passives()[0].mods.size() == 1 && cs->passives()[0].mods[0].value == 10,
          "MaxStamina rose (the level, and Endurance Training I's +10 is among the engine's inputs, as an effect)");
    CHECK(h.mirror.effects_added == 3 && h.mirror.effects_removed == 0, "three CurrentEffects items: the granted passives (Sprint Training's 1 s marker, Endurance Training, Resonant Weapon)");
    size_t infinite = 0, markers = 0;
    for (const auto& [id, e] : h.mirror.effect_items) (e.duration > 1e30f ? infinite : markers) += e.duration == 1.0f || e.duration > 1e30f ? 1 : 0;
    CHECK(infinite == 2 && markers == 1, "two of them infinite (FLT_MAX: the record has no duration), one a 1 s marker (Sprint Training's effect lasts 1 s)");
    CHECK(h.sink.progress.size() == 1 && h.sink.progress[0].second.level == 10 && h.sink.progress[0].second.class_id == 2 &&
              h.sink.progress[0].second.experience.size() == 1 && h.sink.progress[0].second.experience[0].xp == 418410 &&
              h.sink.progress[0].second.experience[0].leveling_type_guid == content::kGuidAdventuring,
          "the progress is handed to the sink at once: level 10, Bard, Adventuring 418,410");
// C.Y.B.CoA

    // the level-25 scroll: 15 levels more, three grants (15, 20, 25)
    const size_t chains2 = h.got.size();
    h.request_both(item_used(3, 5, guid_n(211)), item_activate(3, 5, guid_n(211)));
    CHECK(h.s->progress() == (leveling::Progress{25, 418410 + 14295400 - 418400 + 10, 0}), "level 25, the total raised by curve(25) - curve(10) + 10");
    const auto ranks2 = h.mirror.tracker.purchased_ranks(universal_id());
    CHECK(ranks2 && ranks2->size() == 4 && h.mirror.level == 25 && h.mirror.level_ups == (std::vector<int>{10, 25}), "four Universal ranks (Guard Training I at 15 and Sprint Training II at 20 are the new ones), Level 25, a second broadcast");
    CHECK(count_calls(pc_calls_since(h, chains2), "ClientUpdateSkillOnActionbar") == 2 && stats_match(h) && h.sink.progress.size() == 2, "two more skill calls, the stats agree, saved again");
    // a level-10 scroll at level 25 would be refused by its predicate (the bag has none left: the hostile test covers it with a fresh record)
    h.s->finish("end");
    CHECK(h.sink.progress.size() == 3 && h.sink.inventories.size() == 1, "the end hands the progress over once more, and the inventory");
}

static void test_d1_class_scroll() {
    std::printf("plan D1: the class scrolls\n");
    Harness h(record_with_scrolls());
    const sg::CharacterStats* cs = h.s->character_stats();
    const float strength_bard = cs->find(109183598614138ll)->value;
    // the Bard scroll for a Bard: refused, nothing consumed
    h.request_both(item_used(3, 7, guid_n(213)), item_activate(3, 7, guid_n(213)));
    CHECK(h.s->uses_refused() == 1 && h.s->uses_applied() == 0 && h.s->inventory().at(Bag, 7) && h.s->class_id() == 2 && mirror_matches(h),
          "the Bard scroll for a Bard is refused, the scroll stays");
    // the Tank scroll
    const size_t stat_updates = h.mirror.stat_updates.size();
    h.request_both(item_used(3, 6, guid_n(212)), item_activate(3, 6, guid_n(212)));
    CHECK(h.s->uses_applied() == 1 && h.s->class_id() == 7 && cs->class_enum() == 7 && h.s->inventory().at(Bag, 6) == nullptr, "the Tank scroll: the class is Tank (7), the scroll consumed");
    CHECK(h.mirror.stat_updates.size() == stat_updates + 1 && stats_match(h, nullptr, true) && cs->find(109183598614138ll)->value != strength_bard, "the stats are a Tank's now (Strength differs), and the client has them");
    CHECK(h.s->bootstrap().setup().class_record_guid == 108640201692798ll, "CombatInfo.PrimaryClassId is the Tank's record");
    CHECK(h.s->progress() == (leveling::Progress{1, 0, 0}) && h.mirror.level_ups.empty() && h.mirror.level == 1, "no XP, no level-up");
    CHECK(h.sink.progress.size() == 1 && h.sink.progress[0].second.class_id == 7 && h.sink.progress[0].second.level == 1, "the progress is saved with class 7");
    // and back to Bard with the Bard scroll
    h.request_both(item_used(3, 7, guid_n(213)), item_activate(3, 7, guid_n(213)));
    CHECK(h.s->class_id() == 2 && cs->find(109183598614138ll)->value == strength_bard && stats_match(h, nullptr, true), "the Bard scroll now works: a Bard again, the stats back (the Tank's own resource keeps its item on the client)");
}

static void test_d1_gear_and_consumables() {
    std::printf("plan D1: the gear and consumables scrolls\n");
    Harness h(record_with_scrolls());
    const size_t chains = h.got.size();
    const size_t stat_updates = h.mirror.stat_updates.size();
    h.request_both(item_used(3, 8, guid_n(214)), item_activate(3, 8, guid_n(214)));
    const svc::InventoryItem* chest = h.s->inventory().at(Bag, 8);
    const svc::InventoryItem* legs = h.s->inventory().at(Bag, 12);
    CHECK(h.s->uses_applied() == 1 && chest && chest->item_record_id != gm::kGear01 && h.s->inventory().count(Bag) == 13, "the gear scroll is consumed: 12 bag items became 13");
    CHECK(chest && chest->item_record_id == fi::kChest && chest->durability == 11 && legs && legs->item_record_id == fi::kLegs,
          "the chest took the scroll's slot (the lowest free) and the legs the next free slot, with the record's durability");
    CHECK(mirror_matches(h) && count_calls(pc_calls_since(h, chains), "ClientReceiveStorageEvent") == 3, "a Remove and two Adds; the client's bag agrees");
    CHECK(chest->instance_guid != legs->instance_guid && chest->instance_guid.size() == 32, "fresh instances with their own guids");
    CHECK(h.s->progress() == (leveling::Progress{1, 0, 0}) && h.sink.progress.empty() && h.mirror.stat_updates.size() == stat_updates, "no XP, no save of progress, no stats");
    h.request_both(item_used(3, 9, guid_n(215)), item_activate(3, 9, guid_n(215)));
    const svc::InventoryItem* potions = h.s->inventory().at(Bag, 9);
    CHECK(h.s->uses_applied() == 2 && potions && potions->item_record_id == fi::kPotion && potions->quantity == 20 && mirror_matches(h), "the consumables scroll: a stack of 20 potions where it was");
    // a scroll whose archetype does not consume it
    h.request_both(item_used(3, 11, guid_n(217)), item_activate(3, 11, guid_n(217)));
    const svc::InventoryItem* keep = h.s->inventory().at(Bag, 11);
    CHECK(h.s->uses_applied() == 3 && keep && keep->item_record_id == gm::kKeep && keep->instance_guid == guid_n(217) && h.s->inventory().count(Bag) == 14, "the keep scroll stays, its potions arrive");
    h.s->finish("end");
    CHECK(h.sink.inventories.size() == 1 && h.sink.inventories[0].items.size() == h.s->inventory().size(), "the end saves the inventory with the new items");
}
// (C Y B + CoA)

static void test_d1_refusals() {
    std::printf("plan D1: refused uses change nothing\n");
    Harness h(record_with_scrolls());
    const items::Inventory before = h.s->inventory();
    const auto progress = h.s->progress();
    size_t refused = 0;
    const auto refusal = [&](const char* what, const BunchWriter& req) {
        const size_t chains = h.got.size();
        h.request_both(req, req);
        ++refused;
        CHECK(h.s->uses_refused() + h.s->item_requests_refused() >= refused && h.s->uses_applied() == 0 && h.s->inventory() == before && h.s->progress() == progress &&
                  h.sink.progress.empty() && h.mirror.level_ups.empty(),
              what);
        (void)chains;
    };
    refusal("an action of another type (Callout): refused", item_used(3, 10, guid_n(216)));
    refusal("a stale instance (another guid in the slot): refused", item_used(3, 4, guid_n(999)));
    refusal("an empty slot: refused", item_used(3, 20, guid_n(210)));
    refusal("a slot past the bag: refused", item_used(3, 70, guid_n(210)));
    CHECK(h.mirror.tracker_updates == 1, "no XPTracker update went out");
    // a scroll for a level the character has: a level-10 record using the level-10 scroll
    {
        svc::Character r = record_with_scrolls();
        r.level = 12;
        Harness at12(r);
        at12.request_both(item_used(3, 4, guid_n(210)), item_activate(3, 4, guid_n(210)));
        CHECK(at12.s->uses_refused() == 1 && at12.s->inventory().at(Bag, 4) && at12.s->progress().level == 12, "the level-10 scroll at level 12 is refused and stays");
        CHECK(g_log.str().find("below level 10") != std::string::npos, "the log says why");
    }
    // a used-up stack: the consumed scroll's slot and guid again
    {
        Harness g(record_with_scrolls());
        g.request_both(item_used(3, 4, guid_n(210)), item_activate(3, 4, guid_n(210)));
        const auto p = g.s->progress();
        g.request_both(item_used(3, 4, guid_n(210)), item_activate(3, 4, guid_n(210)));
        CHECK(g.s->uses_applied() == 1 && g.s->progress() == p && g.s->item_requests_refused() == 1, "the scroll used up: the slot is empty, the second use is refused");
    }
    // a full bag: the gear scroll needs two free slots and the scroll's own
    {
        std::vector<svc::InventoryItem> items = bard_items_with_scrolls();
        for (int slot = 12; slot < 70; ++slot) items.push_back(make_item(Bag, slot, fi::kPotion, 300 + static_cast<uint32_t>(slot)));
        Harness full(record_with(items));
        full.request_both(item_used(3, 8, guid_n(214)), item_activate(3, 8, guid_n(214)));
        CHECK(full.s->uses_refused() == 1 && full.s->inventory().at(Bag, 8) && full.s->inventory().at(Bag, 8)->item_record_id == gm::kGear01, "a full bag: the gear scroll is refused and stays");
        full.request_both(item_used(3, 4, guid_n(210)), item_activate(3, 4, guid_n(210)));
        CHECK(full.s->uses_applied() == 1 && full.s->progress().level == 10, "a level scroll needs no room: used");
    }
    // spam: a burst of uses within the item budget, the rest dropped and counted
    {
        Harness spam(record_with_scrolls());
        std::vector<fake::Bunch> bunches;
        for (int i = 0; i < 12; ++i) bunches.push_back(spam.client.actor(spam.pawn_ch, item_used(3, 10, guid_n(216)), true));
        spam.client_sends(std::move(bunches));
        spam.settle();
        CHECK(spam.s->requests_dropped() >= 4 && spam.s->uses_refused() <= PlayerSession::kItemBurst && !spam.s->failed() && spam.s->inventory() == before,
              "12 uses at once: at most the burst are judged, the rest dropped, nothing changes");
    }
}

static void test_d1_relog() {
    std::printf("plan D1: a record with a level, XP and a class carries them to the join\n");
    svc::Character r = record_with_scrolls();
    r.level = 10;
    r.experience.push_back({content::kGuidAdventuring, 500000, 7});
    Harness h(r);
    CHECK(h.s->progress() == (leveling::Progress{10, 500000, 7}) && h.s->universal_ranks().size() == 2, "level 10 with its XP row: 500,000 XP, debt 7, two ranks granted");
    const auto xp = h.mirror.tracker.experience(adventuring_id());
    const auto debt = h.mirror.tracker.experience_debt(adventuring_id());
    const auto ranks = h.mirror.tracker.purchased_ranks(universal_id());
    CHECK(xp && *xp == 500000 && debt && *debt == 7 && ranks && ranks->size() == 2, "the join's XPTracker says so, the Universal list included");
    // (the mirror reads updates, not the pawn's open: the Level of the join is read from the pawn's state, which is what the open carried)
    const repl::Subobject* base_info = h.s->bootstrap().pawn().find(h.s->bootstrap().setup().guids.base_character_info);
    const repl::Value* level_value = base_info ? base_info->obj.state.get(*base_info->obj.schema, "Level") : nullptr;
    const int64_t* pawn_level = level_value ? level_value->get_if<int64_t>() : nullptr;
    CHECK(pawn_level && *pawn_level == 10 && h.s->character_stats()->level() == 10 && h.s->character_stats()->passives().size() == 1, "the pawn's Level is 10 and the stats were computed with Endurance Training I");
    // a record whose XP trails its level: the threshold
    svc::Character t = record_with_scrolls();
    t.level = 5;
    t.experience.push_back({content::kGuidAdventuring, 100, 0});
    Harness h2(t);
    CHECK(h2.s->progress() == (leveling::Progress{5, 29900, 0}) && h2.s->universal_ranks() == (std::vector<int64_t>{gm::kSprint1Rank}), "a record with 100 XP at level 5 joins at level 5's threshold, Sprint Training I granted");
    // a Tank record
    svc::Character tk = record_with_scrolls();
    tk.class_id = 7;
    tk.class_name = "Tank";
    tk.archetype_id = 17754;
    Harness h3(tk);
    CHECK(h3.s->class_id() == 7 && h3.s->character_stats()->class_enum() == 7, "a Tank record plays as a Tank");
}
// C | Y | B captures, CoA code

static void test_d1_saver_progress() {
    std::printf("plan D1: the progress reaches the character service through the saver\n");
    FakeCharacters api;
    {
        CharacterSaver saver(api, quick());
        Fixture fx;
        fx.world->set_position_sink(&saver);
        Connection conn{ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0};
        std::string error;
        auto s = PlayerSession::join(conn, *fx.world, record_with_scrolls(), identity(), 0, error);
        CHECK(s != nullptr, "(joined)");
        if (!s) return;
        svc::Progress p;
        p.level = 10;
        p.class_id = 2;
        p.experience.push_back({content::kGuidAdventuring, 418410, 0});
        saver.save_progress(kCyb, p);
        CHECK(wait_until([&] { return api.progress_count() == 1; }) && api.progress[0].first == kCyb && api.progress[0].second == p, "a progress handed to the saver reaches SaveProgress whole");
        CHECK(saver.progress_saved() == 1, "counted as saved");
    }
}

static void test_g2_join() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Gathering stage 2: the join's professions: skipped (no real content.db)\n");
        return;
    }
    std::printf("Gathering stage 2: the join lists the professions\n");
    // a new character: 22 entries, all Novice, in the order of the retail join; no profession XP
    {
        Harness h(record_with_artisan_scrolls({}), true, true, path);
        const professions::Book* book = h.fx.world->professions();
        CHECK(book && book->size() == 22 && h.s->professions().valid(), "the world and the session have the 22 professions");
        const auto certs = h.mirror.tracker.certifications();
        bool order = certs.size() == std::size(capture_leveling::kJoinCertifications), novice = true;
        for (size_t i = 0; order && i < certs.size(); ++i) {
            order = certs[i].key.guid == capture_leveling::kJoinCertifications[i].key && certs[i].key.type_id == content::kTypeLevelingTypeDef;
            novice = novice && certs[i].value == g2::kNovice;
        }
        CHECK(order && novice && certs.size() == 22, "the client's LevelingCertificationsFastMap has the 22 professions' leveling types in the retail join's order, each Novice");
        const auto xp = h.mirror.tracker.experience();
        CHECK(xp.size() == 1 && xp[0].key.guid == content::kGuidAdventuring, "the ExperienceFastMap has Adventuring only: a profession with no XP is not listed");
        bool all_novice = true;
        for (const professions::Profession& p : book->all()) all_novice = all_novice && h.s->professions().state(p.guid) == professions::State{};
        CHECK(all_novice, "every profession is Novice, level 1, no XP");
        CHECK(h.sink.progress.empty() && !h.s->progress_changed(), "nothing is saved at the join");
        CHECK(h.mirror.unreadable == 0 && h.mirror.tracker_updates == 1, "the join's XPTracker is still one chain");
    }
    // a character in the state of the retail join (1198 pkt 1510): its certification levels and its professions' XP
    {
        Harness probe(record_with_artisan_scrolls({}), true, true, path);
        const professions::Book& book = *probe.fx.world->professions();
        svc::Character c = record_with_artisan_scrolls({});
        for (const professions::Profession& p : book.all()) {
            int64_t cert = g2::kNovice, xp = 0;
            for (const auto& e : capture_leveling::kJoinCertifications)
                if (e.key == p.leveling_type) cert = e.value;
            for (const auto& e : capture_leveling::kJoinExperience)
                if (e.key == p.leveling_type) xp = e.value;
            const int tier = book.tier_of_guid(cert);
            c.professions.push_back({p.guid, tier, book.level_of(p, xp, tier), xp});
        }
        Harness h(c, true, true, path);
        const auto certs = h.mirror.tracker.certifications();
        bool same = certs.size() == std::size(capture_leveling::kJoinCertifications);
        for (size_t i = 0; same && i < certs.size(); ++i)
            same = certs[i].key.guid == capture_leveling::kJoinCertifications[i].key && certs[i].value == capture_leveling::kJoinCertifications[i].value;
        CHECK(same, "the join's LevelingCertificationsFastMap equals the retail join's: the same 22 keys in the same order, the same certification levels");
        std::map<int64_t, int64_t> want, got;
        for (const auto& e : capture_leveling::kJoinExperience)
            if (profession_name(book, e.key) != "?") want[e.key] = e.value;
        for (const auto& e : h.mirror.tracker.experience())
            if (profession_name(book, e.key.guid) != "?") got[e.key.guid] = e.value;
        CHECK(want.size() == 19 && got == want, "the ExperienceFastMap lists the same 19 professions with the same XP (the 3 with none are not listed)");
        const professions::Professions& p = h.s->professions();
        CHECK(p.level(108752769996425ll) == 19 && p.tier(108752769996425ll) == 1 && p.level(108752769996426ll) == 21 && p.tier(108752769996426ll) == 2 && p.level(108752770061964ll) == 18,
              "Mining is level 19 Apprentice, Lumberjacking 21 Journeyman, Fishing 18 Apprentice (the curve and the tiers fit the retail state)");
    }
}

static void test_g2_scrolls() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Gathering stage 2: the scrolls: skipped (no real content.db)\n");
        return;
    }
    std::printf("Gathering stage 2: the GM artisan scrolls, the XPTracker, the level-ups, the saves, the tool and a relog\n");
    Harness h(record_with_artisan_scrolls({g2::kMining25, g2::kMining9, g2::kAlchemy9, g2::kAll25}), true, true, path);
    const professions::Book& book = *h.fx.world->professions();
    CHECK(h.mirror.unreadable == 0 && h.s->professions().valid(), "(joined)");

    // Alchemy Level 9: level 9, still Novice
    size_t chains = h.got.size();
    const size_t stat_updates0 = h.mirror.stat_updates.size();
    h.request_both(item_used(3, 6, guid_n(302)), item_activate(3, 6, guid_n(302)));
    CHECK(h.s->uses_applied() == 1 && h.s->uses_refused() == 0 && h.mirror.unreadable == 0 && !h.s->failed(), "the Alchemy Level 9 scroll is used");
    CHECK(h.s->professions().state(g2::kAlchemy) == (professions::State{0, 9, 32401}), "Alchemy is Novice level 9 with 32,401 XP (the XP from the start of level 1 to level 9, plus 1)");
    CHECK(h.s->inventory().at(Bag, 6) == nullptr && mirror_matches(h), "the scroll is consumed");
    const auto alchemy_xp = h.mirror.tracker.experience(leveling_id(g2::kLtAlchemy));
    const auto alchemy_cert = h.mirror.tracker.certification(leveling_id(g2::kLtAlchemy));
    CHECK(alchemy_xp && *alchemy_xp == 32401 && alchemy_cert && *alchemy_cert == g2::kNovice, "the client's XPTracker: Alchemy 32,401 XP, Novice");
    const auto adv = h.mirror.tracker.experience(adventuring_id());
    CHECK(adv && *adv == 0 && h.s->progress() == (leveling::Progress{1, 0, 0}) && h.mirror.level == 1, "Adventuring is untouched, the pawn's Level is still 1");
    CHECK(h.mirror.level_ups == (std::vector<int>{9}) && h.mirror.level_up_categories == (std::vector<int64_t>{g2::kLtAlchemy}), "BroadcastPlayLevelUpEffects(Alchemy's leveling type, 9) was sent");
    CHECK(count_calls(pc_calls_since(h, chains), "ClientUpdateSkillOnActionbar") == 0 && h.mirror.stat_updates.size() == stat_updates0, "no skill, no stat changed");
    CHECK(h.sink.progress.size() == 1 && h.sink.progress[0].second.professions.size() == 22, "the progress is saved with all 22 profession rows");
    {
        const auto& rows = h.sink.progress[0].second.professions;
        const auto it = std::find_if(rows.begin(), rows.end(), [](const svc::ProfessionState& r) { return r.profession_guid == g2::kAlchemy; });
        CHECK(it != rows.end() && it->certification_tier == 0 && it->level == 9 && it->xp == 32401 && rows[0].profession_guid < rows[21].profession_guid,
              "Alchemy's row is Novice, level 9, 32,401 XP; the rows are in guid order");
    }
// -- CoA x C.Y.B --

    // Mining Level 25: XP, Promote, XP, Promote, XP, and the T3 pickaxe in the bag
    chains = h.got.size();
    h.request_both(item_used(3, 4, guid_n(300)), item_activate(3, 4, guid_n(300)));
    CHECK(h.s->uses_applied() == 2 && h.s->professions().state(g2::kMining) == (professions::State{2, 25, 266400}), "the Mining Level 25 scroll: Journeyman, level 25, 266,400 XP");
    const auto mining_cert = h.mirror.tracker.certification(leveling_id(g2::kLtMining));
    const auto mining_xp = h.mirror.tracker.experience(leveling_id(g2::kLtMining));
    CHECK(mining_cert && *mining_cert == g2::kJourneyman && mining_xp && *mining_xp == 266400, "the client's XPTracker: Mining Journeyman, 266,400 XP");
    CHECK(h.mirror.level_up_categories == (std::vector<int64_t>{g2::kLtAlchemy, g2::kLtMining}) && h.mirror.level_ups == (std::vector<int>{9, 25}), "a second broadcast: Mining's leveling type, level 25");
    int pickaxe_slot = -1;
    std::string pickaxe_guid;
    for (const svc::InventoryItem& it : h.s->inventory().items()) {
        if (it.container == Bag && it.item_record_id == g2::kT3Pickaxe) {
            pickaxe_slot = it.slot;
            pickaxe_guid = it.instance_guid;
        }
    }
    CHECK(pickaxe_slot >= 0 && h.s->inventory().at(Bag, 4) == nullptr && mirror_matches(h), "the T3 pickaxe arrived in the bag, the scroll is gone, and the client's bag agrees");
    CHECK(count_calls(pc_calls_since(h, chains), "ClientReceiveStorageEvent") == 2, "two storage events: the scroll's Remove and the pickaxe's Add");
    CHECK(h.s->character_stats()->profession_levels().count("Mining") == 1 && h.s->character_stats()->profession_levels().at("Mining") == 25 &&
              h.s->character_stats()->profession_levels().at("Alchemy") == 9,
          "the stat engine answers GetPlayerProfessionLevel with the real levels");
    CHECK(h.sink.progress.size() == 2, "saved again");

    // the tool equips into its slot (the kit's pickaxe goes back to the bag)
    if (pickaxe_slot >= 0) {
        h.step(milliseconds(150));
        h.request_both(item_used(3, pickaxe_slot, pickaxe_guid), item_activate(3, pickaxe_slot, pickaxe_guid));
        CHECK(h.s->inventory().at(Worn, 26) && h.s->inventory().at(Worn, 26)->item_record_id == g2::kT3Pickaxe && mirror_matches(h),
              "the T3 pickaxe is worn in the Pickaxe slot 26, the client's equipment agrees");
    }

    // Mining Level 9 for a level 25 miner: refused, the scroll stays
    const size_t refused = h.s->uses_refused(), applied = h.s->uses_applied();
    h.request_both(item_used(3, 5, guid_n(301)), item_activate(3, 5, guid_n(301)));
    CHECK(h.s->uses_refused() == refused + 1 && h.s->uses_applied() == applied && h.s->inventory().at(Bag, 5) && h.s->inventory().at(Bag, 5)->item_record_id == g2::kMining9,
          "a Level 9 scroll for a level 25 miner is refused and stays");

    // _All: level 25 in every profession (modelled), Journeyman, a broadcast for each profession that gained a level
    const size_t broadcasts = h.mirror.level_ups.size();
    h.request_both(item_used(3, 7, guid_n(303)), item_activate(3, 7, guid_n(303)));
    bool every = true;
    for (const professions::Profession& p : book.all()) {
        const professions::State s = h.s->professions().state(p.guid);
        every = every && s.level == 25 && s.tier == 2;
    }
    CHECK(every && h.s->professions().state(g2::kMining) == (professions::State{2, 25, 266400}), "_All: all 22 professions are level 25 and Journeyman (Mining, already there, is left as it was)");
    const auto certs = h.mirror.tracker.certifications();
    bool journeymen = certs.size() == 22;
    for (const auto& c : certs) journeymen = journeymen && c.value == g2::kJourneyman;
    CHECK(journeymen && h.mirror.tracker.experience().size() == 23, "the client's maps: 22 Journeyman certifications, 22 professions with XP (and Adventuring)");
    CHECK(h.mirror.level_ups.size() == broadcasts + 21, "21 level-up broadcasts (every profession but Mining gained levels)");
    CHECK(h.mirror.unreadable == 0 && !h.s->failed() && h.s->inventory().at(Bag, 7) == nullptr, "everything the server sent reads; the scroll is consumed");

    // the end hands the progress over once more, and a relog from the saved rows plays the same professions
    h.s->finish("end");
    CHECK(h.sink.progress.size() >= 3, "(saved)");
    svc::Character relog = record_with_artisan_scrolls({});
    relog.professions = h.sink.progress.back().second.professions;
    relog.experience = h.sink.progress.back().second.experience;
    Harness again(relog, true, true, path);
    bool same = again.s->professions().valid();
    for (const professions::Profession& p : book.all()) same = same && again.s->professions().state(p.guid) == h.s->professions().state(p.guid);
    CHECK(same, "a relog from the saved rows plays the same 22 professions");
    const auto recerts = again.mirror.tracker.certifications();
    bool rejourney = recerts.size() == 22;
    for (const auto& c : recerts) rejourney = rejourney && c.value == g2::kJourneyman;
    const auto re_xp = again.mirror.tracker.experience(leveling_id(g2::kLtMining));
    CHECK(rejourney && re_xp && *re_xp == 266400 && again.mirror.tracker.experience().size() == 23, "and the join lists them: Journeyman everywhere, Mining 266,400 XP");
}

static void test_g2_saver_round_trip() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Gathering stage 2: the saver round trip: skipped (no real content.db)\n");
        return;
    }
    std::printf("Gathering stage 2: the professions reach the character service through the saver and come back\n");
    // the session hands the progress to its sink; a real CharacterSaver hands it to the (fake) character service, whole
    Harness h(record_with_artisan_scrolls({g2::kMining25}), true, true, path);
    h.request_both(item_used(3, 4, guid_n(300)), item_activate(3, 4, guid_n(300)));
    CHECK(h.s->professions().state(g2::kMining) == (professions::State{2, 25, 266400}) && !h.sink.progress.empty(), "the scroll is used and the progress is handed over");
    FakeCharacters api;
    svc::Progress saved;
    {
        CharacterSaver saver(api, quick());
        saver.save_progress(kCyb, h.sink.progress.back().second);
        CHECK(wait_until([&] { return api.progress_count() == 1; }), "the saver gives it to SaveProgress");
        CHECK(saver.progress_saved() == 1, "counted as saved");
    }
    {
        std::lock_guard<std::mutex> l(api.mu);
        if (!api.progress.empty()) saved = api.progress.back().second;
    }
    CHECK(saved.professions.size() == 22 && saved == h.sink.progress.back().second, "the character service got all 22 profession rows, the progress whole");
    svc::Character relog = record_with_artisan_scrolls({});
    relog.professions = saved.professions;
    Harness again(relog, true, true, path);
    CHECK(again.s->professions().state(g2::kMining) == (professions::State{2, 25, 266400}), "a relog from the character service's rows: Mining Journeyman, level 25, 266,400 XP");
    const auto cert = again.mirror.tracker.certification(leveling_id(g2::kLtMining));
    CHECK(cert && *cert == g2::kJourneyman, "the join's XPTracker says so");
}

// The Adventuring XP buff of the node buffs' milestone: every XP the player earns is multiplied by (1 + AdventuringXPAddMult) at the one place the session adds it (earned_xp); a game master's grant is not
// earned.  The session reads the stat as the test says (set_xp_add_mult_for_test); the stat engine's own reading of the real buffs is tested with the ability session's node buff tests.
static void test_d1_xp_buff() {
    std::printf("node buffs: the Adventuring XP buff multiplies a kill's XP and a level scroll's, in the save and on the client's bar, and never a game master's grant\n");
    const auto kill = [](Harness& h, int64_t xp) {
        combat::KillReward k;
        k.name = "A wolf";
        k.blueprint = "Wolf";
        k.level = 1;
        k.adventuring_xp = xp;
        h.s->kill_for_tests(h.conn, k, h.t);
        h.step();
    };
    {   // no buff: the creature's worth, as before
        Harness h(record_with_scrolls());
        kill(h, 1000);
        const auto bar = h.mirror.tracker.experience(adventuring_id());
        CHECK(h.s->progress().xp == 1000 && bar && *bar == 1000, "a kill worth 1,000 XP with no buff: 1,000 in the session and on the client's bar");
    }
    {   // 5 %: 1,050 in the session, in the save and on the bar
        Harness h(record_with_scrolls());
        h.s->set_xp_add_mult_for_test(0.05);
        kill(h, 1000);
        const auto bar = h.mirror.tracker.experience(adventuring_id());
        CHECK(h.s->progress().xp == 1050 && bar && *bar == 1050, "the same kill with a buff of 5 %: 1,050 in the session and on the client's bar");
        CHECK(!h.sink.progress.empty() && !h.sink.progress.back().second.experience.empty() && h.sink.progress.back().second.experience[0].xp == 1050, "... and 1,050 in what was handed to the saver");
        kill(h, 333);
        CHECK(h.s->progress().xp == 1050 + 350, "a second kill worth 333: 349.65 earns 350 (to the nearest point)");
        h.s->set_xp_add_mult_for_test(std::nullopt);
        const int64_t before = h.s->progress().xp;
        kill(h, 1000);
        CHECK(h.s->progress().xp == before + 1000, "the buff gone: a kill earns the plain 1,000 again");
    }
    {   // a game master's grant is not earned
        Harness h(record_with_scrolls());
        h.s->set_xp_add_mult_for_test(0.05);
        const auto r = h.s->gm_give_experience(h.conn, 1000, h.t, "the test");
        h.step();
        const auto bar = h.mirror.tracker.experience(adventuring_id());
        CHECK(r.ok && r.after == 1000 && h.s->progress().xp == 1000 && bar && *bar == 1000, "a game master's grant of 1,000 XP with the buff on: 1,000, not multiplied");
    }
    {   // the level-10 scroll divides its grant by (1 + the stat); earned like any XP it lands exactly on level 10
        Harness h(record_with_scrolls());
        h.s->set_xp_add_mult_for_test(0.05);
        h.request_both(item_used(3, 4, guid_n(210)), item_activate(3, 4, guid_n(210)));
        const auto bar = h.mirror.tracker.experience(adventuring_id());
        CHECK(h.s->uses_applied() == 1 && h.s->progress() == (leveling::Progress{10, 418410, 0}) && bar && *bar == 418410,
              "the level-10 scroll with a buff of 5 %: level 10 exactly (its grant of 398,486 earns 418,410), on the session and on the client's bar");
        CHECK(h.mirror.level == 10 && h.sink.progress.size() == 1 && h.sink.progress[0].second.level == 10 && h.sink.progress[0].second.experience[0].xp == 418410,
              "the pawn is level 10 and the save says 418,410");
    }
    {   // a bigger buff: the level-25 scroll with 30 % lands on level 25 (its grant of 10,996,471 earns 14,295,412)
        Harness h(record_with_scrolls());
        h.s->set_xp_add_mult_for_test(0.3);
        h.request_both(item_used(3, 5, guid_n(211)), item_activate(3, 5, guid_n(211)));
        CHECK(h.s->progress() == (leveling::Progress{25, 14295412, 0}), "the level-25 scroll with a buff of 30 %: level 25 exactly, 14,295,412 XP (12 above the level's threshold)");
    }
}

void run_items_session_stats_d1_tests() {
    test_stats_at_the_join();
    test_stats_follow_the_chest();
    test_health_and_mana_clamp();
    test_nothing_changes_nothing_sent();
    test_stats_wait_for_the_window();
    test_stats_through_the_runtime();
    test_stats_follow_the_rod();
    test_stats_of_replication_zero_are_not_sent();
    test_gear_that_moves_only_unreplicated_stats();
    test_stats_equipment_changes_with_the_value_clamped();
    test_stamina_low_after_dodges_is_not_refilled_by_gear();
    test_stats_of_a_faulted_run_are_not_sent();
    test_equipment_overflow_behind_a_clamp_is_not_sent();
    test_stats_refused_by_the_pawn_stay_the_clients();
    test_d1_join_has_the_tracker();
    test_d1_level_scroll();
    test_d1_class_scroll();
    test_d1_gear_and_consumables();
    test_d1_refusals();
    test_d1_relog();
    test_d1_saver_progress();
    test_d1_xp_buff();
}

void run_items_session_g2_tests() {
    test_g2_join();
    test_g2_scrolls();
    test_g2_saver_round_trip();
}
