// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/elections_mayoral_tests.inc: the mayor's commissions as plain rules (world/mayoral_commissions.h; the quests lane, milestone "commission boards")
//  (included by elections_registered.inc)
//
//    the region     a node's region is the second word of its record's name, the same word the commissions' names carry
//    the hand       10 records drawn without repetition from the node's region (and ANY), never a war, one with no usable twin, a running one or a cooling one (the records of region ANY are no node's); the same
//                   seed draws the same hand; a smaller pool gives a shorter hand
//    the purchase   the price leaves the treasury, the record leaves the hand and a commission runs for 48 hours; no money, no slot (the 7th), a record not in the hand, a war and a
//                   double click change nothing (and pay once)
//    the refresh    the offer is drawn again 24 hours after its last draw, free; nothing earlier changes it
//    the clocks     a commission ends at its time or at its hand-in count, its record cools for 6 hours and then comes back to the draw; the old ended ones are forgotten
//    the node       the hand and the commissions cross to the node state service's form and back, and a purchase is the core and the commissions in ONE save
// ============================================================================

namespace mayoral_test {

using namespace aoc::worldd;
namespace my = world::mayoral;

constexpr int64_t kPrice = 50000, kHourMs = 3600000, kRunMs = 48 * kHourMs, kCoolMs = 6 * kHourMs;
constexpr int64_t kT0 = 1795000000000;   // a time of the test's own

/// The records: ANV 14 enabled (guids 1001..1014), 2 disabled, one with no twin, one whose twin the world cannot start; RVR 12; ANY 2; War 3 (a war declaration is no commission the mayor buys here).
world::MayoralData data() {
    world::MayoralData d;
    int64_t next = 1000;
    const auto add = [&](const char* region, const char* name, bool disabled = false, int64_t twin = -1) {
        world::MayoralRecord r;
        r.guid = ++next;
        r.name = std::string("MCOM_") + region + "_" + name;
        r.region = region;
        r.kind = "PlayerSponsored";
        r.level = 10;
        r.money_cost = kPrice;
        r.completion_count = 100;
        r.cooldown_ms = kCoolMs;
        r.expiration_ms = kRunMs;
        r.reputation = 250;
        r.currency_expr = 77;
        r.twin = twin == -1 ? 5000 + r.guid : twin;
        r.disabled = disabled;
        d.records[r.guid] = r;
        return r.guid;
    };
    for (int i = 0; i < 14; ++i) add("ANV", ("Kill_" + std::to_string(i)).c_str());
    add("ANV", "Disabled_A", true);
    add("ANV", "Disabled_B", true);
    add("ANV", "NoTwin", false, 0);
    add("ANV", "TwinOff");   // (its twin is a quest the world cannot start: `usable` says no)
    for (int i = 0; i < 12; ++i) add("RVR", ("Kill_" + std::to_string(i)).c_str());
    add("ANY", "Gather_One");
    add("ANY", "Gather_Two");
    for (int i = 0; i < 3; ++i) add("War", ("Declare_" + std::to_string(i)).c_str());
    {   // the data's other war records are named MCOM_War and MCOM_War (Copy): no second word, so no region (and war() reads the name)
        const int64_t g = add("", "x");
        d.records[g].name = "MCOM_War (Copy)";
    }
    return d;
}

int64_t id_of(const world::MayoralData& d, const std::string& name) {
    for (const auto& [guid, r] : d.records) {
        if (r.name == name) return guid;
    }
    return 0;
}

/// Every record's twin is usable but the one named TwinOff's.
std::function<bool(const world::MayoralRecord&)> usable(const world::MayoralData& d) {
    const int64_t off = id_of(d, "MCOM_ANV_TwinOff");
    return [off](const world::MayoralRecord& r) { return r.guid != off; };
}

bool in_pool(const std::vector<int64_t>& v, int64_t id) { return std::find(v.begin(), v.end(), id) != v.end(); }

/// A node of region ANV with a hand drawn at kT0 (seed 7) and `treasury` copper.
struct Node {
    world::NodeMayoral m;
    int64_t            treasury = 400000;
    world::MayoralDice dice{7};
    world::MayoralData d = data();
    Node() { my::draw_hand(m, d, "ANV", kT0, usable(d), dice); }
    my::Buy buy(int64_t record, int64_t now = kT0, world::MayorGuid* made = nullptr) { return my::buy(m, d, record, treasury, now, dice, made); }
};

}  // namespace mayoral_test

void test_mayoral_region_of_a_node() {
    std::printf("the mayor's commissions: a node's region is the second word of its record's name\n");
    CHECK(world::region_of_node("Verra_ANV_KalTorhum") == "ANV" && world::region_of_node("Verra_RVR_Joeva") == "RVR" && world::region_of_node("Verra_JUN_Arisalon") == "JUN" &&
              world::region_of_node("Verra_SAN_Sunhaven") == "SAN" && world::region_of_node("Verra_TUR_Windansea") == "TUR",
          "the five regions' nodes: ANV, RVR, JUN, SAN, TUR");
    CHECK(world::region_of_node("Verra_RVR_ArtisanPOI_AvensEnd") == "RVR", "a node named with a longer tail keeps the region word");
    CHECK(world::region_of_node("Joeva").empty() && world::region_of_node("Verra_Joeva").empty() && world::region_of_node("").empty(), "a name with fewer than three words has none");
    CHECK(world::region_of_node("Verra_Lawless_Desert") == "Lawless", "a node of no region the commissions name gives its word, and no record of the data has it: its pool is empty");
}

void test_mayoral_hand_is_drawn_from_the_nodes_region() {
    std::printf("the mayor's commissions: the hand is 10 records of the node's region, never a war, a record with no usable twin, a running or a cooling one\n");
    using namespace mayoral_test;
    Node n;
    const world::MayoralData& d = n.d;
    CHECK(n.m.hand_drawn && n.m.hand.size() == 10, "the hand holds 10 records and is marked drawn");
    std::set<int64_t> distinct(n.m.hand.begin(), n.m.hand.end());
    CHECK(distinct.size() == 10, "... each once");
    bool clean = true;
    for (const int64_t r : n.m.hand) {
        const world::MayoralRecord* rec = d.find(r);
        clean = clean && rec && rec->region == "ANV" && !rec->war() && rec->twin != 0 && rec->name != "MCOM_ANV_TwinOff";
    }
    CHECK(clean, "... all of region ANV, no war, none with a missing or an unusable twin (a record whose own switch is set may be in the hand: retail's are)");
    const std::vector<int64_t> pool = my::pool(n.m, d, "ANV", kT0, usable(d));
    CHECK(pool.size() == 14 + 2 && in_pool(pool, id_of(d, "MCOM_ANV_Disabled_A")) && in_pool(pool, id_of(d, "MCOM_ANV_Disabled_B")) && !in_pool(pool, id_of(d, "MCOM_RVR_Kill_0")) &&
              !in_pool(pool, id_of(d, "MCOM_War_Declare_0")) && !in_pool(pool, id_of(d, "MCOM_ANY_Gather_One")) && !in_pool(pool, id_of(d, "MCOM_ANV_TwinOff")) && !in_pool(pool, id_of(d, "MCOM_ANV_NoTwin")),
          "the pool: the 14 ANV records and the 2 whose own switch is set (the twin quest's switch is what counts), nothing of RVR, ANY or War, none with no twin or an unusable one");
    CHECK(my::pool(n.m, d, "", kT0, usable(d)).empty() && my::pool(n.m, d, "Lawless", kT0, usable(d)).empty(), "a node of no region, or of a region no record has, has an empty pool");
    // the same seed, the same hand; another seed another hand
    Node same;
    CHECK(same.m.hand == n.m.hand, "the same seed draws the same hand");
    world::NodeMayoral other;
    world::MayoralDice dice{8};
    my::draw_hand(other, d, "ANV", kT0, usable(d), dice);
    CHECK(other.hand != n.m.hand, "another seed draws another hand");
    // a smaller pool gives a shorter hand
    world::MayoralData small = d;
    for (auto it = small.records.begin(); it != small.records.end();) it = it->second.region == "ANV" && it->second.name.back() > '2' ? small.records.erase(it) : std::next(it);
    world::NodeMayoral few;
    world::MayoralDice dice3{3};
    my::draw_hand(few, small, "ANV", kT0, nullptr, dice3);
    CHECK(few.hand.size() == my::pool(few, small, "ANV", kT0, nullptr).size() && few.hand.size() < 10 && few.hand.size() > 0, "a pool of fewer than 10 gives all of it");
    // hand slots are data
    world::MayoralData wide = d;
    wide.hand_slots = 4;
    world::NodeMayoral four;
    world::MayoralDice dice4{4};
    my::draw_hand(four, wide, "ANV", kT0, usable(wide), dice4);
    CHECK(four.hand.size() == 4, "the hand's size is the data's (commission_hand_slots)");
}

void test_mayoral_purchase() {
    std::printf("the mayor's commissions: a purchase takes the price from the treasury, the record from the hand, and starts a commission for 48 hours\n");
    using namespace mayoral_test;
    Node n;
    const int64_t first = n.m.hand[0];
    world::MayorGuid made;
    const std::vector<int64_t> before_hand = n.m.hand;
    CHECK(n.buy(first, kT0 + 1000, &made) == my::Buy::Ok, "a record of the hand is bought");
    CHECK(n.treasury == 400000 - kPrice, "the price left the treasury: 50,000");
    CHECK(n.m.hand.size() == 9 && !in_pool(n.m.hand, first) && n.m.hand[0] == before_hand[1], "the record left the hand, the others keep their order");
    CHECK(n.m.commissions.size() == 1 && n.m.commissions[0].commission == first && n.m.commissions[0].guid == made && !made.zero(), "a commission runs, with a guid of its own");
    CHECK(n.m.commissions[0].bought_ms == kT0 + 1000 && n.m.commissions[0].expires_ms == kT0 + 1000 + kRunMs && n.m.commissions[0].ended_ms == 0 && n.m.commissions[0].done.empty(),
          "... bought now, expiring 48 hours after, not ended, nobody handed in");
    CHECK(my::running(n.m) == 1 && my::is_running(n.m, first) && my::find(n.m, made) != nullptr, "(it is the node's running commission)");
    // a double click: the second call finds the record gone from the hand and pays nothing
    const int64_t treasury = n.treasury;
    const world::NodeMayoral snapshot = n.m;
    CHECK(n.buy(first) == my::Buy::NotInHand && n.treasury == treasury && n.m == snapshot, "a double click pays once: the second buy is refused and changes nothing");
    // not in the hand / unknown / a war
    CHECK(n.buy(id_of(n.d, "MCOM_RVR_Kill_0")) == my::Buy::NotInHand && n.treasury == treasury && n.m == snapshot, "a record of another region (not in the hand) is refused and changes nothing");
    CHECK(n.buy(424242) == my::Buy::UnknownRecord && n.buy(id_of(n.d, "MCOM_War_Declare_0")) == my::Buy::UnknownRecord && n.treasury == treasury && n.m == snapshot,
          "an unknown record and a war are refused and change nothing");
    // no money: one copper short
    Node poor;
    poor.treasury = kPrice - 1;
    const world::NodeMayoral untouched = poor.m;
    CHECK(poor.buy(poor.m.hand[0]) == my::Buy::NoMoney && poor.treasury == kPrice - 1 && poor.m == untouched, "a treasury one copper short refuses the purchase and changes nothing");
    poor.treasury = kPrice;
    CHECK(poor.buy(poor.m.hand[0]) == my::Buy::Ok && poor.treasury == 0, "exactly the price buys it, and leaves 0");
}

void test_mayoral_a_seventh_commission_has_no_slot() {
    std::printf("the mayor's commissions: 6 commissions run at once; the 7th has no slot\n");
    using namespace mayoral_test;
    Node n;
    n.treasury = 10 * kPrice;
    for (int i = 0; i < 6; ++i) CHECK(n.buy(n.m.hand[0], kT0 + i) == my::Buy::Ok, ("the commission " + std::to_string(i + 1) + " of 6 is bought").c_str());
    CHECK(my::running(n.m) == 6 && n.m.hand.size() == 4 && n.treasury == 10 * kPrice - 6 * kPrice, "6 run, the hand holds 4 (10 to 4, as the recorded hand went), and 300,000 left the treasury");
    const world::NodeMayoral snapshot = n.m;
    const int64_t treasury = n.treasury;
    CHECK(n.buy(n.m.hand[0]) == my::Buy::NoSlot && n.treasury == treasury && n.m == snapshot, "the 7th has no slot: refused, the treasury and the node unchanged");
    // the slots are data
    n.d.commission_slots = 7;
    CHECK(n.buy(n.m.hand[0]) == my::Buy::Ok && my::running(n.m) == 7, "the slot count is the data's (commission_slots): with 7 the 7th is bought");
    // a commission that ended frees its slot
    n.m.commissions[0].ended_ms = kT0 + 10;
    n.d.commission_slots = 6;
    CHECK(my::running(n.m) == 6, "(an ended commission is not a running one)");
}

void test_mayoral_the_offer_refreshes_once_a_day() {
    std::printf("the mayor's commissions: a node's offer is drawn again 24 hours after its last draw, free, and the commissions bought stay\n");
    using namespace mayoral_test;
    Node n;
    const std::vector<int64_t> first = n.m.hand;
    CHECK(n.m.hand_drawn && n.m.last_reroll_ms == kT0 && my::next_refresh_ms(n.m) == kT0 + 24 * kHourMs, "a draw saves its time, and the next draw is 24 hours after it");
    CHECK(!my::refresh_due(n.m, kT0) && !my::refresh_due(n.m, kT0 + 5 * kHourMs) && !my::refresh_due(n.m, kT0 + 24 * kHourMs - 1), "the offer is not due before 24 hours, not one millisecond short of them");
    const world::NodeMayoral snapshot = n.m;
    CHECK(!my::refresh(n.m, n.d, "ANV", kT0 + 24 * kHourMs - 1, usable(n.d), n.dice) && n.m == snapshot, "no refresh before 24 hours: the hand and the time are as they were");
    CHECK(my::refresh_due(n.m, kT0 + 24 * kHourMs), "the offer is due at 24 hours");
    CHECK(my::refresh(n.m, n.d, "ANV", kT0 + 24 * kHourMs, usable(n.d), n.dice), "the refresh at 24 hours draws");
    CHECK(n.m.hand_drawn && n.m.hand.size() == 10 && n.m.hand != first && n.m.last_reroll_ms == kT0 + 24 * kHourMs, "... a new hand of 10, its time saved");
    CHECK(my::next_refresh_ms(n.m) == kT0 + 48 * kHourMs && !my::refresh_due(n.m, kT0 + 24 * kHourMs + 1) && !my::refresh_due(n.m, kT0 + 47 * kHourMs), "the next one is another 24 hours on");
    // a node whose hand was never drawn has nothing to refresh (the mayor's first look draws it); a drawn hand with no saved time is due at once
    const world::NodeMayoral never;
    CHECK(!my::refresh_due(never, kT0 + 1000 * kHourMs) && my::next_refresh_ms(never) == 0, "a node with no hand drawn is not refreshed");
    world::NodeMayoral unknown = snapshot;
    unknown.last_reroll_ms = 0;
    CHECK(my::refresh_due(unknown, kT0) && my::next_refresh_ms(unknown) == 0, "a drawn hand whose time was never saved is due at once");
    // the commissions bought stay, and the record that runs is not drawn into the new hand
    Node bought;
    bought.buy(bought.m.hand[0]);
    const auto commissions = bought.m.commissions;
    CHECK(my::refresh(bought.m, bought.d, "ANV", kT0 + 24 * kHourMs, usable(bought.d), bought.dice), "(the offer of a node with a commission running refreshes)");
    CHECK(bought.m.commissions == commissions && my::running(bought.m) == 1, "the refresh keeps the commissions bought");
    CHECK(!in_pool(bought.m.hand, commissions[0].commission) && bought.m.hand.size() == 10, "... and the record that runs is not drawn into the new hand");
}

void test_mayoral_a_commission_ends_cools_and_comes_back() {
    std::printf("the mayor's commissions: a commission ends at 48 hours or at 100 hand-ins; its record cools for 6 hours, then comes back to the draw\n");
    using namespace mayoral_test;
    Node n;
    n.treasury = 10 * kPrice;
    const int64_t a = n.m.hand[0], b = n.m.hand[1];
    world::MayorGuid ga, gb;
    n.buy(a, kT0, &ga);
    n.buy(b, kT0 + 1000, &gb);
    CHECK(my::sweep(n.m, n.d, kT0 + kRunMs - 1).empty() && my::running(n.m) == 2, "before 48 hours nothing ends");
    const std::vector<my::Ended> ended = my::sweep(n.m, n.d, kT0 + kRunMs + 500);
    CHECK(ended.size() == 1 && ended[0].guid == ga && !ended[0].completed && ended[0].ended_ms == kT0 + kRunMs, "at 48 hours the first one ends (its end is its expiry), not completed");
    CHECK(my::running(n.m) == 1 && my::find(n.m, ga)->ended_ms == kT0 + kRunMs, "it is no running commission and the node keeps it as a past one");
    // cooling: the record is out of the draw for 6 hours after the end
    int64_t until = 0;
    CHECK(my::is_cooling(n.m, n.d, a, kT0 + kRunMs + 1, &until) && until == kT0 + kRunMs + kCoolMs, "its record cools until 6 hours after the end");
    CHECK(!in_pool(my::pool(n.m, n.d, "ANV", kT0 + kRunMs + kCoolMs - 1, usable(n.d)), a), "while it cools it is not in the pool");
    CHECK(in_pool(my::pool(n.m, n.d, "ANV", kT0 + kRunMs + kCoolMs, usable(n.d)), a), "after the cool-down it is in the pool again");
    CHECK(!my::is_cooling(n.m, n.d, a, kT0 + kRunMs + kCoolMs), "(not cooling at the second the cool-down ends)");
    CHECK(!in_pool(my::pool(n.m, n.d, "ANV", kT0 + kRunMs, usable(n.d)), b), "(the running one is out of the pool too)");
    // 100 hand-ins end it early, with `completed`
    for (int i = 0; i < 100; ++i) {
        char id[40];
        std::snprintf(id, sizeof id, "%032x", i + 1);
        my::count_hand_in(n.m, gb, id);
    }
    const std::vector<my::Ended> full = my::sweep(n.m, n.d, kT0 + 2 * kHourMs);
    CHECK(full.size() == 1 && full[0].guid == gb && full[0].completed && full[0].ended_ms == kT0 + 2 * kHourMs, "100 hand-ins end the second one at once, completed");
    CHECK(my::is_cooling(n.m, n.d, b, kT0 + 2 * kHourMs + 1) && my::find(n.m, gb)->done.size() == 100, "... its record cools too, and its hand-ins are kept");
    // the old ended ones are forgotten after 30 days
    size_t forgotten = 0;
    my::sweep(n.m, n.d, kT0 + 2 * kHourMs + my::kPastKeepMs + 1, &forgotten);
    CHECK(forgotten == 1 && my::find(n.m, gb) == nullptr && my::find(n.m, ga) != nullptr, "an ended commission is forgotten 30 days after its end (the second, ended at 2 hours), not before (the first, ended at 48)");
    my::sweep(n.m, n.d, kT0 + kRunMs + my::kPastKeepMs + 1, &forgotten);
    CHECK(forgotten == 1 && my::find(n.m, ga) == nullptr, "... and the first goes at 30 days after its own end");
}

void test_mayoral_who_may_take_a_commission() {
    std::printf("the mayor's commissions: a player may take a running commission under its count that the player has not handed in\n");
    using namespace mayoral_test;
    Node n;
    world::MayorGuid g;
    n.buy(n.m.hand[0], kT0, &g);
    const std::string ann = "0000000000000000000000000000000a", bob = "0000000000000000000000000000000b";
    CHECK(my::can_take(n.m, n.d, g, ann, kT0 + 1000) == my::Take::Ok, "a running commission may be taken");
    CHECK(my::can_take(n.m, n.d, world::MayorGuid{1, 2, 3, 4}, ann, kT0) == my::Take::NoCommission, "a guid the node does not hold: refused");
    CHECK(my::can_take(n.m, n.d, g, ann, kT0 + kRunMs) == my::Take::Expired && my::can_take(n.m, n.d, g, ann, kT0 + kRunMs - 1) == my::Take::Ok, "at its expiry it is out of time");
    CHECK(my::count_hand_in(n.m, g, ann) && !my::count_hand_in(n.m, g, ann) && my::find(n.m, g)->done.size() == 1, "a hand-in is counted once for a character");
    CHECK(my::can_take(n.m, n.d, g, ann, kT0 + 1) == my::Take::AlreadyDone && my::can_take(n.m, n.d, g, bob, kT0 + 1) == my::Take::Ok, "a character that handed it in may not take it again; another may");
    for (int i = 0; i < 99; ++i) {
        char id[40];
        std::snprintf(id, sizeof id, "%032x", i + 100);
        my::count_hand_in(n.m, g, id);
    }
    CHECK(my::find(n.m, g)->done.size() == 100 && my::can_take(n.m, n.d, g, bob, kT0 + 1) == my::Take::Full, "at 100 hand-ins nobody may take it");
    my::sweep(n.m, n.d, kT0 + 2);
    CHECK(my::can_take(n.m, n.d, g, bob, kT0 + 3) == my::Take::Ended, "... and once it ended it says so");
    CHECK(!my::count_hand_in(n.m, world::MayorGuid{9, 9, 9, 9}, ann), "a hand-in of a commission the node does not hold counts for nothing");
}

void test_mayoral_the_node_crosses_to_the_service_and_back() {
    std::printf("the mayor's commissions: the node's hand and commissions cross to the node state service's form and back; a purchase is the core and the commissions in ONE save\n");
    using namespace mayoral_test;
    world::Elections el{world::ElectionRules{}};
    world::NodeElection base = nst::rich_node(el, nst::kNodeA);
    base.treasury = 400000;
    Node n;
    base.mayoral = n.m;
    world::MayorGuid g;
    n.treasury = base.treasury;
    n.buy(n.m.hand[0], kT0, &g);
    n.buy(n.m.hand[0], kT0 + 5);
    my::count_hand_in(n.m, g, "0000000000000000000000000000000c");
    my::count_hand_in(n.m, g, "0000000000000000000000000000000a");
    world::NodeElection bought = base;
    bought.mayoral = n.m;
    bought.treasury = n.treasury;
    // the round trip, with every part of the node filled
    const svc::NodeState s = world::to_node_state(nst::kNodeA, bought, 3);
    CHECK(s.commission_hand.drawn && s.commission_hand.hand == bought.mayoral.hand && s.commissions.size() == 2, "the service's form holds the hand and the 2 commissions");
    CHECK(s.commissions[0].done == std::vector<std::string>({"0000000000000000000000000000000a", "0000000000000000000000000000000c"}), "... with who handed one in, sorted");
    const world::NodeElection back = world::from_node_state(s);
    CHECK(back.mayoral == bought.mayoral && back.treasury == bought.treasury, "back to the elections' form it is the same node: hand, commissions and hand-ins");
    svc::NodeState copy = s;
    CHECK(world::sanitize(copy) == 0 && copy == s, "a node of the rules' own making has nothing the store would refuse");
    // the parts: a purchase is the core (the treasury) and the commissions together
    CHECK(world::changed_parts(base, bought) == (svc::kNodeCore | svc::kNodeCommissions), "a purchase changes the core (the treasury) and the commissions: ONE save names both");
    world::NodeElection refreshed = base;
    my::draw_hand(refreshed.mayoral, n.d, "ANV", kT0 + 24 * kHourMs, usable(n.d), n.dice);
    CHECK(world::changed_parts(base, refreshed) == svc::kNodeCommissions, "a refresh of the offer is the commissions alone");
    world::NodeElection counted = bought;
    my::count_hand_in(counted.mayoral, g, "0000000000000000000000000000000d");
    CHECK(world::changed_parts(bought, counted) == svc::kNodeCommissions, "a hand-in is the commissions alone");
    world::NodeElection copy_to = base;
    world::copy_parts(copy_to, bought, svc::kNodeCommissions);
    CHECK(copy_to.mayoral == bought.mayoral && copy_to.treasury == base.treasury, "copy_parts copies the commissions part and nothing else");
    // what the store would refuse is left out
    svc::NodeState dirty = s;
    dirty.commission_hand.hand.push_back(dirty.commission_hand.hand.front());   // the same record twice
    dirty.commission_hand.hand.push_back(0);                                     // a record of 0
    dirty.commissions[0].done.push_back("not a character");
    dirty.commissions[1].guid = dirty.commissions[0].guid;                      // a guid twice
    dirty.commissions[0].completed = true;
    dirty.commissions[0].ended_ms = 0;                                          // completed and not ended
    CHECK(world::sanitize(dirty) >= 5 && dirty.commissions.size() == 1 && dirty.commission_hand.hand == s.commission_hand.hand && !dirty.commissions[0].completed &&
              dirty.commissions[0].done == s.commissions[0].done,
          "a hand with a record twice or none, a hand-in of no character, a commission twice and a completed one that has not ended are made safe");
    // the writer's thread: ONE save call carries the treasury and the commission together (the fake service keeps what it is given)
    aoc::worldd::tests::FakeNodeStore store;
    const svc::NodeSaveResult made = store.save_node(nst::kNodeA, 0, svc::kNodeAllParts, world::to_node_state(nst::kNodeA, base, 0));
    CHECK(made.status == svc::CallStatus::Ok && made.new_version == 1, "(the node is made in the fake service)");
    const svc::NodeSaveResult saved = store.save_node(nst::kNodeA, 1, world::changed_parts(base, bought), world::to_node_state(nst::kNodeA, bought, 1));
    CHECK(saved.status == svc::CallStatus::Ok && saved.new_version == 2, "a purchase is one save of the core and the commissions");
    const svc::NodeLoadResult loaded = store.load_nodes();
    const svc::NodeState* stored = nullptr;
    for (const svc::NodeState& x : loaded.nodes) {
        if (x.node == nst::kNodeA) stored = &x;
    }
    CHECK(stored && stored->treasury == bought.treasury && stored->commissions.size() == 2 && stored->commission_hand.hand == bought.mayoral.hand,
          "the service holds the new treasury and the commissions together");
}

void test_mayoral_a_commission_is_named_by_its_twin_quest() {
    std::printf("the mayor's commissions: the client names a commission by its twin quest's id; a record's own guid names none\n");
    using namespace mayoral_test;
    const world::MayoralData d = data();
    const int64_t record = id_of(d, "MCOM_ANV_Kill_3");
    const world::MayoralRecord* r = d.find(record);
    CHECK(r && r->twin != 0 && r->twin != record, "(a record has a twin quest of another id)");
    if (!r) return;
    const world::MayoralRecord* back = d.find_by_twin(r->twin);
    CHECK(back && back->guid == record, "a twin quest's id finds its record");
    CHECK(d.find_by_twin(record) == nullptr && d.find(r->twin) == nullptr, "a record's own guid is no twin's id, and a twin's id is no record's guid");
    CHECK(d.find_by_twin(0) == nullptr && d.find_by_twin(id_of(d, "MCOM_ANV_NoTwin")) == nullptr && d.find_by_twin(987654321) == nullptr, "no twin (0), a record with none and an id that is nothing find nothing");
    std::set<int64_t> twins;
    for (const auto& [guid, rec] : d.records) {
        if (rec.twin != 0) twins.insert(rec.twin);
    }
    CHECK(twins.size() + 1 == d.records.size(), "(each record with a twin has a twin of its own: the data's has one quest for each)");
}

void test_mayoral_the_world_seeds_its_dice() {
    std::printf("the mayor's commissions: the world's dice starts from a random seed, so no restart and no second node makes the guid another commission holds\n");
    std::set<uint64_t> firsts;
    for (int i = 0; i < 8; ++i) {
        world::MayoralWorld w;
        firsts.insert(w.dice().next());
    }
    CHECK(firsts.size() == 8, "8 worlds make 8 different first numbers (the same fixed start would make one)");
    world::MayoralWorld a, b;
    a.set_seed(5);
    b.set_seed(5);
    CHECK(a.dice().next() == b.dice().next(), "a test's seed still gives the same numbers");
}

void test_mayoral_the_real_data_names_commissions_by_their_twin_quests() {
    std::printf("the mayor's commissions: on the real content.db the ids a hand puts on the wire are quest rows, and the pool counts follow the data\n");
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : "dist/content/content.db";
    if (!std::filesystem::exists(path)) {
        std::printf("  [skip] SKIP: no %s\n", path.c_str());
        return;
    }
    std::string why;
    const auto data = world::MayoralData::load(path, why);
    CHECK(data.has_value(), "the mayoral commissions of the real content.db load");
    if (!data) return;
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        std::printf("  [FAIL] the content.db does not open\n");
        ++g_fail;
        return;
    }
    const auto scalar = [&](const std::string& sql) -> int64_t {
        sqlite3_stmt* st = nullptr;
        int64_t n = -1;
        if (sqlite3_prepare_v2(db, sql.c_str(), -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
        return n;
    };
    size_t record_is_quest = 0, with_twin = 0, twin_is_quest = 0, twin_is_commission_quest = 0;
    for (const auto& [guid, r] : data->records) {
        if (scalar("SELECT count(*) FROM quest WHERE guid = " + std::to_string(guid)) != 0) ++record_is_quest;
        if (r.twin == 0) continue;
        ++with_twin;
        if (scalar("SELECT count(*) FROM quest WHERE guid = " + std::to_string(r.twin)) == 1) ++twin_is_quest;
        if (scalar("SELECT count(*) FROM quest WHERE flavor = 'Commission' AND guid = " + std::to_string(r.twin)) == 1) ++twin_is_commission_quest;
    }
    CHECK(record_is_quest == 0, "no commission record's own guid is a quest's id (so a wire id that is one is a twin)");
    CHECK(with_twin > 0 && twin_is_quest == with_twin && twin_is_commission_quest == with_twin, "every twin id of a mayoral record is a row of the quest table, a quest of flavor Commission");
    // a hand of an ANV node, as the session draws it (a twin quest the world can start is an enabled one)
    const auto usable = [&](const world::MayoralRecord& r) { return scalar("SELECT count(*) FROM quest WHERE disabled = 0 AND guid = " + std::to_string(r.twin)) == 1; };
    world::NodeMayoral node;
    world::MayoralDice dice{11};
    mayoral_test::my::draw_hand(node, *data, "ANV", 1795000000000ll, usable, dice);
    const std::vector<int64_t> pool = mayoral_test::my::pool(node, *data, "ANV", 1795000000000ll, usable);
    const int64_t want = scalar("SELECT count(*) FROM commission_mayoral m JOIN commission c ON c.guid = m.guid JOIN quest q ON q.guid = c.quest_guid WHERE m.region = 'ANV' AND c.quest_guid <> 0 AND q.disabled = 0 AND m.name NOT LIKE 'MCOM!_War%' ESCAPE '!'");
    size_t switched_off = 0;
    for (const int64_t g : pool) switched_off += data->find(g)->disabled ? 1 : 0;
    CHECK(static_cast<int64_t>(pool.size()) == want && want > 10, "the ANV pool is the data's: every ANV record whose twin quest is enabled (the SQL says so), more than the records whose own switch is off");
    CHECK(switched_off > 0 && switched_off < pool.size(), "... it holds records whose own switch is set (retail's hands do) and ones whose switch is clear");
    CHECK(node.hand.size() == static_cast<size_t>(data->hand_slots) && node.hand.size() == 10, "the hand holds 10 (the data's commission_hand_slots)");
    bool wire_ok = true;
    for (const int64_t g : node.hand) {
        const world::MayoralRecord* r = data->find(g);
        wire_ok = wire_ok && r && scalar("SELECT count(*) FROM quest WHERE guid = " + std::to_string(r->twin)) == 1 && data->find_by_twin(r->twin) == r && data->find(r->twin) == nullptr;
    }
    CHECK(wire_ok, "each card of the hand has a twin id (what the session puts on the wire) that is a quest row and finds the record back; the record's own guid is none");
    sqlite3_close(db);
}

AOC_REGISTER_TEST(test_mayoral_a_commission_is_named_by_its_twin_quest);
AOC_REGISTER_TEST(test_mayoral_the_world_seeds_its_dice);
AOC_REGISTER_TEST(test_mayoral_the_real_data_names_commissions_by_their_twin_quests);
AOC_REGISTER_TEST(test_mayoral_region_of_a_node);
AOC_REGISTER_TEST(test_mayoral_hand_is_drawn_from_the_nodes_region);
AOC_REGISTER_TEST(test_mayoral_purchase);
AOC_REGISTER_TEST(test_mayoral_a_seventh_commission_has_no_slot);
AOC_REGISTER_TEST(test_mayoral_the_offer_refreshes_once_a_day);
AOC_REGISTER_TEST(test_mayoral_a_commission_ends_cools_and_comes_back);
AOC_REGISTER_TEST(test_mayoral_who_may_take_a_commission);
AOC_REGISTER_TEST(test_mayoral_the_node_crosses_to_the_service_and_back);
