// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_bags_tests.cpp: resource bags, bag stacks and inline consumables session tests
// ============================================================================
#include "items_session_fixture.h"

static void test_resource_join() {
    std::printf("Gathering stage 3: the join opens the resource container with what it holds\n");
    Harness h(record_with(resource_kit()));
    const items::Inventory& inv = h.s->inventory();
    CHECK(inv.grid(R0).cells() == 24 && inv.grid(ItemContainer::Resource1).empty() && inv.count(R0) == 3, "Resource0 is the Sanctus bag's 6 x 4 and holds the three stacks; no other container");
    CHECK(mirror_matches(h), "the client was told every item of every container it holds, the resource ones included");
    const auto oak = h.mirror.storage.find({3, 0});
    CHECK(oak != h.mirror.storage.end() && oak->second.record_id == static_cast<uint64_t>(fr::kOak) && oak->second.quantity == 7, "the oak (x7) sits in the client's Resource0 slot 0");
    // OwnerInfo.ResourceContainers names the one container
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    const repl::Subobject* owner = h.s->bootstrap().pawn().find(g.owner_info);
    const repl::Value* rc = owner ? owner->obj.state.get(*owner->obj.schema, "ResourceContainers") : nullptr;
    const auto* arr = rc ? rc->get_if<repl::ArrayValue>() : nullptr;
    bool named = arr && arr->elements.size() == 3;
    if (named) {
        const auto first = arr->elements[0].values.find(1);
        const auto* o = first == arr->elements[0].values.end() ? nullptr : first->second.get_if<emit::FIntrepidNetworkGUID>();
        named = o && *o == g.resource_storage[0] && arr->elements[1].values.empty() && arr->elements[2].values.empty();
    }
    CHECK(named, "OwnerInfo.ResourceContainers names Resource0 and leaves the other two null");
    CHECK(h.mirror.payloads >= 4, "the join sent the Backpack's, the Equipment's, the Quest storage's and Resource0's payloads");
}
// [CoA + C_Y_B]

static void test_resource_requests() {
    std::printf("Gathering stage 3: the client's drags inside the resource container\n");
    Harness h(record_with(resource_kit()));
    const bs::SessionGuids g = h.s->bootstrap().setup().guids;
    const std::string daffodil = guid_n(301), coal = guid_n(302);
    // a Move inside Resource0: the daffodils from (1, 0) to (3, 1)
    MoveSpec m;
    m.from_object = g.resource_storage[0];
    m.to_object = g.resource_storage[0];
    m.from_slot = 1;
    m.from_count = 3;
    m.to_slot = 9;
    m.source_guid = m.event_guid = daffodil;
    const size_t events = h.mirror.events.size();
    h.request(storage_move(m), h.pc_ch);
    CHECK(h.s->inventory().at(R0, 9) && !h.s->inventory().at(R0, 1) && h.s->inventory().at(R0, 9)->quantity == 3 && h.mirror.events.size() == events + 2 && mirror_matches(h),
          "a Move inside Resource0 is made: a Remove and an Add on the container's guid, and the client agrees");
    const bool on_container = h.mirror.events.size() == events + 2 && h.mirror.events[events + 1].targets[0].object == g.resource_storage[0] && h.mirror.events[events + 1].targets[0].slots[0].slot == 9;
    CHECK(on_container, "...the Add names Resource0's guid and slot 9");

    // refusals change nothing and the client is sent the containers again
    const items::Inventory before = h.s->inventory();
    const size_t refused = h.s->item_requests_refused(), payloads = h.mirror.payloads;
    const auto expect_refused = [&](MoveSpec spec, const char* what) {
        const size_t r0 = h.s->item_requests_refused();
        h.request(storage_move(spec), h.pc_ch);
        const bool ok = h.s->item_requests_refused() == r0 + 1 && h.s->inventory() == before;
        if (!ok) std::printf("    (%s: refused %zu -> %zu)\n", what, r0, h.s->item_requests_refused());
        return ok;
    };
    MoveSpec onto = m;   // the daffodils onto the oak
    onto.from_slot = 9;
    onto.to_slot = 0;
    CHECK(expect_refused(onto, "onto the oak"), "a Move onto another stack is refused (a swap is asked for)");
    MoveSpec destroy = onto;
    destroy.type = static_cast<uint8_t>(repl::StorageEventType::Remove);
    CHECK(expect_refused(destroy, "destroy"), "a Remove whose slot does not hold the event's item (a destroy of the wrong stack) is refused");
    MoveSpec to_bag = m;   // the coal into the Backpack
    to_bag.from_slot = 2;
    to_bag.from_count = 20;
    to_bag.source_guid = to_bag.event_guid = coal;
    to_bag.to_object = g.backpack;
    to_bag.to_slot = 30;
    CHECK(expect_refused(to_bag, "to the Backpack"), "a resource stack dragged into the Backpack is refused");
    MoveSpec from_bag = m;   // a potion into the resource container
    from_bag.from_object = g.backpack;
    from_bag.from_slot = 1;
    from_bag.from_count = 5;
    from_bag.source_guid = from_bag.event_guid = guid_n(201);
    from_bag.to_object = g.resource_storage[0];
    from_bag.to_slot = 20;
    CHECK(expect_refused(from_bag, "from the Backpack"), "a potion dragged into the resource container is refused");
    MoveSpec third = m;   // a container with no bag
    third.from_slot = 9;
    third.to_object = g.resource_storage[2];
    third.to_slot = 0;
    CHECK(expect_refused(third, "third container"), "a drag to Resource2, which the character has no bag for, is refused");
    CHECK(h.s->item_requests_refused() == refused + 5, "five refusals counted");
    CHECK(h.mirror.payloads > payloads && mirror_matches(h), "the client was sent its containers again after the refusals, and agrees");
    // a Fill is a Move between the player's own containers: six of a 14 onto a 7, both oak
    {
        std::vector<svc::InventoryItem> items = resource_kit();
        items.push_back(make_item(R0, 3, fr::kOak, 303, 14));
        Harness f(record_with(items));
        MoveSpec fill;
        fill.type = static_cast<uint8_t>(repl::StorageEventType::Fill);
        fill.from_object = fill.to_object = f.s->bootstrap().setup().guids.resource_storage[0];
        fill.from_slot = 3;
        fill.from_count = 6;
        fill.source_guid = fill.event_guid = guid_n(303);
        fill.to_slot = 0;
        fill.target_guid = guid_n(300);
        fill.to_count = 6;
        const size_t fill_events = f.mirror.events.size();
        f.request(storage_move(fill), f.pc_ch);
        CHECK(f.mirror.events.size() == fill_events + 2 && f.s->inventory().at(R0, 0) && f.s->inventory().at(R0, 0)->quantity == 13 &&
                  f.s->inventory().at(R0, 3) && f.s->inventory().at(R0, 3)->quantity == 8 && mirror_matches(f),
              "a Fill of 6 from a stack of 14 onto a stack of 7 is made like a Move: the target is 13 and the source keeps 8");
    }
    // a Swap in the container is made: the daffodils at slot 9 and the oak at slot 0 change places
    MoveSpec swap = onto;
    swap.type = static_cast<uint8_t>(repl::StorageEventType::Swap);
    swap.target_guid = guid_n(300);
    swap.to_count = 7;
    const size_t swap_events = h.mirror.events.size();
    h.request(storage_move(swap), h.pc_ch);
    CHECK(h.mirror.events.size() == swap_events + 4, "a Swap in the container is four events");
    CHECK(h.s->inventory().at(R0, 0) && h.s->inventory().at(R0, 0)->instance_guid == guid_n(301) && h.s->inventory().at(R0, 9) &&
              h.s->inventory().at(R0, 9)->instance_guid == guid_n(300) && mirror_matches(h),
          "...the two stacks changed places and the client agrees");
}

static void test_resource_repair() {
    std::printf("Gathering stage 3: the login moves the Backpack's resource items to the container and saves that\n");
    std::vector<svc::InventoryItem> items = bard_items();
    items.push_back(make_item(Bag, 4, fr::kOak, 310, 5));
    items.push_back(make_item(Bag, 5, fr::kDaffodil, 311, 3));
    items.push_back(make_item(Bag, 6, fi::kPotion, 312, 2));
    Harness h(record_with(items));
    const items::Inventory& inv = h.s->inventory();
    CHECK(inv.at(R0, 0) && inv.at(R0, 0)->item_record_id == fr::kOak && inv.at(R0, 1) && inv.at(R0, 1)->item_record_id == fr::kDaffodil && !inv.at(Bag, 4) && !inv.at(Bag, 5) && inv.at(Bag, 6),
          "the oak and the daffodils moved from the Backpack to Resource0 (slots 0 and 1); the potion stayed");
    CHECK(mirror_matches(h) && h.mirror.storage.count({3, 0}) == 1 && h.mirror.storage.count({0, 4}) == 0, "the client was told the repaired layout at the join (no resource item in its Backpack)");
    CHECK(h.s->inventory_changed() && h.s->inventory_dirty(), "the session knows the layout differs from the record's and saves it");
    h.s->finish("the test");
    bool saved = false;
    for (const auto& s : h.sink.inventories) {
        bool oak = false, daffodil = false, none_in_bag = true;
        for (const svc::InventoryItem& it : s.items) {
            oak = oak || (it.container == R0 && it.slot == 0 && it.item_record_id == fr::kOak);
            daffodil = daffodil || (it.container == R0 && it.slot == 1 && it.item_record_id == fr::kDaffodil);
            none_in_bag = none_in_bag && !(it.container == Bag && (it.item_record_id == fr::kOak || it.item_record_id == fr::kDaffodil));
        }
        saved = saved || (oak && daffodil && none_in_bag);
    }
    CHECK(saved, "the inventory handed to the saver has the resource items in Resource0");
}
// -- C O A . Cyb --

static void test_resource_no_room_at_login() {
    std::printf("Gathering stage 3: a resource item that finds no room at the login stays in the Backpack\n");
    std::vector<svc::InventoryItem> items = bard_items();
    for (uint32_t i = 0; i < 7; ++i) {   // seven oaks: six fit a 6 x 4 grid
        svc::InventoryItem oak = make_item(Bag, 4 + static_cast<int>(i), fr::kOak, 320 + i, 20);
        oak.quality = static_cast<int32_t>(i + 1);
        items.push_back(oak);
    }
    Harness h(record_with(items));
    const items::Inventory& inv = h.s->inventory();
    CHECK(inv.count(R0) == 6 && inv.at(Bag, 10) && inv.at(Bag, 10)->item_record_id == fr::kOak, "six oaks moved, the seventh stays in the Backpack (nothing is deleted)");
    CHECK(inv.size() == bard_items().size() + 7, "every item is still there");
}

static void test_bag_stacks_session() {
    std::printf("bigger stacks: a session over the real content.db\n");
    const char* path = professions_db_path();
    if (!path) {
        std::printf("  [skip] no content.db (AOC_CONTENT_DB, or dist/content/content.db of the working tree)\n");
        return;
    }
    using bag_stacks::kCoal;
    // a stack of coal as the game makes it: a resource has no durability (a grant tops up only a stack whose durability is the same)
    const auto coal_in = [](int slot, uint32_t n, int32_t quantity) {
        svc::InventoryItem it = make_item(R0, slot, kCoal, n, quantity);
        it.durability = 0;
        return it;
    };
    // the login: a saved stack of 65 coal under the Apprentice Mining Bag loads whole, and the client has the container's list with its component
    Harness h(record_with(mining_bag_kit({coal_in(0, 300, 65)})), true, true, path);
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    const items::ContentItemCatalog catalog(*h.fx.content);
    const auto coal = catalog.info(kCoal);
    CHECK(h.s->inventory().at(R0, 0) && h.s->inventory().at(R0, 0)->quantity == 65 && coal && coal->max_stack == 20 && h.s->inventory().max_stack_for(R0, *coal) == 65 &&
              h.s->inventory().max_stack_for(ItemContainer::Resource1, *coal) == 20,
          "a saved 65 coal loads whole into Resource0 under the Apprentice Mining Bag: the container holds 65, the Sanctus bag's 20");
    const auto client_has = h.mirror.storage.find({3, 0});
    CHECK(h.mirror.unreadable == 0 && mirror_matches(h) && client_has != h.mirror.storage.end() && client_has->second.quantity == 65, "the client was told the stack of 65 and agrees with every stack of every container");
    const repl::Subobject* comp = h.s->bootstrap().pawn().find(g.resource_storage[0]);
    const repl::Value* list = comp && comp->obj.schema ? comp->obj.state.get(*comp->obj.schema, "StorageMaxStackSizeModifiers") : nullptr;
    const auto* array = list ? list->get_if<repl::ArrayValue>() : nullptr;
    const auto tag = array && array->elements.size() == 1 && array->elements[0].values.count(1) ? array->elements[0].values.at(1).get_if<repl::GameplayTag>() : nullptr;
    CHECK(tag && tag->name.text == "Artisanship.Gathering.Mining" && array->elements[0].values.at(2) == repl::Value::u64(0) && array->elements[0].values.at(3) == repl::Value::f32(45.0f),
          "Resource0's component has the list the client reads: Artisanship.Gathering.Mining, Add, 45");
    const repl::Subobject* sanctus_comp = h.s->bootstrap().pawn().find(g.resource_storage[1]);
    CHECK(sanctus_comp && sanctus_comp->obj.schema && !sanctus_comp->obj.state.get(*sanctus_comp->obj.schema, "StorageMaxStackSizeModifiers"), "Resource1 (the Sanctus bag) has no list");

    // the first snapshot as the client reads it: in the join, the one chain that carries Resource0's component carries its list, as the component's first state (the list is not sent later); the
    // Sanctus bag's component carries none.  The container's payload, which names the component by its guid, comes in the join before the component's chain, in the retail login's order: the client
    // has the component, with its list in it, from the moment it has the component at all
    size_t r0_blocks = 0, r0_listed = 0, r1_blocks = 0, r1_listed = 0, r0_chain = 0, r0_payload_chain = 0;
    const repl::ArrayValue* r0_wire_list = nullptr;
    for (const Mirror::ResourceBlock& b : h.mirror.resource_blocks) {
        if (b.index == 0) {
            ++r0_blocks;
            r0_chain = b.chain;
            if (b.list && !b.list->elements.empty()) {
                ++r0_listed;
                r0_wire_list = &*b.list;
            }
        }
        if (b.index == 1) {
            ++r1_blocks;
            r1_listed += b.list && !b.list->elements.empty() ? 1 : 0;
        }
    }
    bool r0_payload_seen = false;
    for (size_t i = 0; i < h.mirror.payload_targets.size() && i < h.mirror.payload_chains.size(); ++i) {
        if (h.mirror.payload_targets[i] == g.resource_storage[0]) {
            r0_payload_seen = true;
            r0_payload_chain = h.mirror.payload_chains[i];
        }
    }
    const auto wire_tag = r0_wire_list && r0_wire_list->elements.size() == 1 && r0_wire_list->elements[0].values.count(1) ? r0_wire_list->elements[0].values.at(1).get_if<repl::GameplayTag>() : nullptr;
    CHECK(h.mirror.unreadable == 0 && r0_blocks == 1 && r0_listed == 1 && wire_tag && wire_tag->name.text == "Artisanship.Gathering.Mining" && r0_wire_list->elements[0].values.at(2) == repl::Value::u64(0) &&
              r0_wire_list->elements[0].values.at(3) == repl::Value::f32(45.0f),
          "the client's Resource0 component, read from the join's own chains, carries the list in its first state, in the one chain that has it: Artisanship.Gathering.Mining, Add, 45");
    CHECK(r1_blocks == 1 && r1_listed == 0, "...and the Sanctus bag's component, in a chain of its own, carries none");
    CHECK(r0_payload_seen && r0_payload_chain < r0_chain, "...in the join's order: the container's payload, then the component with its list (the payload names the component by its guid)");

    // the bag cannot leave while its container holds the stack of 65 (a stack above the item's own most): the take-off and the replacement are refused, nothing changes, the client agrees
    {
        std::vector<svc::InventoryItem> kit = mining_bag_kit({coal_in(0, 300, 65), make_item(Worn, 25, fr::kBagLumber, 125), make_item(Bag, 50, fi::kBag, 130)});
        Harness hold(record_with(kit), true, true, path);
        const bs::SessionGuids& hg = hold.s->bootstrap().setup().guids;
        const items::Inventory before = hold.s->inventory();
        CHECK(before.at(R0, 0) && before.at(R0, 0)->quantity == 65 && before.stack_mods(R0).size() == 1 && mirror_matches(hold), "a character with 65 coal in the Mining container, three bags worn and a bag in the Backpack");
        const auto asked_and_refused = [&](const BunchWriter& bunch, uint32_t channel, const char* what) {
            hold.step(milliseconds(150));
            const size_t refused = hold.s->item_requests_refused(), applied = hold.s->item_requests_applied(), events = hold.mirror.events.size();
            hold.request(bunch, channel);
            const bool ok = bunch.bit_pos() > 0 && hold.s->item_requests_refused() == refused + 1 && hold.s->item_requests_applied() == applied && hold.mirror.events.size() == events &&
                            hold.s->inventory() == before && hold.s->inventory().at(R0, 0) && hold.s->inventory().at(R0, 0)->quantity == 65 && mirror_matches(hold);
            if (!ok) std::printf("    not refused cleanly: %s\n", what);
            return ok;
        };
        CHECK(asked_and_refused(item_used(4, 23, guid_n(123)), hold.pawn_ch, "the take-off"), "the Mining bag taken off while its container holds 65 coal: refused, nothing changes");
        CHECK(asked_and_refused(item_used(3, 50, guid_n(130)), hold.pawn_ch, "the replacement"), "the Sanctus bag worn over it (all three bag slots are taken, the first is the one it would replace): refused, nothing changes");
        // and a resource stack never goes to the Backpack, whatever its count
        MoveSpec to_bag;
        to_bag.from_object = hg.resource_storage[0];
        to_bag.to_object = hg.backpack;
        to_bag.from_slot = 0;
        to_bag.from_count = 65;
        to_bag.to_slot = 30;
        to_bag.source_guid = to_bag.event_guid = guid_n(300);
        CHECK(asked_and_refused(storage_move(to_bag), hold.pc_ch, "to the Backpack"), "a drag of the 65 to the Backpack is refused, nothing changes");
        to_bag.from_count = 20;
        CHECK(asked_and_refused(storage_move(to_bag), hold.pc_ch, "20 to the Backpack"), "...and a drag of 20 of them too");
    }
    // a gather grant of 45 coal on a stack of 20: one stack of 65, then a new stack for the 66th
    Harness gift(record_with(mining_bag_kit({coal_in(0, 300, 20)})), true, true, path);
    const PlayerSession::GmItemResult got = gift.s->gm_give_item(gift.conn, kCoal, 45, gift.t, "the test");
    advance(gift, 200);
    CHECK(got.ok && gift.s->inventory().at(R0, 0) && gift.s->inventory().at(R0, 0)->quantity == 65 && gift.s->inventory().count(R0) == 1 && gift.s->inventory().count_of(kCoal) == 65 && mirror_matches(gift),
          "45 coal on a stack of 20: one stack of 65 in Resource0, and the client agrees");
    const PlayerSession::GmItemResult next = gift.s->gm_give_item(gift.conn, kCoal, 1, gift.t, "the test");
    advance(gift, 200);
    CHECK(next.ok && gift.s->inventory().at(R0, 0)->quantity == 65 && gift.s->inventory().at(R0, 1) && gift.s->inventory().at(R0, 1)->quantity == 1 && gift.s->inventory().count_of(kCoal) == 66 && mirror_matches(gift),
          "the 66th is a new stack of 1 beside it; 66 held in all, and the client agrees");

    // a move of the 65 to the Sanctus container: 20 move and 45 stay
    Harness drag(record_with(mining_bag_kit({coal_in(0, 300, 65)})), true, true, path);
    MoveSpec m;
    m.from_object = drag.s->bootstrap().setup().guids.resource_storage[0];
    m.to_object = drag.s->bootstrap().setup().guids.resource_storage[1];
    m.from_slot = 0;
    m.from_count = 65;
    m.to_slot = 3;
    m.source_guid = m.event_guid = guid_n(300);
    const size_t events = drag.mirror.events.size(), refused = drag.s->item_requests_refused();
    const int64_t total_before = drag.s->inventory().count_of(kCoal);
    drag.request(storage_move(m), drag.pc_ch);
    CHECK(drag.s->item_requests_refused() == refused && drag.s->inventory().at(R0, 0) && drag.s->inventory().at(R0, 0)->quantity == 45 && drag.s->inventory().at(ItemContainer::Resource1, 3) &&
              drag.s->inventory().at(ItemContainer::Resource1, 3)->quantity == 20 && total_before == 65 && drag.s->inventory().count_of(kCoal) == total_before && drag.mirror.events.size() == events + 2 && mirror_matches(drag),
          "65 dragged to Resource1 (holds 20): 20 move and 45 stay, two events, nothing refused, 65 held in all, and the client agrees");

    // the relog: the end of each session hands the inventory over, and a new session from it plays the same stacks and sends the same list
    gift.s->finish("end");
    drag.s->finish("end");
    if (gift.sink.inventories.empty() || drag.sink.inventories.empty()) {
        CHECK(false, "the sessions handed their inventories over");
        return;
    }
    svc::Character after_grant = cyb_record();
    after_grant.items = gift.sink.inventories.back().items;
    Harness relog_grant(after_grant, true, true, path);
    CHECK(relog_grant.s->inventory().at(R0, 0) && relog_grant.s->inventory().at(R0, 0)->quantity == 65 && relog_grant.s->inventory().at(R0, 1) && relog_grant.s->inventory().at(R0, 1)->quantity == 1 &&
              relog_grant.s->inventory().count_of(kCoal) == 66 && mirror_matches(relog_grant),
          "a relog after the grants: the stack of 65 and the stack of 1 load whole, and the client is told them");
    svc::Character after_move = cyb_record();
    after_move.items = drag.sink.inventories.back().items;
    Harness relog_move(after_move, true, true, path);
    CHECK(relog_move.s->inventory().at(R0, 0) && relog_move.s->inventory().at(R0, 0)->quantity == 45 && relog_move.s->inventory().at(ItemContainer::Resource1, 3) &&
              relog_move.s->inventory().at(ItemContainer::Resource1, 3)->quantity == 20 && relog_move.s->inventory().count_of(kCoal) == 65 && mirror_matches(relog_move),
          "a relog after the move: 45 in Resource0 and 20 in Resource1, whole");
    const repl::Subobject* again_comp = relog_grant.s->bootstrap().pawn().find(relog_grant.s->bootstrap().setup().guids.resource_storage[0]);
    const repl::Value* again_list = again_comp && again_comp->obj.schema ? again_comp->obj.state.get(*again_comp->obj.schema, "StorageMaxStackSizeModifiers") : nullptr;
    CHECK(again_list && *again_list == *list, "...and the new session's Resource0 component has the same list");
}

static void test_consumables_scroll_and_elixir() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Consumables: a scroll and an elixir: skipped (no real content.db)\n");
        return;
    }
    std::printf("Consumables: a scroll and an elixir are used through their ability\n");
    svc::Character rec = cyb_record();
    std::vector<svc::InventoryItem> items;
    for (const auto& it : rec.items)
        if (it.container == Worn) items.push_back(it);
    items.push_back(make_item(Bag, 4, gc::kProcessingXpScroll, 310, 5));
    items.push_back(make_item(Bag, 5, gc::kConstitutionScroll, 311, 1));
    svc::InventoryItem elixir = make_item(Bag, 6, gc::kHerbalismElixir, 312, 4);
    elixir.quality = 6;   // Uncommon
    items.push_back(elixir);
    items.push_back(make_item(Bag, 7, gc::kRoastedChicken, 313, 1));
    rec.items = items;
    Harness h(rec, true, true, path);
    const sg::CharacterStats* cs = h.s->character_stats();
    const bs::PlayerSetup& setup = h.s->bootstrap().setup();
    CHECK(h.mirror.unreadable == 0 && !h.s->failed(), "(joined)");
    // the client loads an item's ability only when the join lists it: the abilities of the three consumables are in ReplicatedRecordsToLoad
    const auto listed = [&](int64_t a) { return std::find(h.mirror.records.begin(), h.mirror.records.end(), a) != h.mirror.records.end(); };
    CHECK(listed(gc::kProcessingXpAbility) && listed(gc::kConstitutionAbility) && listed(gc::kHerbalismAbility),
          "the join lists the abilities of the carried scrolls and the elixir in ReplicatedRecordsToLoad (the client sends no trigger for an ability it has not loaded)");
    CHECK(listed(gc::kRoastedChickenAbility), "a meal's ability is listed too: meals are served through it now (ContentDb::consumable_ability: Food)");

    const auto use = [&](int slot, int64_t ability, int64_t hit, uint32_t guid, int32_t id, int hit_after_steps) {
        const svc::InventoryItem* item = h.s->inventory().at(Bag, slot);
        if (!item) return false;
        std::vector<fake::Bunch> sent;
        sent.push_back(h.client.actor(h.pawn_ch, item_used(3, slot, guid_n(guid)), true));
        sent.push_back(h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, ability, id, slot, items::to_instance(*item), 3), true));
        if (hit_after_steps == 0 && hit != 0) sent.push_back(h.client.actor(h.pawn_ch, hit_request_for(setup, ability, gc::kSelfTargeting, hit), true));
        h.client_sends(std::move(sent));
        for (int i = 0; i < 10; ++i) h.step();
        if (hit_after_steps > 0) {
            h.client_sends({h.client.actor(h.pawn_ch, hit_request_for(setup, ability, gc::kSelfTargeting, hit), true)});
            for (int i = 0; i < 15; ++i) h.step();
        } else {
            for (int i = 0; i < 15; ++i) h.step();
        }
        return true;
    };

    // the Processing XP scroll: one off the stack of five, the 300 s buff, +370 on the rating
    const float xp_before = cs->find(gc::kProcessingXpRating)->value;
    const size_t chains = h.got.size();
    CHECK(use(4, gc::kProcessingXpAbility, gc::kProcessingXpHit, 310, 21, 0) && h.mirror.unreadable == 0 && !h.s->failed(), "the Processing XP scroll is used (ServerItemUsed, the trigger and the hit request in one datagram)");
    CHECK(h.s->inventory().at(Bag, 4) && h.s->inventory().at(Bag, 4)->quantity == 4 && h.s->uses_applied() == 1 && h.s->uses_refused() == 0, "one scroll of the stack of five is taken, no refusal");
    const size_t storage_calls = count_calls(pc_calls_since(h, chains), "ClientReceiveStorageEvent");
    CHECK(storage_calls == 1, "the client is told with one storage event");
    CHECK(!h.mirror.events.empty() && h.mirror.events.back().type == static_cast<uint8_t>(repl::StorageEventType::Remove), "... a Remove");
    CHECK(mirror_matches(h), "... and the client's bag agrees with the session's");
    if (storage_calls != 1) std::printf("    %zu storage event call(s) since the use\n", storage_calls);
    const Mirror::EffectSeen* e1 = effect_of(h, gc::kProcessingXpEffect);
    CHECK(e1 && e1->duration == 300.0f, "the buff is on the pawn for 300 s");
    CHECK(cs->find(gc::kProcessingXpRating)->value == xp_before + 370.0f, "Artisan_Processing_XP_Rating rose by the scroll's own 370 (the item's stat block at its quality)");
    CHECK(stats_match(h), "the client's stat arrays are the session's");

    // the Constitution scroll replaces it (one scroll buff at a time) and raises Constitution by 26 for 10,800 s
    const float con_before = cs->find(gc::kConstitution)->value;
    CHECK(use(5, gc::kConstitutionAbility, gc::kConstitutionHit, 311, 22, 0), "the Constitution scroll is used");
    CHECK(h.s->inventory().at(Bag, 5) == nullptr && mirror_matches(h), "the scroll is gone from its slot");
    CHECK(effect_of(h, gc::kProcessingXpEffect) == nullptr, "the first scroll's buff is gone: one scroll at a time");
    CHECK(cs->find(gc::kProcessingXpRating)->value == xp_before && cs->find(gc::kConstitution)->value == con_before + 26.0f, "the XP rating is back, Constitution rose by the scroll's 26");
    bool long_buff = false;
    for (const auto& [id, e] : h.mirror.effect_items) long_buff = long_buff || e.duration == 10800.0f;
    CHECK(long_buff, "the Constitution scroll's buff lasts 10,800 s");

    // the Herbalism elixir (Uncommon): its request comes 150 ms after the use; its buff lasts an hour and does not replace the scroll's
    const float herb_before = cs->find(gc::kHerbalismQuantityRating)->value;
    CHECK(use(6, gc::kHerbalismAbility, gc::kHerbalismHit, 312, 23, 7), "the Herbalism elixir is used");
    const Mirror::EffectSeen* e3 = effect_of(h, gc::kHerbalismEffect);
    CHECK(e3 && e3->duration == 3600.0f && long_buff, "the elixir's buff lasts 3,600 s and the scroll's is still on");
    CHECK(cs->find(gc::kHerbalismQuantityRating)->value == herb_before + 458.0f, "the Herbalism Quantity rating rose by the Uncommon 458");
    CHECK(h.s->inventory().at(Bag, 6) && h.s->inventory().at(Bag, 6)->quantity == 3 && mirror_matches(h) && stats_match(h), "three elixirs are left and the client agrees");

    // a trigger that names a slot holding something else is refused and takes nothing
    const uint64_t used = h.s->uses_applied();
    const svc::InventoryItem* other = h.s->inventory().at(Bag, 6);
    h.client_sends({h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, gc::kProcessingXpAbility, 24, 6, items::to_instance(*other), 3), true)});
    for (int i = 0; i < 15; ++i) h.step();
    CHECK(h.s->uses_applied() == used && h.s->inventory().at(Bag, 6)->quantity == 3 && h.s->ability_ends_sent() >= 1, "the ability of another item in that slot is refused (ClientEndAbility) and nothing is taken");

    // two uses of one scroll within 65 ms: the second finds the cooldown running at its cost step, is refused and takes nothing
    for (int i = 0; i < 60; ++i) h.step();   // the first scroll's cooldown has ended
    const svc::InventoryItem* xp = h.s->inventory().at(Bag, 4);
    const int32_t xp_left = xp ? xp->quantity : 0;
    const repl::ItemInstance xp_item = xp ? items::to_instance(*xp) : repl::ItemInstance{};
    const uint64_t used_before_pair = h.s->uses_applied();
    h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(310)), true),
                    h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, gc::kProcessingXpAbility, 30, 4, xp_item, 3), true),
                    h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(310)), true),
                    h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, gc::kProcessingXpAbility, 31, 4, xp_item, 3), true)});
    for (int i = 0; i < 25; ++i) h.step();
    CHECK(xp_left == 4 && h.s->uses_applied() == used_before_pair + 1 && h.s->inventory().at(Bag, 4) && h.s->inventory().at(Bag, 4)->quantity == xp_left - 1 && mirror_matches(h),
          "two presses of one scroll within 65 ms: one is taken, the second is refused at its cost step and takes nothing");

    // a meal's ServerItemUsed alone does nothing now (the use is the ability's cast, sent in the same datagram): the meal stays and nothing is refused
    const size_t refused = h.s->uses_refused();
    const size_t applied = h.s->uses_applied();
    h.request(item_used(3, 7, guid_n(313)), h.pawn_ch);
    CHECK(h.s->uses_refused() == refused && h.s->inventory().at(Bag, 7) && h.s->inventory().at(Bag, 7)->quantity == 1 && h.s->uses_applied() == applied,
          "a meal's use alone casts nothing (the trigger in the same datagram runs it): the meal stays and nothing is refused");
}

/// A use is paid at its cost step, 65 ms after the trigger: the stack must still be in the bag then, and a death before it lets the scroll go.
static void test_consumables_item_gone_and_death() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Consumables: the stack gone before the cost step, a death before it: skipped (no real content.db)\n");
        return;
    }
    std::printf("Consumables: the stack leaves the bag between the trigger and the cost step; the character dies in that window\n");
    svc::Character rec = cyb_record();
    std::vector<svc::InventoryItem> carried;
    for (const auto& it : rec.items)
        if (it.container == Worn) carried.push_back(it);
    carried.push_back(make_item(Bag, 4, gc::kConstitutionScroll, 330, 1));   // a stack of one: the destroy takes it whole
    carried.push_back(make_item(Bag, 5, gc::kConstitutionScroll, 331, 2));
    carried.push_back(make_item(Bag, 6, gc::kProcessingXpScroll, 332, 1));
    rec.items = carried;
    Harness h(rec, true, true, path);
    const sg::CharacterStats* cs = h.s->character_stats();
    const bs::PlayerSetup& setup = h.s->bootstrap().setup();
    const auto* pipe = h.s->pipeline();
    CHECK(h.mirror.unreadable == 0 && !h.s->failed() && pipe, "(joined)");
    if (!pipe) return;

    // the use of the scroll in slot 4 comes with a destroy of that stack in the same datagram: a sale to a shop or a hand-in within the 65 ms between the trigger and the
    // cost step takes the same way, and the stack is gone when the cost step runs
    MoveSpec destroy;
    destroy.type = static_cast<uint8_t>(repl::StorageEventType::Remove);
    destroy.to_object = setup.guids.backpack;
    destroy.to_slot = 4;
    destroy.to_count = 1;
    destroy.has_source = false;
    destroy.source_guid = destroy.event_guid = destroy.target_guid = guid_n(330);
    const float con_before = cs->find(gc::kConstitution)->value;
    const size_t effects_before = pipe->effect_count(), ends_before = h.s->ability_ends_sent(), chains = h.got.size();
    const uint64_t used_before = h.s->uses_applied();
    const svc::InventoryItem* first = h.s->inventory().at(Bag, 4);
    const repl::ItemInstance first_item = first ? items::to_instance(*first) : repl::ItemInstance{};
    h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(330)), true),
                    h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, gc::kConstitutionAbility, 41, 4, first_item, 3), true),
                    h.client.actor(h.pawn_ch, hit_request_for(setup, gc::kConstitutionAbility, gc::kSelfTargeting, gc::kConstitutionHit), true),
                    h.client.actor(h.pc_ch, storage_move(destroy), true)});
    CHECK(h.s->item_reservations() == 1 && h.s->inventory().at(Bag, 4) == nullptr, "the trigger was accepted (the scroll is reserved) and the stack is destroyed in the same datagram");
    for (int i = 0; i < 25; ++i) h.step();
    CHECK(h.s->uses_applied() == used_before && h.s->items_destroyed() == 1, "the cast took nothing: its item was gone at the cost step");
    CHECK(cs->find(gc::kConstitution)->value == con_before && pipe->effect_count() == effects_before, "no buff: Constitution did not rise and no effect is on the pawn (the hit the client asked for went with the cast)");
    CHECK(pipe->charges_left(gc::kConstitutionAbility) == -1, "no cooldown: the cast that could not be paid started none");
    CHECK(h.s->ability_ends_sent() == ends_before + 1 && h.s->item_reservations() == 0, "the cast was ended (ClientEndAbility) and nothing stays reserved");
    CHECK(count_calls(pc_calls_since(h, chains), "ClientReceiveStorageEvent") == 1 && mirror_matches(h), "the client was told once, by the destroy, and its bag agrees");
    CHECK(h.mirror.unreadable == 0 && !h.s->failed(), "(nothing unreadable)");

    // the next use of the same scroll, at once (500 ms on, inside the 1 s a cooldown would hold), is paid and gives its buff as always
    const svc::InventoryItem* second = h.s->inventory().at(Bag, 5);
    const repl::ItemInstance second_item = second ? items::to_instance(*second) : repl::ItemInstance{};
    h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 5, guid_n(331)), true),
                    h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, gc::kConstitutionAbility, 42, 5, second_item, 3), true),
                    h.client.actor(h.pawn_ch, hit_request_for(setup, gc::kConstitutionAbility, gc::kSelfTargeting, gc::kConstitutionHit), true)});
    for (int i = 0; i < 25; ++i) h.step();
    CHECK(h.s->uses_applied() == used_before + 1 && h.s->inventory().at(Bag, 5) && h.s->inventory().at(Bag, 5)->quantity == 1 && mirror_matches(h),
          "the next use is paid: one scroll of the stack of two is taken and the client agrees");
    CHECK(cs->find(gc::kConstitution)->value == con_before + 26.0f && h.s->item_reservations() == 0, "... and its buff is on (Constitution rose by the scroll's 26)");

    // the character dies after the trigger and before the cost step: the scroll stays in the bag, the reservation is let go, and the hit the client asked for gives nothing
    for (int i = 0; i < 60; ++i) h.step();   // (the cooldown has ended)
    const float xp_before = cs->find(gc::kProcessingXpRating)->value;
    const uint64_t used_before_death = h.s->uses_applied();
    const svc::InventoryItem* last = h.s->inventory().at(Bag, 6);
    const repl::ItemInstance last_item = last ? items::to_instance(*last) : repl::ItemInstance{};
    h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 6, guid_n(332)), true),
                    h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, gc::kProcessingXpAbility, 43, 6, last_item, 3), true),
                    h.client.actor(h.pawn_ch, hit_request_for(setup, gc::kProcessingXpAbility, gc::kSelfTargeting, gc::kProcessingXpHit), true)});
    CHECK(h.s->item_reservations() == 1, "the trigger was accepted: the scroll is reserved for the cast");
    h.s->take_damage(h.conn, 1.0e9, h.t);
    for (int i = 0; i < 25; ++i) h.step();
    CHECK(h.s->dead() && h.s->deaths() == 1, "the character died before the cost step");
    CHECK(h.s->item_reservations() == 0, "the death let the reservation go (a stack of one can be used again)");
    CHECK(h.s->inventory().at(Bag, 6) && h.s->inventory().at(Bag, 6)->quantity == 1 && h.s->uses_applied() == used_before_death, "the scroll is still in its slot and nothing was taken");
    CHECK(cs->find(gc::kProcessingXpRating)->value == xp_before && pipe->stacks_of(gc::kProcessingXpEffect) == 0, "the hit the client asked for before the death gave no buff");
}

void run_items_session_bags_consumables_tests() {
    test_consumables_scroll_and_elixir();
    test_consumables_item_gone_and_death();
    test_resource_join();
    test_resource_requests();
    test_resource_repair();
    test_resource_no_room_at_login();
    test_bag_stacks_session();
}
