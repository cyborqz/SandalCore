// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_core_tests.cpp: join, equip, bag, refusal, budget, hostile, saving, endpoint and review tests
// ============================================================================
#include "items_session_fixture.h"

static void test_join() {
    std::printf("the join: the client has the character's storages and gear\n");
    Harness h;
    CHECK(h.mirror.unreadable == 0, "everything the server sent reads");
    CHECK(h.s->inventory().size() == 17 && h.s->inventory().count(Worn) == 13 && h.s->inventory().count(Bag) == 4, "the session plays 17 items: 13 worn, 4 in the bag");
    CHECK(mirror_matches(h), "the client's storages are the inventory: every item as the instance the server sent, nothing more");
    CHECK(gear_matches(h), "HeldItems and AppearanceIDs show what is worn: the Scepter, Focus and Book, the five tools; the helmet, chest, legs and feet");
    CHECK(h.mirror.held_updates.size() >= 1 && h.mirror.held.size() == 23, "HeldItems arrived with its 23 items");
    CHECK(h.mirror.events.size() == 17 && h.mirror.payloads >= 3, "17 ClientReceiveStorageEvent (an Add for each item) and the storages' payloads");
    bool adds = true;
    for (const auto& e : h.mirror.events) adds = adds && e.type == static_cast<uint8_t>(repl::StorageEventType::Add) && !(e.instigator == repl::GuidValue{});
    CHECK(adds, "all Adds, the character as the instigator");
    CHECK(!h.s->inventory_changed() && !h.s->inventory_dirty() && h.s->item_requests_applied() == 0, "nothing has changed yet");
}
// C.O.A and C_Y_B

static void test_unequip_and_equip_the_chest() {
    std::printf("taking the chest piece off and putting it on again\n");
    Harness h;
    const std::vector<repl::AppearanceId> look = items::appearance_ids(h.s->inventory());
    const size_t from = h.got.size();
    const size_t events_before = h.mirror.events.size();
    const size_t held_before = h.mirror.held_updates.size();
    const int key_before = h.mirror.held_key;
    const size_t stat_updates_before = h.mirror.stat_updates.size();
    // what the retail client sends: both RPCs, in one datagram, for the equipment slot 2
    h.request_both(item_used(4, 2, guid_n(102)), item_activate(4, 2, guid_n(102)));
    CHECK(h.mirror.events.size() == events_before + 2, "two ClientReceiveStorageEvent (ServerActivateItem is not answered a second time)");
    if (h.mirror.events.size() >= events_before + 2) {
        const auto& add = h.mirror.events[events_before];
        const auto& remove = h.mirror.events[events_before + 1];
        const auto& g = h.s->bootstrap().setup().guids;
        CHECK(add.type == 0 && add.targets[0].object == g.backpack && add.targets[0].slots[0].slot == 4 && add.item.record_id == static_cast<uint64_t>(fi::kChest) &&
                  !(add.instigator == repl::GuidValue{}),
              "an Add to the lowest free bag slot (4), the character as the instigator");
        CHECK(remove.type == 1 && remove.targets[0].object == g.equipment && remove.targets[0].slots[0].slot == 2 && remove.instigator == repl::GuidValue{} &&
                  items::guid_hex(remove.item.guid) == guid_n(102),
              "then a Remove from Chest, with no instigator: as the retail server's");
    }
    CHECK(h.mirror.held_updates.size() == held_before + 1 && h.mirror.held_updates.back().second == 23 && h.mirror.held_key == key_before + 23,
          "one HeldItems update with all 23 items and the array key 23 higher");
    CHECK(h.mirror.appearance_updates >= 1 && h.mirror.appearance.size() == 3, "AppearanceIDs now lists three pieces: the chest is gone from the look");
    CHECK(h.mirror.stat_updates.size() == stat_updates_before + 1, "the stats the chest piece changes are sent: one update of the StatsComponent (plan B3)");
    // the events and the pawn's update (gear, look and stats) left in the same server packet
    size_t pc_packet = 0, pawn_packet = 0;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel == h.pc_ch && h.got[i].reliable) pc_packet = h.packet_of[i];
        if (h.got[i].channel == h.pawn_ch && h.got[i].reliable) pawn_packet = h.packet_of[i];
    }
    // (with the stats' deltas the pawn's chain is 4,045 bits and the events' 3,930: together they no longer fit one 1,028-byte packet, so the
    // update follows the events in the next packet of the same flush; retail's chest piece changes 46 stats, which no single packet holds either)
    CHECK(pc_packet != 0 && pawn_packet >= pc_packet && pawn_packet <= pc_packet + 1, "the storage events and the pawn's update leave in the same flush: one packet or two in a row");
    CHECK(!h.mirror.stat_updates.empty() && !h.mirror.held_chains.empty() && h.mirror.stat_updates.back().chain == h.mirror.held_chains.back(),
          "...and the stats' deltas are in the one chain that carries the HeldItems and AppearanceIDs"); 
    CHECK(mirror_matches(h) && gear_matches(h), "the client's view is the inventory's, storages and gear");
    CHECK(h.s->inventory().at(Bag, 4) && h.s->inventory().at(Bag, 4)->item_record_id == fi::kChest && !h.s->inventory().at(Worn, 2), "the chest is in the bag");
    CHECK(h.s->inventory_dirty() && h.s->inventory_changed() && h.s->item_requests_applied() == 1, "the inventory is marked changed");

    // and on again: from bag slot 4 into Chest; the look is the one it started with
    h.request_both(item_used(3, 4, guid_n(102)), item_activate(3, 4, guid_n(102)));
    CHECK(h.s->inventory().at(Worn, 2) && !h.s->inventory().at(Bag, 4), "the chest is worn again, in Chest");
    CHECK(mirror_matches(h) && gear_matches(h), "the client's view is the inventory's again");
    bool same_look = h.mirror.appearance.size() == look.size();
    for (size_t i = 0; same_look && i < look.size(); ++i) same_look = h.mirror.appearance[i] && *h.mirror.appearance[i] == look[i];
    CHECK(same_look && h.mirror.held_key == key_before + 46, "AppearanceIDs are the original four again, and the HeldItems key moved 23 more");
}

static void test_two_hander_and_slots() {
    std::printf("a two-hander over a main hand and an off hand; rings\n");
    Harness h;
    const size_t events_before = h.mirror.events.size();
    const int key_before = h.mirror.held_key;
    // the Bard wears Scepter (Primary), Focus (Secondary) and Book (Ranged); the Sword2H in bag slot 0 takes Primary and Secondary
    h.request(item_used(3, 0, guid_n(200)), h.pawn_ch);
    CHECK(h.mirror.events.size() == events_before + 6, "six events: the new item out of the bag, and the Scepter and the Focus each added to the bag and taken off");
    CHECK(h.s->inventory().at(Worn, 15) && h.s->inventory().at(Worn, 15)->item_record_id == fi::kSword2H && !h.s->inventory().at(Worn, 16) && h.s->inventory().at(Worn, 17),
          "the sword is in Primary, Secondary is empty, the Book stays");
    CHECK(h.mirror.held_key == key_before + 69, "the HeldItems key moved by 69: three changes of the Equipment storage");
    CHECK(mirror_matches(h) && gear_matches(h), "the client's view is the inventory's");
    CHECK(h.mirror.held_by_key()[15] == fi::kSword2H && h.mirror.held_by_key()[16] == 0, "HeldItems: the sword in Primary, nothing in Secondary");
    // a ring, then the same ring (a second item) into the other hand
    h.request(item_used(3, 2, guid_n(202)), h.pawn_ch);
    CHECK(h.s->inventory().at(Worn, 10) && h.s->inventory().at(Worn, 10)->instance_guid == guid_n(202), "a ring goes to RingRight");
    CHECK(mirror_matches(h) && gear_matches(h), "and the client agrees; a ring changes no AppearanceIDs");
}

static void test_moves_and_swaps() {
    std::printf("moving and swapping inside the bag\n");
    Harness h;
    const size_t events_before = h.mirror.events.size();
    const size_t held_updates = h.mirror.held_updates.size();
    // the potion stack of 5 in slot 1 to slot 32
    h.request(bag_move(h, repl::StorageEventType::Move, 1, 5, guid_n(201), 32), h.pc_ch);
    CHECK(h.mirror.events.size() == events_before + 2 && h.mirror.events[events_before].type == 1 && h.mirror.events[events_before + 1].type == 0 &&
              h.mirror.events[events_before + 1].targets[0].slots[0].slot == 32 && h.mirror.events[events_before + 1].targets[0].slots[0].count == 5,
          "a move is a Remove and an Add, the stack's 5 kept");
    bool both_instigated = !(h.mirror.events[events_before].instigator == repl::GuidValue{}) && !(h.mirror.events[events_before + 1].instigator == repl::GuidValue{});
    CHECK(both_instigated, "both events carry the character as instigator, as the retail moves'");
    CHECK(h.s->inventory().at(Bag, 32) && !h.s->inventory().at(Bag, 1) && mirror_matches(h), "the item is in slot 32 and the client agrees");
    CHECK(h.mirror.held_updates.size() == held_updates, "the pawn's gear is not touched by a move in the bag");
    // swap slot 32 (the potions) with slot 3 (the heavy chest piece)
    const size_t before_swap = h.mirror.events.size();
    h.request(bag_move(h, repl::StorageEventType::Swap, 32, 5, guid_n(201), 3, guid_n(203), 1), h.pc_ch);
    CHECK(h.mirror.events.size() == before_swap + 4, "a swap is four events");
    const auto types = [&] { std::vector<int> v; for (size_t i = before_swap; i < h.mirror.events.size(); ++i) v.push_back(h.mirror.events[i].type); return v; }();
    CHECK(types == std::vector<int>({1, 1, 0, 0}), "Remove, Remove, Add, Add");
    CHECK(h.s->inventory().at(Bag, 3) && h.s->inventory().at(Bag, 3)->instance_guid == guid_n(201) && h.s->inventory().at(Bag, 32)->instance_guid == guid_n(203) && mirror_matches(h),
          "the two changed places and the client agrees");
}

static void test_refusals() {
    std::printf("requests that are refused change nothing\n");
    Harness h;
    const items::Inventory before = h.s->inventory();
    const size_t payloads_before = h.mirror.payloads, held_before = h.mirror.held_updates.size(), stats_before = h.mirror.stat_blocks;
    int bad = 0, n = 0;
    const auto use = [&](const char* what, int storage, int slot, const std::string& guid, uint32_t requested = kAny) {
        ++n;
        bad += refused_cleanly(h, before, what, item_used(storage, slot, guid, requested), h.pawn_ch) ? 0 : 1;
    };
    const auto move = [&](const char* what, const MoveSpec& m) {
        ++n;
        bad += refused_cleanly(h, before, what, storage_move(m), h.pc_ch) ? 0 : 1;
    };
    use("an empty bag slot", 3, 50, guid_n(900));
    use("a bag slot with another instance's guid", 3, 0, guid_n(999));
    use("the zero guid", 3, 0, "00000000000000000000000000000000");
    use("a potion (not wearable)", 3, 1, guid_n(201));
    use("the quest storage", 18, 0, guid_n(900));
    use("storage 0", 0, 0, guid_n(200));
    use("storage 255", 255, 0, guid_n(200));
    use("the vanity storage", 5, 0, guid_n(200));
    use("bag slot -1", 3, -1, guid_n(200));
    use("bag slot 70", 3, 70, guid_n(200));
    use("bag slot INT32_MAX", 3, INT32_MAX, guid_n(200));
    use("bag slot INT32_MIN", 3, INT32_MIN, guid_n(200));
    use("equipment slot 83", 4, 83, guid_n(102));
    use("equipment slot 2 with a bag item's guid", 4, 2, guid_n(200));
    use("an empty equipment slot", 4, 3, guid_n(102));
    use("a slot the item cannot be worn in (the two-hander into Chest)", 3, 0, guid_n(200), 2);
    use("requested slot 0", 3, 0, guid_n(200), 0);
    use("requested slot INT32_MAX", 3, 0, guid_n(200), 0x7FFFFFFFu);
    {
        MoveSpec m = potion_move(h);
        m.to_slot = 2;   // the ring
        move("a Move onto an occupied slot", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.type = 0;
        move("an Add", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.type = 1;
        move("a Remove", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.type = 4;   // a swap onto an empty slot
        move("a Swap onto an empty slot", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.from_count = 9;
        move("more than the stack holds", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.source_guid = m.event_guid = guid_n(998);
        move("an instance that is not in the source slot", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.event_guid = guid_n(200);
        move("an event whose item is not the source slot's", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.from_slot = 60;
        move("an empty source slot", m);
    }
    for (const int slot : {-1, 70, 71, INT32_MAX, INT32_MIN}) {
        MoveSpec m = potion_move(h);
        m.to_slot = slot;
        move("a target slot outside the bag", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.to_object = h.s->bootstrap().setup().guids.equipment;
        move("a move into the Equipment storage", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.from_object = h.s->bootstrap().setup().guids.equipment;
        m.from_slot = 2;
        m.source_guid = m.event_guid = guid_n(102);
        m.from_count = 1;
        move("a move out of the Equipment storage", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.from_object = m.to_object = h.s->bootstrap().setup().guids.quest_storage;
        move("a move in the quest storage", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.to_object = emit::FIntrepidNetworkGUID{777777, 60, 5};
        move("a container that is no storage of the character", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.from_object = emit::FIntrepidNetworkGUID{};
        move("a source container that is the null object", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.has_source = false;
        move("a move with no source slot", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.targets = 2;
        move("a move with two targets", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.targets = 0;
        move("a move with no target", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.type = 4;
        m.to_slot = 3;
        m.target_guid = guid_n(998);   // the client's idea of the target slot's item is wrong
        m.to_count = 1;
        move("a Swap with a wrong guid for the target", m);
    }
    {
        MoveSpec m = potion_move(h);
        m.type = 4;
        m.to_slot = 3;
        m.target_guid = guid_n(203);
        m.to_count = 4;
        move("a Swap with a wrong count for the target", m);
    }
    CHECK(bad == 0, (std::to_string(n) + " requests of every kind: each is refused, counted, sends no storage event and leaves the inventory and the saving flags as they were").c_str());
    CHECK(h.mirror.held_updates.size() == held_before && h.mirror.stat_blocks == stats_before, "the pawn's gear and stats are not touched by refusals");
    CHECK(h.mirror.payloads > payloads_before, "the client's storages were sent again (the correction)");
    CHECK(mirror_matches(h) && gear_matches(h) && h.mirror.unreadable == 0 && !h.s->failed(), "and the client's view is still the inventory's; the session is up");
    h.s->finish("test");
    CHECK(h.sink.inventories.empty(), "a session whose requests were all refused saves no inventory");
}
// C | O | A : Cyb

static void test_refusals_that_need_a_state() {
    std::printf("requests that depend on the inventory\n");
    {
        // a full bag: taking a piece off has nowhere to go, and a two-hander displaces two items for the one place it frees
        Harness h(cyb_with_a_full_bag());
        const items::Inventory before = h.s->inventory();
        CHECK(h.s->inventory().count(Bag) == 70 && h.s->inventory().first_free(Bag) == -1, "(the bag is full)");
        int bad = 0;
        bad += refused_cleanly(h, before, "unequip into a full bag", item_used(4, 2, guid_n(102)), h.pawn_ch) ? 0 : 1;
        bad += refused_cleanly(h, before, "a two-hander displacing two items", item_used(3, 0, guid_n(200)), h.pawn_ch) ? 0 : 1;
        CHECK(bad == 0 && mirror_matches(h) && gear_matches(h), "a full bag: both are refused, nothing changes, the client is told where everything is");
    }
    {
        // an item the catalog does not know
        svc::Character c = cyb_record();
        c.items.push_back(make_item(Bag, 10, 123456789ll, 400));
        Harness h(c);
        const items::Inventory before = h.s->inventory();
        CHECK(refused_cleanly(h, before, "an item of an unknown record", item_used(3, 10, guid_n(400)), h.pawn_ch), "an item whose record content.db does not know is not worn");
    }
}

static void test_budgets() {
    std::printf("the request budgets\n");
    {
        // twelve refused requests in one datagram: eight are looked at, four dropped; four are corrected
        Harness h;
        const size_t payloads = h.mirror.payloads;
        std::vector<fake::Bunch> bunches;
        for (int i = 0; i < 12; ++i) bunches.push_back(h.client.actor(h.pawn_ch, item_used(3, 50, guid_n(900 + i)), true));
        h.client_sends(std::move(bunches));
        h.settle();
        CHECK(h.s->item_requests_refused() == 8 && h.s->requests_dropped() == 4, "12 requests in an instant: 8 refused, 4 dropped for the budget and counted");
        CHECK(h.mirror.payloads == payloads + 12, "and the client was corrected four times (a Backpack, an Equipment and, since Gathering stage 3, a Resource0 payload each): the resync budget");
        // the correction budget fills again: one per two seconds
        h.step(milliseconds(2100));
        h.request(item_used(3, 50, guid_n(900)), h.pawn_ch);
        CHECK(h.mirror.payloads == payloads + 15 && h.s->item_requests_refused() == 9, "two seconds later a refusal is corrected again, once");
        h.request(item_used(3, 50, guid_n(901)), h.pawn_ch);
        CHECK(h.mirror.payloads == payloads + 15 && h.s->item_requests_refused() == 10, "(and not twice in a row)");
        CHECK(mirror_matches(h) && gear_matches(h), "the client ends up with the inventory");
    }
    {
        // the same request twelve times: the first is applied, the others find the item gone, past eight they are dropped
        Harness h;
        std::vector<fake::Bunch> bunches;
        for (int i = 0; i < 12; ++i) bunches.push_back(h.client.actor(h.pawn_ch, item_used(4, 2, guid_n(102)), true));
        h.client_sends(std::move(bunches));
        h.settle();
        CHECK(h.s->item_requests_applied() == 1 && h.s->item_requests_refused() == 7 && h.s->requests_dropped() == 4,
              "the chest taken off twelve times at once: applied once, refused seven times (it is not there), four dropped");
        CHECK(h.s->inventory().at(Bag, 4) && h.s->inventory().at(Bag, 4)->item_record_id == fi::kChest && !h.s->inventory().at(Worn, 2) && h.s->inventory().count(Bag) == 5,
              "the inventory holds the chest in the bag once");
        CHECK(mirror_matches(h) && gear_matches(h) && h.mirror.unreadable == 0, "and the client agrees");
        // a second later the budget is back
        h.step(seconds(1));
        h.request(item_used(3, 4, guid_n(102)), h.pawn_ch);
        CHECK(h.s->item_requests_applied() == 2 && h.s->inventory().at(Worn, 2) && mirror_matches(h) && gear_matches(h), "a second later the chest goes on again");
    }
}

static void test_activate_alone() {
    std::printf("ServerActivateItem\n");
    Harness h;
    const items::Inventory before = h.s->inventory();
    const size_t events = h.mirror.events.size();
    h.request(item_activate(4, 2, guid_n(102)), h.pawn_ch);
    h.request(item_activate(3, 0, guid_n(200)), h.pawn_ch);
    CHECK(h.mirror.events.size() == events && h.s->inventory() == before && h.s->item_requests_applied() == 0 && h.s->item_requests_refused() == 0 && !h.s->failed(),
          "on its own it changes nothing, sends nothing and is not counted: ServerItemUsed carries the request");
    // the pair, in the order the retail client sends it, applied once; the order swapped, the same
    h.request_both(item_activate(4, 2, guid_n(102)), item_used(4, 2, guid_n(102)));
    CHECK(h.s->item_requests_applied() == 1 && h.mirror.events.size() == events + 2 && h.s->inventory().at(Bag, 4), "the pair, activate first, is one unequip: two events");
}

static void test_wire_forms() {
    std::printf("what is on the wire\n");
    Harness h;
    // the request builders write what the retail client wrote: ServerItemUsed's 201 bits for the chest, from a capture's guid
    const BunchWriter used = item_used(4, 2, "b7a32f5ffa5b7f8e82bef4bc" "4ca1d7a9");   // (not a guid of this character: only the size matters)
    CHECK(used.bit_pos() > 0, "ServerItemUsed writes");
    const BunchWriter sr = bag_move(h, repl::StorageEventType::Move, 1, 5, guid_n(201), 32);
    CHECK(sr.bit_pos() > 0, "ServerRequestStorageEvent writes");
    // an event read back from the client's own bunch is the one that was written
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const auto parsed = repl::read_client_bunch(pc, [](const emit::FIntrepidNetworkGUID&) -> const schema::ClassSchema* { return nullptr; }, sr.data(), sr.bit_pos());
    const bool found = parsed && parsed->rpcs.size() == 1 && parsed->rpcs[0].call.decoded && parsed->rpcs[0].call.rpc && std::string(parsed->rpcs[0].call.rpc->name) == "ServerRequestStorageEvent";
    CHECK(found, "the client's bunch reads as one ServerRequestStorageEvent, decoded to its last bit");
    if (found) {
        const auto ev = repl::parse_storage_event(parsed->rpcs[0].call);
        CHECK(ev && ev->type == 2 && ev->move_source.slots.size() == 1 && ev->move_source.slots[0].slot == 1 && ev->move_source.slots[0].count == 5 && ev->targets.size() == 1 &&
                  ev->targets[0].slots[0].slot == 32,
              "a Move from slot 1 (5 items) to slot 32");
    }
}


static void test_hostile() {
    std::printf("hostile requests\n");
    Harness h;
    std::mt19937_64 rng(0xB2B2B2B2ull);
    std::set<std::string> guids;
    for (const auto& it : h.s->inventory().items()) guids.insert(it.instance_guid);
    const auto pick = [&](uint64_t n) { return static_cast<size_t>(rng() % n); };
    const int64_t extremes[] = {0, 1, -1, 2, 3, 69, 70, 71, 82, 83, 99, 100, 255, 256, 65535, INT32_MAX, INT32_MIN, INT32_MAX - 1};
    const auto number = [&]() -> int {
        if (pick(3) == 0) return static_cast<int>(extremes[pick(sizeof extremes / sizeof extremes[0])]);
        return static_cast<int>(pick(90));
    };
    const auto some_guid = [&](const std::vector<svc::InventoryItem>& items) -> std::string {
        if (!items.empty() && pick(3) != 0) return items[pick(items.size())].instance_guid;
        return guid_n(static_cast<uint32_t>(900 + pick(40)));
    };
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    size_t applied_by_use = 0, applied_by_move = 0, merges = 0;
    const size_t kRequests = 2500;
    bool sane = true;
    for (size_t i = 0; i < kRequests; ++i) {
        h.step(milliseconds(120));   // inside the budget: ten a second
        const auto items = h.s->inventory().items();
        for (const auto& it : items) guids.insert(it.instance_guid);
        std::set<std::string> before_guids;
        for (const auto& it : items) before_guids.insert(it.instance_guid);
        const size_t applied = h.s->item_requests_applied();
        const size_t destroyed_before = h.s->items_destroyed();
        int64_t quantity_before = 0;
        for (const auto& it : items) quantity_before += it.quantity;
        switch (pick(5)) {
            case 0:
            case 1: {   // ServerItemUsed: a real item (the right slot and guid, most times) or numbers
                const svc::InventoryItem* it = items.empty() ? nullptr : &items[pick(items.size())];
                const bool real = it && pick(4) != 0;
                const int storage = real ? (it->container == Bag ? 3 : it->container == Worn ? 4 : 18) : static_cast<int>(pick(4) == 0 ? number() & 0xFF : (pick(2) ? 3 : 4));
                const int slot = real ? it->slot : number();
                const std::string guid = real && pick(5) != 0 ? it->instance_guid : some_guid(items);
                const uint32_t requested = pick(3) == 0 ? static_cast<uint32_t>(number()) : kAny;
                h.client_sends({h.client.actor(h.pawn_ch, item_used(storage, slot, guid, requested), true)});
                if (h.s->item_requests_applied() > applied) ++applied_by_use;
                break;
            }
            case 2:
            case 3: {   // ServerRequestStorageEvent between the bag's slots, valid or not
                MoveSpec m;
                m.from_object = m.to_object = g.backpack;
                if (pick(10) == 0) m.to_object = pick(2) ? g.equipment : g.quest_storage;
                if (pick(12) == 0) m.from_object = g.equipment;
                m.type = pick(3) == 0 ? static_cast<uint8_t>(pick(8)) : static_cast<uint8_t>(pick(2) ? 2 : 4);
                const svc::InventoryItem* it = items.empty() ? nullptr : &items[pick(items.size())];
                const bool real = it && pick(4) != 0;
                m.from_slot = real ? it->slot : number();
                m.from_count = real && pick(5) != 0 ? it->quantity : number();
                m.source_guid = m.event_guid = real && pick(6) != 0 ? it->instance_guid : some_guid(items);
                if (pick(10) == 0) m.event_guid = some_guid(items);
                m.to_slot = pick(2) ? static_cast<int>(pick(40)) : number();
                const svc::InventoryItem* other = items.empty() ? nullptr : &items[pick(items.size())];
                if (other && pick(2)) {
                    m.to_slot = other->slot;
                    m.target_guid = pick(4) ? other->instance_guid : some_guid(items);
                    m.to_count = pick(4) ? other->quantity : number();
                }
                m.has_source = pick(20) != 0;
                m.targets = pick(25) == 0 ? pick(3) : 1;
                h.client_sends({h.client.actor(h.pc_ch, storage_move(m), true)});
                if (h.s->item_requests_applied() > applied) ++applied_by_move;
                break;
            }
            default: {   // damaged requests: a valid one cut short or with bits flipped, and noise
                BunchWriter base;
                switch (pick(3)) {
                    case 0: base = item_used(pick(2) ? 3 : 4, static_cast<int>(pick(4)), some_guid(items)); break;
                    case 1: base = item_activate(pick(2) ? 3 : 4, static_cast<int>(pick(4)), some_guid(items)); break;
                    default: base = bag_move(h, repl::StorageEventType::Move, 1, 5, guid_n(201), static_cast<int>(pick(40))); break;
                }
                const uint32_t channel = base.bit_pos() > 0 && pick(2) ? h.pawn_ch : h.pc_ch;
                BunchWriter bad;
                switch (pick(3)) {
                    case 0: bad = with_bits(base, pick(base.bit_pos() + 1)); break;
                    case 1: {
                        std::vector<size_t> at;
                        for (size_t k = 0, n = 1 + pick(3); k < n; ++k) at.push_back(pick(std::max<size_t>(1, base.bit_pos())));
                        bad = flipped_bits(base, at);
                        break;
                    }
                    default: {
                        for (size_t k = 0, n = pick(300); k < n; ++k) bad.write_bit(pick(2) != 0);
                        break;
                    }
                }
                h.client_sends({h.client.actor(channel, bad, pick(2) != 0)});
                break;
            }
        }
        // an applied request keeps the total quantity (a destroy is the one loss, and it is counted)
        if (h.s->item_requests_applied() > applied) {
            int64_t quantity_after = 0;
            for (const auto& it : h.s->inventory().items()) quantity_after += it.quantity;
            if (h.s->items_destroyed() == destroyed_before ? quantity_after != quantity_before : quantity_after > quantity_before) sane = false;
        }
        // a split makes a new stack (its guid is allowed from now on); a join takes a source stack away, which is a merge
        std::set<std::string> after_guids;
        for (const auto& it : h.s->inventory().items()) after_guids.insert(it.instance_guid);
        for (const auto& guid : after_guids) guids.insert(guid);
        if (h.s->item_requests_applied() > applied && h.s->items_destroyed() == destroyed_before && after_guids.size() < before_guids.size()) ++merges;
        if (i % 50 == 49) {
            h.settle();
            sane = sane && inventory_is_sane(h.s->inventory(), guids, h.s->items_destroyed(), merges) && !h.s->failed();
        }
    }
    h.settle();
    sane = sane && inventory_is_sane(h.s->inventory(), guids, h.s->items_destroyed(), merges);
    std::printf("    %zu requests: %zu applied (%zu ServerItemUsed, %zu storage events, %zu destroys), %zu refused, %zu dropped for the budget\n", kRequests, h.s->item_requests_applied(),
                applied_by_use, applied_by_move, h.s->items_destroyed(), h.s->item_requests_refused(), h.s->requests_dropped());
    CHECK(!h.s->failed() && sane,
          "2500 requests, valid, wrong and damaged: the session is up and the inventory is still a valid one, each item in one slot, and no stack lost but by a destroy or a merge (a split may make a new stack)");
    CHECK(h.s->item_requests_applied() > 50 && applied_by_use > 10 && applied_by_move > 10, "(the run did apply requests of both kinds)");
    CHECK(h.mirror.unreadable == 0, "everything the server sent reads");
    // the client was told of every change by events: no resend of the storages is needed to agree (a resync may have come, which agrees too)
    CHECK(mirror_matches(h), "the client's storages equal the inventory");
    CHECK(gear_matches(h), "and its HeldItems and AppearanceIDs equal what is worn");
}

static void test_saving_in_the_session() {
    std::printf("saving the inventory, in the session\n");
    {
        Harness h;
        h.s->finish("test");
        CHECK(h.sink.inventories.empty(), "a session that never changed an item saves no inventory at its end");
    }
    {
        Harness h;
        h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
        h.s->finish("the client quit");
        CHECK(h.sink.inventories.size() == 1 && h.sink.inventories[0].id == kCyb && h.s->inventories_handed_over() == 1, "the end of a session that changed an item hands the inventory over, with the character's id");
        if (!h.sink.inventories.empty()) {
            CHECK(same_items(h.sink.inventories[0].items, h.s->inventory().items()) && h.sink.inventories[0].items.size() == 17, "it is the whole inventory as the session has it: 17 items");
            const auto& items = h.sink.inventories[0].items;
            bool chest_in_bag = false;
            for (const auto& it : items) chest_in_bag = chest_in_bag || (it.item_record_id == fi::kChest && it.container == Bag && it.slot == 4 && it.instance_guid == guid_n(102));
            CHECK(chest_in_bag, "the chest is in bag slot 4 (the same instance: its guid is kept)");
        }
        h.s->finish("again");
        CHECK(h.sink.inventories.size() == 1, "finish is once");
        CHECK(h.sink.positions.empty(), "(no position was saved: the character did not move)");
    }
    {
        // a change and its undoing: the inventory is as it was, but the end still hands it over (the saver may have lost a periodic save)
        Harness h;
        h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
        h.step(milliseconds(150));
        h.request(item_used(3, 4, guid_n(102)), h.pawn_ch);
        CHECK(h.s->inventory() == items::Inventory::from_items(cyb_record().items, h.error).value(), "(the chest is worn again: the inventory is the one it started as)");
        h.s->finish("end");
        CHECK(h.sink.inventories.size() == 1, "it is still handed over: the character service may hold the intermediate state of a lost periodic save");
    }
    {
        // the 60 s tick: it saves a changed inventory, and not the same one twice
        Harness h;
        h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
        CHECK(h.sink.inventories.empty(), "(a change does not save at once: the saving is the interval's)");
        h.step(seconds(30));
        CHECK(h.sink.inventories.empty(), "30 s on: nothing is saved yet");
        h.step(seconds(31));
        CHECK(h.sink.inventories.size() == 1 && !h.s->inventory_dirty() && h.s->inventory_changed(), "after 60 s the changed inventory is handed over");
        h.step(seconds(61));
        CHECK(h.sink.inventories.size() == 1, "60 s later, with nothing changed since: it is not saved again");
        h.request(item_used(3, 4, guid_n(102)), h.pawn_ch);
        h.step(seconds(61));
        CHECK(h.sink.inventories.size() == 2 && same_items(h.sink.inventories[1].items, h.s->inventory().items()) && h.s->inventory().at(Worn, 2),
              "a change after that is handed over at the next interval, as the session has it now");
        h.s->finish("end");
        CHECK(h.sink.inventories.size() == 3, "and the end hands it over once more: it changed this session");
        h.step(seconds(61));
        CHECK(h.sink.inventories.size() == 3, "after finish the session saves no more");
    }
    {
        // no sink: requests are served, nothing is handed over, nothing breaks
        Harness h(cyb_record(), /*with_sink=*/false);
        h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
        h.step(seconds(61));
        h.s->finish("end");
        CHECK(h.s->inventories_handed_over() == 0 && h.s->item_requests_applied() == 1 && !h.s->failed() && mirror_matches(h), "without a PositionSink nothing is handed over");
    }
    {
        // moves are saved as positions and items as inventories: the two do not depend on each other
        Harness h;
        h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
        h.s->finish("end");
        CHECK(h.sink.positions.empty() && h.sink.inventories.size() == 1, "an inventory is saved without a position, and (movement tests) a position without an inventory");
    }
}

static void test_saver_inventories() {
    std::printf("CharacterSaver: inventories\n");
    {
        FakeCharacters api;
        CharacterSaver saver(api, quick());
        saver.save_inventory(kCyb, bard_items());
        CHECK(saver.flush(seconds(3)), "an inventory is saved; flush says everything is");
        const auto s = api.saved_inventories();
        CHECK(s.size() == 1 && s[0].id == kCyb && same_items(s[0].items, bard_items()) && saver.inventories_saved() == 1 && saver.saved() == 0 && saver.failed() == 0 && saver.queued() == 0,
              "the character service got the id and all 17 items as given; the position count is not touched");
    }
    {
        // latest wins: the service is slow, the character changes more
        FakeCharacters api;
        api.hold();
        CharacterSaver saver(api, quick());
        saver.save_inventory("zz", first_items(1));
        CHECK(wait_until([&] { return api.in_flight(); }), "(the worker is inside the first call)");
        saver.save("aa", pos_of(1));
        saver.save_inventory("aa", first_items(1));
        saver.save_inventory("aa", first_items(2));
        saver.save_inventory("aa", first_items(3));
        CHECK(saver.queued() == 1 && saver.replaced() == 2, "while it is busy a character has one entry, with one position and one inventory in it: the later inventories replaced the waiting one (two replaced)");
        api.release();
        CHECK(saver.flush(seconds(3)), "(released)");
        const auto s = api.saved_inventories();
        CHECK(s.size() == 2 && s[0].id == "zz" && s[1].id == "aa" && s[1].items.size() == 3 && api.position_count() == 1,
              "the service saw zz's, then aa's latest inventory (3 items, not 1 or 2) and aa's position: nothing older after something newer");
    }
    {
        FakeCharacters api;
        api.inventory_script = {svc::CallStatus::Unavailable, svc::CallStatus::Unavailable, svc::CallStatus::Ok};
        CharacterSaver saver(api, quick());
        saver.save_inventory("aa", first_items(4));
        CHECK(saver.flush(seconds(3)) && api.inventory_call_count() == 3 && saver.inventories_saved() == 1 && saver.failed() == 0, "an Unavailable service is tried again: two refusals and Ok is one saved inventory, not a failure");
    }
    {
        FakeCharacters api;
        api.inventory_script = {svc::CallStatus::Unavailable, svc::CallStatus::Unavailable, svc::CallStatus::Unavailable, svc::CallStatus::Ok};
        CharacterSaver saver(api, quick());
        saver.save_inventory("aa", first_items(4));
        saver.flush(seconds(3));
        CHECK(api.inventory_call_count() == 3 && saver.inventories_saved() == 0 && saver.failed() == 1 && saver.queued() == 0, "three Unavailable answers and the inventory is given up: counted as failed");
    }
    {
        FakeCharacters api;
        api.inventory_script = {svc::CallStatus::Refused};
        CharacterSaver saver(api, quick());
        saver.save_inventory("aa", first_items(4));
        saver.flush(seconds(3));
        api.inventory_script = {svc::CallStatus::NotFound};
        saver.save_inventory("bb", first_items(4));
        saver.flush(seconds(3));
        CHECK(api.inventory_call_count() == 2 && saver.failed() == 2 && saver.inventories_saved() == 0, "a refusal (items the service's rules do not take) and NotFound are final: one call each, no retry");
    }
    {
        // a position that is saved and an inventory that is not yet: each part on its own count, the saved one not sent again
        FakeCharacters api;
        api.inventory_script = {svc::CallStatus::Unavailable, svc::CallStatus::Ok};
        CharacterSaver saver(api, quick());
        saver.save("aa", pos_of(5));
        saver.save_inventory("aa", first_items(5));
        CHECK(saver.flush(seconds(3)) && api.position_call_count() == 1 && api.inventory_call_count() == 2 && saver.saved() == 1 && saver.inventories_saved() == 1 && saver.failed() == 0,
              "a position and an inventory for one character: the inventory is retried, the position is not sent again");
    }
    {
        // a newer inventory that arrives while an Unavailable one waits to be tried again is the one that is sent
        FakeCharacters api;
        api.inventory_script = {svc::CallStatus::Unavailable, svc::CallStatus::Ok};
        CharacterSaver::Config cfg = quick();
        cfg.retry_delay = milliseconds(300);
        CharacterSaver saver(api, cfg);
        saver.save_inventory("aa", first_items(2));
        wait_until([&] { return api.inventory_call_count() == 1; });
        saver.save_inventory("aa", first_items(6));
        CHECK(saver.flush(seconds(3)), "(after the pause everything is saved)");
        const auto s = api.saved_inventories();
        CHECK(s.size() == 1 && s[0].items.size() == 6 && api.inventory_call_count() == 2, "the retry sends the newer inventory (6 items), not the old one: two calls, one saved");
    }
    {
        // the base class: a service that does not know SaveInventory answers Failed, and the saver gives up on it
        struct OldService : svc::CharacterApi {
            size_t positions = 0;
            svc::CharacterResult get_character(const std::string&) override { return {}; }
            svc::CallStatus save_position(const std::string&, const svc::Position&) override { ++positions; return svc::CallStatus::Ok; }
        } api;
        CharacterSaver saver(api, quick());
        saver.save("aa", pos_of(1));
        saver.save_inventory("aa", first_items(2));
        saver.flush(seconds(3));
        CHECK(api.positions == 1 && saver.saved() == 1 && saver.failed() == 1 && saver.inventories_saved() == 0, "a service without SaveInventory: the position is saved, the inventory is a counted failure (no retry)");
    }
}

static void test_endpoint_saves() {
    std::printf("saving the inventory, through the endpoint\n");
    {
        Endpoints e;
        Rig& rig = *e.rig;
        Joined j = handshake(rig, kA, t0);
        join_world(rig, j, kA, cyb_record(), t0);
        e.use(j, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        const PlayerSession* p = rig.ep.player_at(kA);
        CHECK(p && p->item_requests_applied() == 1 && p->inventory().at(Bag, 4) && e.api.inventory_count() == 0,
              "(a player in the world takes the chest off, in a datagram that holds ServerItemUsed and ServerActivateItem: one unequip, nothing saved yet)");
        exchange(rig, j, kA, {j.client->close_channel()}, t0 + milliseconds(200));
        rig.ep.tick(t0 + milliseconds(250));
        const auto s = e.saves();
        CHECK(rig.ep.session_count() == 0 && s.size() == 1 && s[0].id == kCyb && s[0].items.size() == 17 && has_chest_in_bag(s[0].items) && e.saver->inventories_saved() == 1,
              "the client quits: the character service gets the whole inventory, once: 17 items, the chest in the bag");
    }
    {
        // a character that never changed an item is not written
        Endpoints e;
        Rig& rig = *e.rig;
        Joined j = handshake(rig, kA, t0);
        join_world(rig, j, kA, cyb_record(), t0);
        exchange(rig, j, kA, {j.client->close_channel()}, t0 + milliseconds(200));
        rig.ep.tick(t0 + milliseconds(250));
        CHECK(rig.ep.session_count() == 0 && e.saves().empty() && e.api.inventory_call_count() == 0, "a client that joins and quits without touching an item saves no inventory");
    }
    {
        // the client vanishes: the session times out and the inventory is saved
        Endpoints e;
        Rig& rig = *e.rig;
        Joined j = handshake(rig, kA, t0);
        join_world(rig, j, kA, cyb_record(), t0);
        e.use(j, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        rig.ep.tick(t0 + seconds(30));
        CHECK(rig.ep.session_count() == 1 && e.saves().empty(), "(30 s of silence: still there, nothing saved)");
        rig.ep.tick(t0 + seconds(70));
        const auto s = e.saves();
        CHECK(rig.ep.session_count() == 0 && s.size() == 1 && has_chest_in_bag(s[0].items), "the client times out: its inventory is saved");
        g_log.str("");
    }
    {
        // a second login of the character kicks the first session: its items are saved when it closes, and the second session starts from them
        Endpoints e;
        Rig& rig = *e.rig;
        Joined a = handshake(rig, kA, t0);
        join_world(rig, a, kA, cyb_record(), t0);
        e.use(a, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        Joined b = handshake(rig, kB, t0 + milliseconds(200));
        join_world(rig, b, kB, cyb_record(), t0 + milliseconds(210));   // the record as GetCharacter had it: the kit, the chest worn
        const PlayerSession* pb = rig.ep.player_at(kB);
        CHECK(pb && pb->inventory().at(Bag, 4) && pb->inventory().at(Bag, 4)->item_record_id == fi::kChest && !pb->inventory().at(Worn, 2),
              "the new session starts from the old one's items (the chest in the bag), not from the record the login read");
        CHECK(e.saves().size() == 1 && has_chest_in_bag(e.saves()[0].items), "and the old session's inventory was handed to the saver when the new one took over");
        rig.ep.tick(t0 + seconds(3));   // A's linger ends: it is removed
        CHECK(rig.ep.session_count() == 1 && e.saves().size() == 1, "A's removal saves nothing more, and B saves nothing yet");
        // B puts the chest on and quits: its inventory lands after A's
        const PlayerSession* p2 = rig.ep.player_at(kB);
        (void)p2;
        e.use(b, kB, 3, 4, guid_n(102), t0 + seconds(4));
        exchange(rig, b, kB, {b.client->close_channel()}, t0 + seconds(5));
        rig.ep.tick(t0 + seconds(6));
        const auto s = e.saves();
        CHECK(s.size() == 2 && has_chest_in_bag(s[0].items) && has_chest_worn(s[1].items), "B's own inventory lands after A's: the chest in the bag, then worn");
    }
    {
        // a second login takes over an inventory that differs from the record's, and the old session's final save is lost (the service is down):
        // the new session is marked changed, so when it ends, though the player touched nothing, the carried inventory is saved again
        Endpoints e;
        Rig& rig = *e.rig;
        Joined a = handshake(rig, kA, t0);
        join_world(rig, a, kA, cyb_record(), t0);
        e.use(a, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        e.api.inventory_script = {svc::CallStatus::Unavailable, svc::CallStatus::Unavailable, svc::CallStatus::Unavailable};
        Joined b = handshake(rig, kB, t0 + milliseconds(200));
        join_world(rig, b, kB, cyb_record(), t0 + milliseconds(210));   // the record the login read: the chest still worn
        e.saver->flush(seconds(3));
        CHECK(e.api.inventory_call_count() == 3 && e.api.inventory_count() == 0 && e.saver->failed() == 1,
              "(A's final save: three Unavailable answers, given up on; the service holds nothing of the chest in the bag)");
        const PlayerSession* pb = rig.ep.player_at(kB);
        CHECK(pb && pb->inventory().at(Bag, 4) && pb->inventory_changed() && !pb->inventory_dirty() && pb->inventories_handed_over() == 0,
              "B started from items that differ from the record's: marked changed this session (and nothing handed over yet)");
        rig.ep.tick(t0 + seconds(3));   // A's linger ends
        exchange(rig, b, kB, {b.client->close_channel()}, t0 + seconds(5));
        rig.ep.tick(t0 + seconds(6));
        const auto s = e.saves();
        CHECK(rig.ep.session_count() == 0 && s.size() == 1 && has_chest_in_bag(s[0].items) && s[0].items.size() == 17,
              "B quits having touched nothing: the carried inventory is saved again, and the service has it (17 items, the chest in the bag)");
    }
    {
        // when the old session's items are the record's, nothing is carried that needs a save: a session that touches nothing saves nothing
        Endpoints e;
        Rig& rig = *e.rig;
        Joined a = handshake(rig, kA, t0);
        join_world(rig, a, kA, cyb_record(), t0);
        Joined b = handshake(rig, kB, t0 + milliseconds(200));
        join_world(rig, b, kB, cyb_record(), t0 + milliseconds(210));
        const PlayerSession* pb = rig.ep.player_at(kB);
        CHECK(pb && !pb->inventory_changed() && !pb->inventory_dirty(), "a second login over an unchanged inventory is not marked changed");
        rig.ep.tick(t0 + seconds(3));
        exchange(rig, b, kB, {b.client->close_channel()}, t0 + seconds(5));
        rig.ep.tick(t0 + seconds(6));
        CHECK(rig.ep.session_count() == 0 && e.saves().empty() && e.api.inventory_call_count() == 0, "and neither session saves an inventory");
    }
    {
        // worldd stops: finish_players hands over what the open sessions have, and the later removal does not save again
        Endpoints e;
        Rig& rig = *e.rig;
        Joined a = handshake(rig, kA, t0);
        join_world(rig, a, kA, cyb_record(), t0);
        e.use(a, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        rig.ep.kick_all(login_text::kShuttingDown, t0 + milliseconds(200));
        rig.ep.finish_players("worldd is stopping");
        const auto s = e.saves();
        CHECK(s.size() == 1 && has_chest_in_bag(s[0].items), "worldd stops: finish_players saves the open session's inventory");
        rig.ep.tick(t0 + seconds(5));
        CHECK(rig.ep.session_count() == 0 && e.saves().size() == 1, "and the session's removal afterwards saves nothing again");
    }
    {
        // the 60 s tick through the endpoint, the client alive
        Endpoints e;
        Rig& rig = *e.rig;
        Joined j = handshake(rig, kA, t0);
        join_world(rig, j, kA, cyb_record(), t0);
        e.use(j, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        size_t saves_at_30 = 0;
        for (int sec = 1; sec <= 65; ++sec) {
            exchange(rig, j, kA, {}, t0 + seconds(sec));
            if (sec == 30) saves_at_30 = e.api.inventory_count() + e.saver->queued();
        }
        e.saver->flush(seconds(3));
        const auto s = e.api.saved_inventories();
        CHECK(saves_at_30 == 0 && s.size() == 1 && has_chest_in_bag(s[0].items), "an inventory that changed is saved once at about 60 s, not before, and not again while nothing changes");
    }
    {
        // the 60 s save is lost (three Unavailable answers); the player quits: the end of the session hands the inventory over again
        Endpoints e;
        Rig& rig = *e.rig;
        Joined j = handshake(rig, kA, t0);
        join_world(rig, j, kA, cyb_record(), t0);
        e.use(j, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        e.api.inventory_script = {svc::CallStatus::Unavailable, svc::CallStatus::Unavailable, svc::CallStatus::Unavailable};
        for (int sec = 1; sec <= 65; ++sec) exchange(rig, j, kA, {}, t0 + seconds(sec));
        e.saver->flush(seconds(3));
        CHECK(e.api.inventory_call_count() == 3 && e.api.inventory_count() == 0 && e.saver->failed() == 1, "(the 60 s save: three Unavailable answers, given up on; the service holds nothing)");
        exchange(rig, j, kA, {j.client->close_channel()}, t0 + seconds(66));
        rig.ep.tick(t0 + seconds(67));
        const auto s = e.saves();
        CHECK(rig.ep.session_count() == 0 && s.size() == 1 && has_chest_in_bag(s[0].items), "the player quits standing still: the end of the session hands the inventory over again, and the service has it");
    }
    {
        // the service refuses the inventory (its rules): logged, given up, the session goes on
        Endpoints e;
        Rig& rig = *e.rig;
        Joined j = handshake(rig, kA, t0);
        join_world(rig, j, kA, cyb_record(), t0);
        e.use(j, kA, 4, 2, guid_n(102), t0 + milliseconds(100));
        e.api.inventory_script = {svc::CallStatus::Refused};
        exchange(rig, j, kA, {j.client->close_channel()}, t0 + milliseconds(200));
        rig.ep.tick(t0 + milliseconds(250));
        e.saver->flush(seconds(3));
        spdlog::default_logger()->flush();
        CHECK(e.api.inventory_call_count() == 1 && e.saver->failed() == 1 && g_log.str().find("could not be saved") != std::string::npos, "a refused inventory is one call, counted and logged: no retry");
        g_log.str("");
    }
}

static void test_item_trigger() {
    std::printf("ServerTriggerAbility that names an item\n");
    constexpr int64_t kQuickWit = 6064630736949673984ll;
    Harness h;
    const emit::FIntrepidNetworkGUID ability = h.s->bootstrap().setup().guids.ability;
    const svc::InventoryItem* scepter = h.s->inventory().at(Worn, 15);
    CHECK(scepter != nullptr, "(the Bard wears the Scepter)");
    if (!scepter) return;
    const BunchWriter bunch = trigger_with_item(ability, kQuickWit, 3, 15, items::to_instance(*scepter), 4);
    CHECK(bunch.bit_pos() > 0, "(the trigger with the Scepter as its item writes)");
    const auto resolver = [&](const emit::FIntrepidNetworkGUID& g) -> const schema::ClassSchema* { return g == ability ? &class_named("UAoCAbilityComponent") : nullptr; };
    const auto parsed = repl::read_client_bunch(class_named("PlayerPawn_C"), resolver, bunch.data(), bunch.bit_pos(), client_options());
    const bool found = parsed && parsed->rpcs.size() == 1 && parsed->rpcs[0].call.decoded;
    CHECK(found, "it reads whole: the item is decoded, the call is not half-read any more");
    if (found) {
        const auto t = repl::parse_trigger_ability(parsed->rpcs[0].call);
        CHECK(t && t->ability_guid == kQuickWit && t->client_instance_id == 3 && t->item_slot == 15 && t->item_location == 4, "with the ability, the client's id, the item's slot 15 and its location 4");
    }
    h.request(bunch, h.pawn_ch);
    CHECK(h.s->ability_triggers() == 1 && h.s->ability_ends_sent() == 1 && !h.s->failed(), "the session handles it as any trigger: an ability worldd does not run is answered with ClientEndAbility");
    CHECK(h.s->item_requests_applied() == 0 && h.s->item_requests_refused() == 0, "(and it is no item request)");
}

// ---- the real content.db ---------------------------------------------------------------------------------------------------------------

static void test_real_content_db() {
    const char* real = std::getenv("AOC_CONTENT_DB");
    if (!real || !*real) {
        std::printf("the real content.db: skipped (AOC_CONTENT_DB is not set)\n");
        return;
    }
    std::printf("the real content.db (contentc's item and item_equip_slot rows)\n");
    // the Bard's real kit, and the real two-handed sword in the bag: the same session, on the data the game has
    svc::Character c = cyb_record();
    std::vector<svc::InventoryItem> items;
    for (const auto& it : c.items)
        if (it.container == Worn) items.push_back(it);
    items.push_back(make_item(Bag, 0, fi::kSword2H, 200));
    c.items = items;
    Harness h(c, true, /*real_db=*/true);
    CHECK(h.mirror.unreadable == 0 && mirror_matches(h) && gear_matches(h) && h.mirror.held.size() == 23 && h.mirror.appearance.size() == 4,
          "the join: storages, HeldItems and the four AppearanceIDs are the kit's");
    const size_t events = h.mirror.events.size();
    h.request_both(item_used(4, 2, guid_n(102)), item_activate(4, 2, guid_n(102)));
    CHECK(h.mirror.events.size() == events + 2 && h.s->inventory().at(Bag, 1) && h.s->inventory().at(Bag, 1)->item_record_id == fi::kChest && h.mirror.appearance.size() == 3 &&
              mirror_matches(h) && gear_matches(h),
          "the chest comes off (the starter armor's bCanEquip is 0 in the design data and is not a rule): an Add to bag slot 1 and a Remove, the look loses a piece");
    h.step(milliseconds(150));
    h.request_both(item_used(3, 1, guid_n(102)), item_activate(3, 1, guid_n(102)));
    CHECK(h.s->inventory().at(Worn, 2) && !h.s->inventory().at(Bag, 1) && h.mirror.appearance.size() == 4 && mirror_matches(h) && gear_matches(h), "and goes on again, in Chest");
    h.step(milliseconds(150));
    const size_t before = h.mirror.events.size();
    h.request(item_used(3, 0, guid_n(200)), h.pawn_ch);
    CHECK(h.mirror.events.size() == before + 6 && h.s->inventory().at(Worn, 15) && h.s->inventory().at(Worn, 15)->item_record_id == fi::kSword2H && !h.s->inventory().at(Worn, 16) &&
              mirror_matches(h) && gear_matches(h),
          "the real two-hander takes Primary and Secondary: six events, the Scepter and the Focus in the bag");
    CHECK(h.mirror.unreadable == 0 && !h.s->failed(), "everything the server sent reads");
}

/// The pawn's HeldItems update is built (apply_equipment moves the array key) and the connection cannot take it yet: the reply is built again once the
/// window has room, from the state before it, so the key moves once, as the retail server's answer did (23 for a chest piece), not twice.
static void test_held_items_update_waits_for_the_window() {
    std::printf("the HeldItems update waits for the pawn channel's window\n");
    {
        Harness h;   // the chest worn
        const int key0 = h.mirror.held_key;
        CHECK(key0 > 0 && h.mirror.held.size() == 23, "(the join gave the client HeldItems at its initial key)");
        const size_t room = Connection::kMaxUnackedReliable - h.conn.unacked_reliable(h.pawn_ch);
        clog_channel(h, h.pawn_ch, room);
        CHECK(h.conn.unacked_reliable(h.pawn_ch) == Connection::kMaxUnackedReliable, "(the pawn channel's window is full)");
        h.client_sends({h.client.actor(h.pawn_ch, item_used(4, 2, guid_n(102)), true)});
        CHECK(h.s->item_requests_applied() == 1 && h.s->replies_pending() == 1 && h.mirror.held_key == key0,
              "the chest comes off: the events went out on the PlayerController's channel, the pawn's update waits for the window");
        h.settle();
        CHECK(h.s->replies_pending() == 0 && !h.s->failed(), "once the client acknowledges, the update goes out");
        CHECK(h.mirror.held_key == key0 + 23, (std::string("the HeldItems key moved once, by 23: ") + std::to_string(h.mirror.held_key - key0)).c_str());
        CHECK(mirror_matches(h) && gear_matches(h) && h.mirror.unreadable == 0, "and the client's storages and gear are the inventory's (the chest in the bag, not shown)");
        size_t held_updates_after = 0;
        for (const auto& u : h.mirror.held_updates) held_updates_after += u.first > key0 ? 1 : 0;
        CHECK(held_updates_after == 1, "exactly one HeldItems update reached the client");
    }
    {
        // nothing worn at the join: the first update inserts the 23 entries instead of changing them; the retry must insert again (the state restored),
        // so the client ends with the key an unobstructed equip gives
        const auto equip_chest = [&](bool clog, int& key, size_t& updates, bool& fine) {
            Harness h(record_with(bard_all_in_bag()));
            if (!h.mirror.held.empty() || !h.mirror.held_updates.empty()) fine = false;   // a join with nothing worn sends no HeldItems
            if (clog) clog_channel(h, h.pawn_ch, Connection::kMaxUnackedReliable - h.conn.unacked_reliable(h.pawn_ch));
            svc::InventoryItem chest;
            for (const auto& it : h.s->inventory().items())
                if (it.item_record_id == fi::kChest) chest = it;
            h.client_sends({h.client.actor(h.pawn_ch, item_used(3, chest.slot, chest.instance_guid), true)});
            if (clog && h.s->replies_pending() != 1) fine = false;   // the pawn's update waits
            h.settle();
            key = h.mirror.held_key;
            updates = h.mirror.held_updates.size();
            fine = fine && h.s->replies_pending() == 0 && h.s->item_requests_applied() == 1 && h.mirror.held.size() == 23 && h.mirror.unreadable == 0 && mirror_matches(h) && gear_matches(h);
        };
        int free_key = 0, waited_key = 0;
        size_t free_updates = 0, waited_updates = 0;
        bool free_ok = true, waited_ok = true;
        equip_chest(false, free_key, free_updates, free_ok);
        equip_chest(true, waited_key, waited_updates, waited_ok);
        CHECK(free_ok && waited_ok, "the chest goes on after a join with nothing worn, with and without a full window: the client has HeldItems (23 entries) and the same storages and gear");
        CHECK(free_updates == 1 && waited_updates == 1 && waited_key == free_key && free_key > 0,
              (std::string("one update, and the same array key as without the wait: ") + std::to_string(waited_key) + " against " + std::to_string(free_key)).c_str());
    }
}

// ---- the review's probes (the reviewer's hostile and long scenarios, kept as tests) -----------------------------------------------------

static void test_review_naked_join_then_equip() {
    std::printf("review: join with nothing worn, then equip every item (HeldItems was never sent at the join)\n");
    Harness h(record_with(bard_all_in_bag()));
    CHECK(h.mirror.unreadable == 0, "the join reads");
    CHECK(mirror_matches(h), "the join: the client's storages are the inventory");
    // equip each of the 13 in turn, by the guid in its bag slot
    const auto start = h.s->inventory().items();
    int n = 0;
    bool all_match = true;
    for (const auto& it : start) {
        if (it.container != Bag) continue;
        const svc::InventoryItem* now = h.s->inventory().at(Bag, it.slot);
        if (!now || now->instance_guid != it.instance_guid) continue;
        h.request(item_used(3, it.slot, it.instance_guid), h.pawn_ch);
        ++n;
        if (!(mirror_matches(h) && gear_matches(h))) {
            all_match = false;
            std::printf("    equip %d (record %lld slot %d): client view differs; %s; unreadable=%zu\n", n, static_cast<long long>(it.item_record_id), it.slot,
                        describe_gear(h).c_str(), h.mirror.unreadable);
            break;
        }
    }
    CHECK(n == 13 && h.s->inventory().count(Worn) == 13, "all 13 were worn");
    CHECK(all_match, "after every equip from a naked join the client's storages and gear equal the inventory");
    CHECK(h.mirror.unreadable == 0, "everything the server sent reads");
}

static void test_review_unequip_everything_and_back() {
    std::printf("review: take everything off, put it all on again, twice\n");
    Harness h;
    bool ok = true;
    for (int round = 0; round < 2 && ok; ++round) {
        const auto worn = [&] {
            std::vector<svc::InventoryItem> v;
            for (const auto& it : h.s->inventory().items())
                if (it.container == Worn) v.push_back(it);
            return v;
        }();
        for (const auto& it : worn) {
            h.request(item_used(4, it.slot, it.instance_guid), h.pawn_ch);
            if (!(mirror_matches(h) && gear_matches(h))) {
                ok = false;
                std::printf("    unequip of slot %d: client differs\n", it.slot);
                break;
            }
        }
        if (!ok) break;
        // all on again, from the bag (the items the rules let be worn; the rest stay in the bag)
        const auto bag = h.s->inventory().items();
        for (const auto& it : bag) {
            if (it.container != Bag) continue;
            const svc::InventoryItem* now = h.s->inventory().at(Bag, it.slot);
            if (!now || now->instance_guid != it.instance_guid) continue;
            h.request(item_used(3, it.slot, it.instance_guid), h.pawn_ch);
            if (!(mirror_matches(h) && gear_matches(h))) {
                ok = false;
                std::printf("    equip of slot %d: client differs\n", it.slot);
                break;
            }
        }
    }
    CHECK(ok, "the client's view equals the inventory through two rounds of everything off and on");
    CHECK(h.mirror.unreadable == 0, "everything the server sent reads");
}
// built with C Y B and CoA

static void test_review_full_bag() {
    std::printf("review: a full bag: unequip refused, a two-hander over two items refused, nothing changes\n");
    // 13 worn (the kit) and the bag filled with 70 items: a two-hander in slot 0, potions (not wearable) in the rest
    std::vector<svc::InventoryItem> items;
    for (auto it : bard_items())
        if (it.container == Worn) items.push_back(it);
    for (int s = 0; s < 70; ++s) items.push_back(make_item(Bag, s, s == 0 ? fi::kSword2H : fi::kPotion, 1000 + s));
    Harness h(record_with(items));
    CHECK(mirror_matches(h), "the join");
    const auto before = h.s->inventory().items();
    h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);   // unequip the chest: no room
    CHECK(h.s->inventory().items() == before && h.s->inventory().at(Worn, 2) && mirror_matches(h), "unequip with a full bag refused, nothing changed, the client agrees");
    h.request(item_used(3, 0, guid_n(1000)), h.pawn_ch);   // the Sword2H over the Scepter and the Focus: two items to the bag, one place freed
    CHECK(h.s->inventory().items() == before && h.s->inventory().at(Bag, 0) && h.s->inventory().at(Worn, 15)->item_record_id == fi::kScepter && mirror_matches(h),
          "a two-hander that needs two bag slots with one free is refused, nothing changed");
    CHECK(h.mirror.unreadable == 0 && !h.s->failed(), "everything the server sent reads");
}

static void test_review_empty_character() {
    std::printf("review: a character with no items: every request is refused and the session lives\n");
    Harness h(record_with({}));
    h.request(item_used(3, 0, guid_n(1)), h.pawn_ch);
    h.request(item_used(4, 2, guid_n(1)), h.pawn_ch);
    h.request(bag_move(h, repl::StorageEventType::Move, 0, 1, guid_n(1), 5), h.pc_ch);
    CHECK(!h.s->failed() && h.s->item_requests_applied() == 0 && h.s->inventory().size() == 0, "refused, nothing applied");
    h.s->finish("probe");
    CHECK(h.sink.inventories.empty(), "an empty inventory is never handed to the saver (it would be refused)");
}

static void test_review_saves_after_equip() {
    std::printf("review: the periodic save and the end-of-session save carry the whole set\n");
    Harness h;
    h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
    h.step(seconds(61));
    CHECK(h.sink.inventories.size() == 1 && h.sink.inventories[0].items.size() == 17, "one save of 17 items at the 60 s tick");
    h.request(item_used(3, 4, guid_n(102)), h.pawn_ch);   // chest back on
    h.s->finish("probe");
    CHECK(h.sink.inventories.size() == 2 && h.sink.inventories[1].items.size() == 17 && h.sink.inventories[1].items != h.sink.inventories[0].items, "the final save is the latest");
    h.s->finish("again");
    CHECK(h.sink.inventories.size() == 2, "finish is idempotent");
    const size_t n = h.sink.inventories.size();
    h.request(item_used(4, 2, guid_n(102)), h.pawn_ch);
    h.step(seconds(61));
    CHECK(h.sink.inventories.size() == n, "a request after finish is not saved (a new session carries what it has)");
}

void run_items_session_core_tests() {
    test_join();
    test_unequip_and_equip_the_chest();
    test_two_hander_and_slots();
    test_moves_and_swaps();
    test_activate_alone();
    test_wire_forms();
    test_refusals();
    test_refusals_that_need_a_state();
    test_budgets();
    test_hostile();
    test_saving_in_the_session();
    test_saver_inventories();
    test_endpoint_saves();
    test_item_trigger();
    test_held_items_update_waits_for_the_window();
    test_review_naked_join_then_equip();
    test_review_unequip_everything_and_back();
    test_review_full_bag();
    test_review_empty_character();
    test_review_saves_after_equip();
}

void run_items_session_real_content_db_test() {
    test_real_content_db();
}
