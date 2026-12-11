// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/foliage_session_town_tests.inc: a player cutting the trees inside a town, on the real data
//  (registered with AOC_REGISTER_TEST: test_worldd_foliage_session.cpp runs it through aoc_tests::run; it is included from foliage_session_registered.inc)
//
//  The towns' layouts hold trees, plants and stones, and a player cuts them with the call he cuts the painted ones with.  A world with the nodes of the real content.db (a node's level is
//  the test's) and the real region_foliage.tsv (a missing file is a failure here, never a skip):
//
//    a harvest    at Winstead (level 4), where the retail capture's player stood: the channel, the item (Raw Wood Ash), the tree Empty and told to the clients, its regrowth on the open world's
//                 timer, a second cut; a world that starts over has the tree whole, as the painted ones are (KNOWN_ISSUES "Gathering / Restart")
//    other towns  Joeva at level 4 and Winstead at Wilderness: a tree of each is cut, and a stone of Winstead with a pickaxe
//    refusals     what the open world refuses is refused at a town's tree: a gap in the names, an index past the end, no axe, a stone with no pickaxe (an axe worn), out of range, a state the
//                 world does not agree with, an Empty tree
//    the level    Winstead from 4 to 3: a cutting under way ends, the level 4 trees are refused as unknown, those of level 3 are cut
// ============================================================================

namespace town_session {

using town_kit::kWinstead;
using town_kit::kWinsteadL4;
using town_kit::kWinsteadL3;

/// The first instance of the owner whose def is `def_name` (the town's rows are the world's: the map holds them).
static std::optional<uint32_t> first_row_of(foliage::Foliage& f, const char* owner, const std::string& def_name) {
    const auto o = f.map().owner_of(owner);
    if (!o) return std::nullopt;
    for (const uint32_t row : f.map().owners()[*o].rows) {
        if (f.name_of(row) == def_name) return row;
    }
    return std::nullopt;
}

/// The names the client sends for a row: the owner's, the component's and the instance's index.
struct Names {
    std::string owner, component;
    uint32_t    index = 0;
};
static Names names_of(foliage::Foliage& f, uint32_t row) {
    const foliage::FoliageMap::Row& r = f.map().rows()[row];
    const foliage::FoliageMap::Owner& o = f.map().owners()[r.owner];
    return {o.name, o.components[r.component], r.index};
}

/// A player who stands 1 m from the row's instance, at the height the retail player had.
static Player& stand_at(FRig& fr, foliage::Foliage& f, uint32_t row, const char* id_hex, const char* name) {
    const foliage::FoliageMap::Row& r = f.map().rows()[row];
    Player& p = fr.rig.add_player(record_at(id_hex, name, r.x + 100.0, r.y, r.z + 110.0));
    play(p);
    return p;
}

/// The count of an item record in a container of the player's.
static size_t items_of_record(const Player& p, svc::ItemContainer c, int64_t record) {
    size_t n = 0;
    for (const svc::InventoryItem& it : p.s->inventory().items()) n += it.container == c && it.item_record_id == record ? 1 : 0;
    return n;
}

constexpr int64_t kRawWoodAsh = 6064628912716447747ll;   // Resource_Raw_Wood_Ash: what Tree_Ash_Medium_1 gave in the retail capture's frame

}  // namespace town_session

static void test_town_six_captured_harvests() {
    using namespace town_session;
    std::printf("the towns' trees: the six harvests of the retail capture are instances of the world, with the capture's def, state and place\n");
    FRig fr;
    const std::vector<std::pair<int64_t, int>> levels{{kWinstead, 4}};
    if (!fr.open(0.01, true, &levels)) return;
    foliage::Foliage& f = fr.f();
    // where the retail players stood at each start [R: the capture's moves, the last before the call]
    struct Stand {
        int    capture;
        double x, y;
    };
    const Stand stands[] = {{1463, -607528.3, 378357.4}, {1464, -609021.2, 380394.2}, {1465, -606448.8, 378616.5}, {1468, -607229.3, 382297.2}, {1515, -607229.3, 382297.2}};
    size_t starts = 0, found = 0, def_ok = 0, state_ok = 0, near_ok = 0, nearest_ok = 0;
    for (const auto& s : capture_foliage::kStarts) {
        if (std::string(s.owner) != kWinsteadL4) continue;
        ++starts;
        const uint32_t index = s.has_instance ? s.instance : 0u;
        const auto row = f.map().find(s.owner, s.component, index);
        if (!row) continue;
        ++found;
        const std::string component = s.component;
        const char* want = component == "IntrepidGatherableFISMC_2" ? "Tree_Ash_Medium_1" : component == "IntrepidGatherableFISMC_11" ? "Tree_Ash_Large_2" : component == "IntrepidGatherableFISMC_9" ? "Tree_Oak_Medium_3" : "";
        def_ok += f.name_of(*row) == want ? 1 : 0;
        state_ok += f.def_of(*row).row && f.def_of(*row).row->max_state == static_cast<int>(s.state) && f.store().state_of(*row) == static_cast<int>(s.state) ? 1 : 0;
        for (const Stand& st : stands) {
            if (st.capture != s.capture) continue;
            const foliage::FoliageMap::Row& r = f.map().rows()[*row];
            near_ok += std::hypot(r.x - st.x, r.y - st.y) < 170.0 ? 1 : 0;
            double best = 1e18;
            uint32_t best_index = 0;
            for (uint32_t i = 0;; ++i) {
                const auto other = f.map().find(s.owner, s.component, i);
                if (!other) break;
                const foliage::FoliageMap::Row& o = f.map().rows()[*other];
                const double d = std::hypot(o.x - st.x, o.y - st.y);
                if (d < best) {
                    best = d;
                    best_index = i;
                }
            }
            nearest_ok += best_index == index ? 1 : 0;
        }
    }
    CHECK(starts == 6, "(the capture holds six starts at Winstead's town)");
    CHECK(found == starts, "each captured start (owner, component, index) is an instance of the world");
    CHECK(def_ok == starts, "... of the def its item names: _2 Tree_Ash_Medium_1, _11 Tree_Ash_Large_2, _9 Tree_Oak_Medium_3");
    CHECK(state_ok == starts, "... painted in the state the capture saw (the def's maximum)");
    CHECK(near_ok == starts && nearest_ok == starts, "... under 1.7 m from the place the retail player stood, and the nearest instance of its component to it");
}
AOC_REGISTER_TEST(test_town_six_captured_harvests);

static void test_town_tree_harvest() {
    using namespace town_session;
    std::printf("a town's tree from the start to its return: the capture's Ash at Winstead (level 4)\n");
    FRig fr;
    const std::vector<std::pair<int64_t, int>> levels{{kWinstead, 4}};
    if (!fr.open(0.01, true, &levels)) return;
    foliage::Foliage& f = fr.f();
    const auto found = f.map().find(kWinsteadL4, "IntrepidGatherableFISMC_2", 12);
    CHECK(found.has_value(), "the capture's start (IFA_NodeLayoutReplicator_108646108518008_4_0, IntrepidGatherableFISMC_2, 12) is an instance of this world");
    if (!found) return;
    const uint32_t row = *found;
    Player& p = stand_at(fr, f, row, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
    Player& other = stand_at(fr, f, row, "0000000000000000000000000000cc01", "carol");
    fr.rig.run(seconds(2));
    CHECK(f.name_of(row) == "Tree_Ash_Medium_1" && f.store().state_of(row) == foliage::kJuvenile && p.s->cutting_instance() == PlayerSession::kNoInstance, "it is a Tree_Ash_Medium_1, whole (state 1), and nobody cuts it");
    const size_t from = p.got.size(), other_from = other.got.size();
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(p.s->cutting_instance() == row && p.s->foliage_started() == 1 && f.store().locked_by(row) != 0, "the start: this player cuts the instance, and it is locked");
    fr.rig.run(milliseconds(160));
    const auto set = foliage_data_seen(p, from);
    CHECK(set.size() == 1 && set[0].instance == 12 && set[0].owner == kWinsteadL4 && set[0].component == "IntrepidGatherableFISMC_2" && set[0].state == 1 && set[0].duration > 5.0f && set[0].duration < 7.6f,
          "116 ms after the start the client was told FoliageData: the instance 12, its owner and component, state 1, the channel of a medium tree (7.5 s and the T1 axe's speed)");
    CHECK(run_until(fr.rig, [&] { return p.s->foliage_completed() == 1; }, seconds(20)), "the channel completes by the clock");
    fr.rig.run(milliseconds(400));
    CHECK(items_of_record(p, R0, kRawWoodAsh) >= 1, "the item is Raw Wood Ash, in Resource0 (the capture's frame: 1463's Ash)");
    const svc::InventoryItem* axe = p.s->inventory().at(Worn, 29);
    char wear[160];
    std::snprintf(wear, sizeof wear, "the axe lost durability, as it does at a painted tree (150 before, %.2f after)", axe ? static_cast<double>(axe->durability) : -1.0);
    CHECK(axe && axe->durability < 150.0f && axe->durability >= 147.0f, wear);
    CHECK(f.store().state_of(row) == foliage::kEmpty && f.store().locked_by(row) == 0 && p.s->cutting_instance() == PlayerSession::kNoInstance, "the tree is Empty and free again");
    const auto mine = ifa_seen(p, from);
    bool listed = false;
    for (const IfaSeen& s : mine) listed = listed || (s.owner == kWinsteadL4 && std::find(s.changed.begin(), s.changed.end(), std::make_pair(12u, 3u)) != s.changed.end());
    CHECK(listed, "the town's state actor told this client the instance 12 is Empty (index 12, state 3)");
    const auto theirs = ifa_seen(other, other_from);
    bool listed_other = false;
    for (const IfaSeen& s : theirs) listed_other = listed_other || (s.owner == kWinsteadL4 && std::find(s.changed.begin(), s.changed.end(), std::make_pair(12u, 3u)) != s.changed.end());
    CHECK(listed_other, "and a second client standing there was told the same");
    // the tree is refused while it is Empty, and regrows on the open world's timer (x0.01: 3 s Empty, then its growth)
    const size_t before_refusal = p.s->foliage_refused();
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(p.s->foliage_refused() == before_refusal + 1 && p.s->cutting_instance() == PlayerSession::kNoInstance, "the client's stale 'whole' is refused while the tree is Empty");
    fr.rig.run(seconds(60));
    CHECK(f.store().state_of(row) == foliage::kJuvenile && !f.store().deviates(row), "the tree is whole again after its regrowth (the same phases and times as a painted tree's)");
    const size_t restart_count = p.s->foliage_started();
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(p.s->cutting_instance() == row && p.s->foliage_started() == restart_count + 1, "and it is cut again");
    // a world that starts over: the open world's trees are whole again (nothing of the foliage is kept: KNOWN_ISSUES "Gathering / Restart"), and so are the town's
    const uint32_t oak = *f.map().find(fid::kOwner, fid::kFismc0, 0);
    f.harvested(oak, fr.rig.t);
    CHECK(f.store().state_of(oak) == foliage::kEmpty, "(an Oak of the open world is cut too)");
    FRig again;
    if (!again.open(0.01, true, &levels)) return;
    const auto ash_again = again.f().map().find(kWinsteadL4, "IntrepidGatherableFISMC_2", 12);
    const auto oak_again = again.f().map().find(fid::kOwner, fid::kFismc0, 0);
    CHECK(ash_again && oak_again && again.f().store().state_of(*oak_again) == foliage::kAdult && again.f().store().state_of(*ash_again) == foliage::kJuvenile && !again.f().store().deviates(*ash_again),
          "after a restart the Oak of the open world and the town's Ash are whole: the town's trees keep their state across a restart exactly as far as the open world's do");
}
AOC_REGISTER_TEST(test_town_tree_harvest);

static void test_town_other_nodes_and_a_stone() {
    using namespace town_session;
    std::printf("the towns' trees: Joeva (level 4), Winstead (Wilderness) and a stone with a pickaxe\n");
    FRig fr;
    const std::vector<std::pair<int64_t, int>> levels{{town_kit::kJoeva, 4}};
    if (!fr.open(0.01, true, &levels)) return;
    foliage::Foliage& f = fr.f();
    // Joeva at level 4: a tree of the town, cut
    std::optional<uint32_t> joeva;
    for (const char* def : {"Tree_Oak_Medium_3", "Tree_Ash_Medium_1", "Tree_Oak_Medium_1", "Tree_Ash_Medium_3"}) {
        joeva = first_row_of(f, town_kit::kJoevaL4, def);
        if (joeva) break;
    }
    CHECK(joeva.has_value() && f.map().owner_of(town_kit::kJoevaL4).has_value(), "Joeva at level 4 has its own owner (IFA_NodeLayoutReplicator_108646121231993_4_0) with trees of the data's defs");
    if (!joeva) return;
    {
        Player& p = stand_at(fr, f, *joeva, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
        fr.rig.run(seconds(2));
        const Names n = names_of(f, *joeva);
        const int state = f.store().state_of(*joeva);
        p.send_now(foliage_start(n.owner.c_str(), n.component.c_str(), n.index, static_cast<uint64_t>(state)), p.pc_ch);
        CHECK(p.s->cutting_instance() == *joeva, "a tree of Joeva's town: the start is accepted");
        CHECK(run_until(fr.rig, [&] { return p.s->foliage_completed() == 1; }, seconds(25)), "... and the channel completes");
        fr.rig.run(milliseconds(300));
        CHECK(p.s->inventory().count(R0) > 0 && f.store().state_of(*joeva) == foliage::kEmpty, "the logs are in Resource0 and the tree is Empty");
    }
    // Winstead at Wilderness (level 0): the town's trees are the Wilderness layout's, under the name of that level
    const std::vector<std::pair<int64_t, int>> none;
    FRig wilderness;
    if (!wilderness.open(0.01, true, &none)) return;
    foliage::Foliage& g = wilderness.f();
    const auto owner0 = g.map().owner_of(town_kit::kWinsteadL0);
    CHECK(owner0.has_value() && !g.map().owner_of(kWinsteadL4).has_value(), "Winstead at Wilderness has the owner of level 0 (…_0_0) and none of level 4");
    if (!owner0) return;
    std::optional<uint32_t> ash;
    for (const char* def : {"Tree_Ash_Medium_1", "Tree_Oak_Medium_3", "Tree_Oak_Medium_1", "Tree_Ash_Medium_3"}) {
        ash = first_row_of(g, town_kit::kWinsteadL0, def);
        if (ash) break;
    }
    CHECK(ash.has_value(), "(a tree of its layout)");
    if (ash) {
        Player& p = stand_at(wilderness, g, *ash, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
        wilderness.rig.run(seconds(2));
        const Names n = names_of(g, *ash);
        p.send_now(foliage_start(n.owner.c_str(), n.component.c_str(), n.index, static_cast<uint64_t>(g.store().state_of(*ash))), p.pc_ch);
        CHECK(p.s->cutting_instance() == *ash, "a tree of Winstead at Wilderness: the start is accepted");
        CHECK(run_until(wilderness.rig, [&] { return p.s->foliage_completed() == 1; }, seconds(25)) && g.store().state_of(*ash) == foliage::kEmpty, "... the channel completes and the tree is Empty");
    }
    // a stone of Winstead (level 4), with the T1 pickaxe
    FRig stones;
    const std::vector<std::pair<int64_t, int>> w4{{kWinstead, 4}};
    if (!stones.open(0.01, true, &w4)) return;
    foliage::Foliage& h = stones.f();
    std::optional<uint32_t> stone;
    const auto stones_owner = h.map().owner_of(kWinsteadL4);
    CHECK(stones_owner.has_value(), "(Winstead at level 4 has its owner)");
    if (!stones_owner) return;
    for (const uint32_t row : h.map().owners()[*stones_owner].rows) {
        if (h.name_of(row).rfind("Stone_Granite_Medium", 0) == 0) {
            stone = row;
            break;
        }
    }
    CHECK(stone.has_value() && h.def_of(*stone).interactions[2] != nullptr, "Winstead's town has Granite stones with a harvest");
    if (!stone) return;
    Player& p = stand_at(stones, h, *stone, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
    stones.rig.run(seconds(2));
    const Names n = names_of(h, *stone);
    // ... with only the axe and the sickle worn (the pickaxe taken off) a stone is refused as the open world refuses it
    p.send_now(item_used(4, 26, guid_n(126)), p.pawn_ch);
    stones.rig.run(milliseconds(100));
    CHECK(!p.s->inventory().at(Worn, 26) && p.s->inventory().at(Worn, 29) != nullptr, "(the pickaxe is taken off; the axe stays)");
    p.send_now(foliage_start(n.owner.c_str(), n.component.c_str(), n.index, 2), p.pc_ch);
    const auto refused = p.s->foliage_refusals().find("no tool");
    CHECK(refused != p.s->foliage_refusals().end() && refused->second == 1 && p.s->cutting_instance() == PlayerSession::kNoInstance, "a stone with a hatchet: refused (no tool in the stone's slot)");
    int pick_slot = -1;
    for (int slot = 0; slot < items::kBackpackSlots; ++slot) {
        const svc::InventoryItem* it = p.s->inventory().at(Bag, slot);
        if (it && it->instance_guid == guid_n(126)) pick_slot = slot;
    }
    if (pick_slot >= 0) p.send_now(item_used(3, pick_slot, guid_n(126)), p.pawn_ch);
    stones.rig.run(milliseconds(100));
    CHECK(p.s->inventory().at(Worn, 26) != nullptr, "(the pickaxe is worn again)");
    p.send_now(foliage_start(n.owner.c_str(), n.component.c_str(), n.index, 2), p.pc_ch);
    CHECK(p.s->cutting_instance() == *stone, "with the pickaxe the stone is cut");
    CHECK(run_until(stones.rig, [&] { return p.s->foliage_completed() == 1; }, seconds(25)) && h.store().state_of(*stone) == foliage::kEmpty, "... and it goes Empty");
}
AOC_REGISTER_TEST(test_town_other_nodes_and_a_stone);

static void test_town_refusals() {
    using namespace town_session;
    std::printf("the towns' trees: what the open world refuses is refused at a town's tree\n");
    FRig fr;
    const std::vector<std::pair<int64_t, int>> levels{{kWinstead, 4}};
    if (!fr.open(0.01, true, &levels)) return;
    foliage::Foliage& f = fr.f();
    const auto found = f.map().find(kWinsteadL4, "IntrepidGatherableFISMC_2", 12);
    CHECK(found.has_value(), "the capture's tree is an instance of this world");
    if (!found) return;
    const uint32_t row = *found;
    Player& p = stand_at(fr, f, row, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
    fr.rig.run(seconds(2));
    const auto refused = [&](const char* kind) { return p.s->foliage_refusals().count(kind) ? p.s->foliage_refusals().at(kind) : size_t(0); };
    size_t from = p.got.size();
    const auto answered = [&](size_t n) {
        const auto names = pc_call_names_since(p, from);
        return foliage_data_seen(p, from).empty() && names.size() == n && static_cast<size_t>(std::count(names.begin(), names.end(), "ClientInterruptInteractionWithFoliage")) == n &&
               p.s->cutting_instance() == PlayerSession::kNoInstance && f.store().locks() == 0;
    };
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_1", 0, 1), p.pc_ch);
    CHECK(refused("unknown instance") == 1 && answered(1), "_1 is the place of a FoliageType that cannot be cut: the town has no such component");
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 32, 1), p.pc_ch);
    CHECK(refused("unknown instance") == 2 && answered(2), "_2 has 32 instances (0 to 31): the index 32 is no instance");
    p.send_now(foliage_start(kWinsteadL3, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(refused("unknown instance") == 3 && answered(3), "the name of a level the town does not show (3) finds nothing");
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 2), p.pc_ch);
    CHECK(refused("wrong state") == 1 && answered(4), "the client says Adult, the Ash is Juvenile (its maximum): wrong state");
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 0), p.pc_ch);
    CHECK(refused("wrong state") == 2 && answered(5), "the client says Infancy: wrong state");
    // no axe
    p.send_now(item_used(4, 29, guid_n(129)), p.pawn_ch);
    fr.rig.run(milliseconds(100));
    CHECK(!p.s->inventory().at(Worn, 29), "(the axe is taken off)");
    from = p.got.size();
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(refused("no tool") == 1 && answered(1), "no axe: refused");
    int axe_slot = -1;
    for (int slot = 0; slot < items::kBackpackSlots; ++slot) {
        const svc::InventoryItem* it = p.s->inventory().at(Bag, slot);
        if (it && it->instance_guid == guid_n(129)) axe_slot = slot;
    }
    if (axe_slot >= 0) p.send_now(item_used(3, axe_slot, guid_n(129)), p.pawn_ch);
    fr.rig.run(milliseconds(100));
    CHECK(p.s->inventory().at(Worn, 29) != nullptr, "(the axe is worn again)");
    // out of range
    p.s->gm_teleport(p.conn, f.map().rows()[row].x + 20000, f.map().rows()[row].y, f.map().rows()[row].z + 110, fr.rig.t, "the test: far away");
    fr.rig.run(milliseconds(400));
    from = p.got.size();
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(refused("out of range") == 1 && answered(1), "200 m from the tree: out of range");
    p.s->gm_teleport(p.conn, f.map().rows()[row].x + 100, f.map().rows()[row].y, f.map().rows()[row].z + 110, fr.rig.t, "the test: back");
    fr.rig.run(milliseconds(400));
    // cut meanwhile: Empty has no harvest
    f.harvested(row, fr.rig.t);
    from = p.got.size();
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(refused("wrong state") == 3 && answered(1), "the tree was cut meanwhile: the client's 'whole' is stale");
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 3), p.pc_ch);
    CHECK(refused("no interaction") == 1 && answered(2), "and an Empty tree has no harvest");
    CHECK(p.s->foliage_started() == 0 && p.s->foliage_completed() == 0, "no cutting ever started");
}
AOC_REGISTER_TEST(test_town_refusals);

static void test_town_level_change() {
    using namespace town_session;
    std::printf("the towns' trees: Winstead from level 4 to 3 (the foliage follows the level the town shows)\n");
    FRig fr;
    const std::vector<std::pair<int64_t, int>> levels{{kWinstead, 4}};
    if (!fr.open(0.01, true, &levels)) return;
    foliage::Foliage& f = fr.f();
    const auto found4 = f.map().find(kWinsteadL4, "IntrepidGatherableFISMC_2", 12);
    CHECK(found4.has_value(), "the capture's tree is an instance of this world");
    if (!found4) return;
    const uint32_t row4 = *found4;
    Player& p = stand_at(fr, f, row4, "bbec5c86eb101fe5f38c87f0fa22e7d0", "cyb");
    fr.rig.run(seconds(2));
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    fr.rig.run(seconds(1));
    CHECK(p.s->cutting_instance() == row4 && f.store().locked_by(row4) != 0, "a cutting of a level 4 tree is under way");
    // the town grows... down: the node goes to level 3
    fr.towns->set_level(kWinstead, 3);
    fr.rig.world->tick_world(world_time_at(fr.rig.t));
    fr.rig.run(milliseconds(300));
    CHECK(p.s->cutting_instance() == PlayerSession::kNoInstance && p.s->foliage_completed() == 0 && p.s->foliage_cancelled() == 1 && f.store().locks() == 0,
          "the cutting ended with no reward when the town changed level (the tree it was cutting is no tree of the level the town shows now), the lock released");
    CHECK(count_in_log("the cutting of Tree_Ash_Medium_1") >= 1 && count_in_log("the town no longer shows the level this tree is of") >= 1, "... and the log says why");
    const size_t refused_before = p.s->foliage_refused();
    p.send_now(foliage_start(kWinsteadL4, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    const auto unknown = p.s->foliage_refusals().find("unknown instance");
    CHECK(p.s->foliage_refused() == refused_before + 1 && unknown != p.s->foliage_refusals().end() && unknown->second >= 1, "a start on the level 4 name is refused as unknown now");
    const auto row3 = f.map().find(kWinsteadL3, "IntrepidGatherableFISMC_2", 12);
    CHECK(row3.has_value() && *row3 != row4, "the level 3 name finds the level 3 instance of the same component and index");
    if (!row3) return;
    p.s->gm_teleport(p.conn, f.map().rows()[*row3].x + 100, f.map().rows()[*row3].y, f.map().rows()[*row3].z + 110, fr.rig.t, "the test: to the level 3 tree");
    fr.rig.run(milliseconds(500));
    p.send_now(foliage_start(kWinsteadL3, "IntrepidGatherableFISMC_2", 12, 1), p.pc_ch);
    CHECK(p.s->cutting_instance() == *row3, "the level 3 tree is cut");
    CHECK(run_until(fr.rig, [&] { return p.s->foliage_completed() == 1; }, seconds(20)) && f.store().state_of(*row3) == foliage::kEmpty, "... to the end: its tree is Empty");
    CHECK(f.store().state_of(row4) == foliage::kJuvenile, "and the level 4 tree was not touched");
}
AOC_REGISTER_TEST(test_town_level_change);
