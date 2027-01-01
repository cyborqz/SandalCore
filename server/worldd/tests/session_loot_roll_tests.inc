// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/session_loot_roll_tests.inc
//
//  Registered tests of test_worldd_session: a group's loot rolls (social, group chat and group loot).  Whole sessions on the real content.db, the world of
//  session_group_loot_corpse_tests.inc (a Wolf that drops copper, oak and a Glint certificate; the rig, the windows and the takes are its), with the party's rules voted to Need or Greed
//  (or Roll or Pass) for every rarity so that the copper and the oak are rolled for.  Read back from the bytes against the schema: the roll window each member is sent
//  (ClientRequestRollOnGroupItem) and the lines of a roll (ClientCalloutPlayerRollMessage).
//
//    the roll         a click, the window to all three once, three answers, the lines and their order, the winner's bag, the windows that lose the stack
//    forged calls     a start with no window, from too far, with the wrong GUID or slot or corpse, for a Glint stack, for a stack the group does not roll for, after 60 s; an answer from a player
//                     who was not asked, twice, for another item or roll, with a number above 2, Need under Roll or Pass
//    every pass       everyone passed, the stack is free, the open windows are sent again, and the clicker takes it himself
//    a full bag       the winner's bag has no room: the stack waits for him alone, and a relog does not cost him the claim; a take of a stack being rolled is skipped
//    in the middle    a disband, a logout and a relog while the roll runs; the corpse's time running out; one member sharing; Collect All with eight stacks and Greed All with eight rows
//    follow-ups       a master looter, a turn holder who relog; a fighter far away; an ending session and a full reply queue at one corpse; a turn holder who leaves
// ============================================================================
#include "session/loot_window.h"

namespace {

/// The party's rules for a roll test: Round Robin, and every rarity (Common too) on `method` (1 Roll or Pass, 2 Need or Greed).
Rules rl_rules(uint8_t method) {
    Rules r;
    r.default_rule = group_loot::kRoundRobin;
    r.by_rarity = {method, method, method, method, method, method, method};
    return r;
}

/// A roll window as a client was sent it (ClientRequestRollOnGroupItem).
struct RlRequest {
    std::array<uint32_t, 4> transaction{};
    repl::ItemInstance      item;
    uint64_t                default_rule = 99, method = 99;
    double                  start_time = 0;
    float                   lifetime = 0;
};

std::vector<RlRequest> rl_requests_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<RlRequest> out;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientRequestRollOnGroupItem");
        if (!call) continue;
        RlRequest r;
        r.transaction = party_words(*call, "ItemData.TransactionId");
        if (const auto* item = repl::rpcf::as<repl::ItemInstance>(repl::rpcf::value_of(*call->rpc, call->params, "ItemData.ItemData"))) r.item = *item;
        r.default_rule = repl::rpcf::uint_or(repl::rpcf::value_of(*call->rpc, call->params, "ItemData.DefaultAllocationMethod"), 0).value_or(99);
        r.method = repl::rpcf::uint_or(repl::rpcf::value_of(*call->rpc, call->params, "ItemData.AllocationMethod"), 0).value_or(99);
        if (const auto* start = repl::rpcf::as<double>(repl::rpcf::value_of(*call->rpc, call->params, "ItemData.LootStartTime"))) r.start_time = *start;
        if (const auto* life = repl::rpcf::as<float>(repl::rpcf::value_of(*call->rpc, call->params, "ItemData.Lifetime"))) r.lifetime = *life;
        out.push_back(std::move(r));
    }
    return out;
}

/// A line of a roll as a client was sent it (ClientCalloutPlayerRollMessage).
struct RlLine {
    std::array<uint32_t, 4> player{};
    std::string             name;
    uint64_t                type = 99;
    int64_t                 value = -1;
    repl::ItemInstance      item;
    bool                    victory = false;
};

std::vector<RlLine> rl_lines_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<RlLine> out;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientCalloutPlayerRollMessage");
        if (!call) continue;
        RlLine l;
        l.player = party_words(*call, "PlayerRoll.PlayerGuid");
        if (const auto* name = repl::rpcf::as<std::string>(repl::rpcf::value_of(*call->rpc, call->params, "PlayerRoll.PlayerName"))) l.name = *name;
        l.type = repl::rpcf::uint_or(repl::rpcf::value_of(*call->rpc, call->params, "PlayerRoll.RollType"), 0).value_or(99);
        l.value = repl::rpcf::int_or(repl::rpcf::value_of(*call->rpc, call->params, "PlayerRoll.RollValue"), 0).value_or(-1);
        if (const auto* item = repl::rpcf::as<repl::ItemInstance>(repl::rpcf::value_of(*call->rpc, call->params, "Item"))) l.item = *item;
        l.victory = repl::rpcf::bool_or(repl::rpcf::value_of(*call->rpc, call->params, "bVictory"), false).value_or(false);
        out.push_back(std::move(l));
    }
    return out;
}

/// The lines as words: "<name> <type> <value>" and " won" for a victory; "-" for the empty name of the "everyone passed" line.  Type 0 Need, 1 Greed, 2 Pass.
std::string rl_text(const std::vector<RlLine>& lines) {
    std::string out;
    for (const RlLine& l : lines) {
        if (!out.empty()) out += ", ";
        out += (l.name.empty() ? std::string("-") : l.name) + " " + std::to_string(l.type) + " " + std::to_string(l.value) + (l.victory ? " won" : "");
    }
    return out;
}

/// True when every line names the item `record` under the stack's GUID.
bool rl_items_are(const std::vector<RlLine>& lines, int64_t record, const repl::GuidValue& guid) {
    for (const RlLine& l : lines) {
        if (!l.item.has_item || l.item.record_id != static_cast<uint64_t>(record) || !(l.item.guid == guid)) return false;
    }
    return true;
}

/// The numbers the next answers roll, in order (1 to 100): the book's generator is a script.
void rl_numbers(GlRig& rig, const std::vector<uint32_t>& numbers) {
    auto list = std::make_shared<std::vector<uint32_t>>();
    for (const uint32_t n : numbers) list->push_back(n - 1);   // (the roll makes a number of a raw one as 1 + raw % 100)
    auto at = std::make_shared<size_t>(0);
    rig.w.fx.world->aftermath()->rolls().set_numbers([list, at]() { return *at < list->size() ? (*list)[(*at)++] : 0u; });
}

/// Player `who` clicks the stack `slot` of corpse `npc`: ServerStartGroupRollForLoot, as the client writes it.  `item` and `component` make a forged call.
bool rl_start(GlRig& rig, size_t who, uint64_t npc, size_t slot, bool settle = true, std::optional<repl::GuidValue> item = std::nullopt, std::optional<uint64_t> component = std::nullopt,
              std::optional<int64_t> slot_sent = std::nullopt) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const combat::Corpse* c = rig.corpse(npc);
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerStartGroupRollForLoot");
    if (!c || !c->parts || !rpc || !rig.w[who].s) return false;
    emit::FIntrepidNetworkGUID object;
    object.ObjectId = component ? *component : c->parts->loot_component;
    object.ServerId = 60;
    object.Randomizer = 0x6ee87ee4u;
    const repl::GuidValue g = item ? *item : loot_guid(npc, slot);
    repl::RpcParams params;
    bool ok = repl::set_rpc_param(*rpc, params, "LootComponent", repl::Value(object));
    ok = repl::set_rpc_param(*rpc, params, "Slot", repl::Value::i64(slot_sent ? *slot_sent : static_cast<int64_t>(slot))) && ok;
    ok = put_words(*rpc, params, "ItemGuid", {g.a, g.b, g.c, g.d}) && ok;
    if (!ok) return false;
    rig.w.client_sends(rig.w[who], {rig.w[who].client.actor(rig.w[who].s->channel_of(bs::Role::PlayerController), gl_bunch(pc_cls, "ServerStartGroupRollForLoot", params), true)});
    if (settle) rig.w.settle();
    return true;
}

/// Player `who` answers a roll window: ServerRollForItem(TransactionId, ItemID, RollType), type 0 Need, 1 Greed, 2 Pass.
bool rl_answer(GlRig& rig, size_t who, const std::array<uint32_t, 4>& transaction, const repl::GuidValue& item, uint64_t type, bool settle = true) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerRollForItem");
    if (!rpc || !rig.w[who].s) return false;
    repl::RpcParams params;
    bool ok = put_words(*rpc, params, "TransactionId", transaction);
    ok = put_words(*rpc, params, "ItemID", {item.a, item.b, item.c, item.d}) && ok;
    ok = repl::set_rpc_param(*rpc, params, "RollType", repl::Value::u64(type)) && ok;
    if (!ok) return false;
    rig.w.client_sends(rig.w[who], {rig.w[who].client.actor(rig.w[who].s->channel_of(bs::Role::PlayerController), gl_bunch(pc_cls, "ServerRollForItem", params), true)});
    if (settle) rig.w.settle();
    return true;
}

/// A world with `wolves` Wolves, `entered` players in it and the first `n` of them in a party (p1 leads) whose rules roll for every rarity by `method`.
bool rl_party(GlRig& rig, size_t wolves, size_t entered, size_t n, uint8_t method, size_t bagless = SIZE_MAX) {
    if (!rig.prepare(wolves) || rig.wolves.size() != wolves) return false;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    if (!gl_enter(rig, entered, bagless) || !gl_group(rig.w, n, false, pc_cls) || !rig.w[n - 1].s) return false;
    return gl_vote_in(rig, n, rl_rules(method));
}

/// A player's relog: his session ends and a new one of the same character joins in slot `to` and phases in.
bool rl_relog(GlRig& rig, size_t from, size_t to, size_t character, bool with_bag = true) {
    if (!rig.w[from].s) return false;
    rig.w[from].s->finish("a relog");
    rig.w[from].s.reset();
    rig.w.settle();
    return rig.w.enter(to, gl_record(character, with_bag), identity());
}

size_t rl_windows(GlRig& rig, size_t who) { return gl_windows_in(rig.w[who].got, class_named("AoCPlayerControllerBP_C"), 0).size(); }

/// What a payload lists for a player: the slots with an item whose check is off, or whose permission names him (the game's window leaves out the others).
size_t rl_listed_in(const repl::LootPayload& win, const std::array<uint32_t, 4>& me) {
    size_t n = 0;
    for (const repl::StorageSlot& slot : win.data.storage) {
        if (!slot.item.has_item) continue;
        bool names_him = false;
        for (const repl::GuidValue& g : slot.loot_permission) names_him = names_him || (g.a == me[0] && g.b == me[1] && g.c == me[2] && g.d == me[3]);
        if (!slot.check_loot_permission || names_him) ++n;
    }
    return n;
}

/// True when the last window sent to player `who` lists as many stacks as the server counts for him now (loot_slots_listed): the payload and the count come from one decision.
bool rl_agree(GlRig& rig, size_t who, uint64_t npc) {
    const auto windows = gl_windows_in(rig.w[who].got, class_named("AoCPlayerControllerBP_C"), 0);
    const combat::Corpse* c = rig.corpse(npc);
    if (windows.empty() || !c || !rig.w[who].s) return false;
    return rl_listed_in(windows.back(), rig.w.guid_of(who)) == rig.w[who].s->loot_slots_listed(*c);
}

/// The sportfishing crate that goes on the back (a cargo crate): the prize of the crate test.
constexpr int64_t kRlCrate = 6064630197684338693ll;

/// What the world did to player `who` since `marks`: the roll windows and the roll lines he was sent.
size_t rl_traffic(GlRig& rig, size_t who, const GcMarks& marks) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    return rl_requests_in(rig.w[who].got, pc_cls, marks.at[who]).size() + rl_lines_in(rig.w[who].got, pc_cls, marks.at[who]).size();
}

}  // namespace

// -------------------------------------------------------------------------------------------------------------------------------
//  a roll of three
// -------------------------------------------------------------------------------------------------------------------------------

static void test_loot_roll_of_three_members() {
    std::printf("a roll: a click asks the three members once, their answers are lines in order, the highest Need wins, the item goes into one bag and the windows lose it\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 2, 3, 3, group_loot::kNeedOrGreed), "a party of three whose rules roll for every rarity by Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "a Wolf dies by p1's hand: copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    CHECK(ca->loot[0].roll == 2 && ca->loot[1].roll == 2 && ca->loot[2].roll == 0 && ca->share.members.size() == 3 && ca->share.rules[0] == 0 && ca->share.rules[1] == 2 && ca->share.rules[7] == 2,
          "the copper and the oak are rolled for by Need or Greed, the Glint is not; the corpse keeps the three members and the rules of its death");
    CHECK(ca->loot[0].claim.free() && ca->loot[1].claim.free() && ca->loot[2].claim.holder == rig.w.guid_of(0), "the copper and the oak are free for the group, the Glint is the turn's: p1's");
    rig.open(0, a);
    rig.open(1, a);
    const auto win = gl_windows_in(rig.w[0].got, pc_cls, 0);
    CHECK(win.size() == 1 && win[0].data.storage.size() == 3 && !win[0].data.storage[0].check_loot_permission && win[0].data.storage[0].loot_permission.empty() && !win[0].data.storage[1].check_loot_permission &&
              win[0].data.storage[2].check_loot_permission && win[0].allocation.default_method == 0 && win[0].allocation.by_rarity[0] == 2 && win[0].allocation.by_rarity[6] == 2,
          "p1's window: the check is off for the two stacks that are rolled for and on for the Glint, and the window carries the rules of the death");
    const int64_t copper_before[3] = {gl_held(*rig.w[0].s, kGlCopper), gl_held(*rig.w[1].s, kGlCopper), gl_held(*rig.w[2].s, kGlCopper)};
    const int64_t copper = ca->loot[0].quantity;
    rl_numbers(rig, {10, 90, 80});
    const GcMarks before(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper");

    // the roll window: once to each of the three, p3 (who has no loot window open) too
    std::vector<RlRequest> req[3];
    bool once = true;
    for (size_t i = 0; i < 3; ++i) {
        req[i] = rl_requests_in(rig.w[i].got, pc_cls, before.at[i]);
        once = once && req[i].size() == 1;
    }
    CHECK(once, "each of the three was sent the roll window once");
    if (!once) return;
    const RlRequest& r0 = req[0][0];
    const repl::GuidValue guid0 = loot_guid(a, 0);
    const std::array<uint32_t, 4> no_guid{};   // (a template argument list is no place for a macro argument: the comma)
    CHECK(r0.transaction != no_guid && req[1][0].transaction == r0.transaction && req[2][0].transaction == r0.transaction, "with one transaction for the roll, the same for all three");
    CHECK(r0.item.has_item && r0.item.record_id == static_cast<uint64_t>(kGlCopper) && r0.item.quantity == static_cast<uint32_t>(copper) && r0.item.guid == guid0 && req[1][0].item.guid == guid0,
          "naming the item as the loot window shows it: the copper's record, its quantity and the stack's GUID");
    CHECK(r0.default_rule == 0 && r0.method == 2 && r0.lifetime == static_cast<float>(loot::kRollSeconds) && req[2][0].method == 2, "with the group's default rule (Round Robin), the method (Need or Greed) and the roll's time");
    CHECK(r0.start_time > 0.0 && std::fabs(req[1][0].start_time - r0.start_time) < 5.0, "and a start on the client's synchronized clock");
    CHECK(rig.w.fx.world->aftermath()->rolls().size() == 1 && rig.corpse(a)->loot[0].rolling, "one roll is open, and the stack is marked as being rolled");
    // a second click on the same stack: ignored, nobody is sent the window again
    const GcMarks second(rig.w);
    CHECK(rl_start(rig, 1, a, 0), "p2 clicks the same copper while it is rolled");
    CHECK(rl_traffic(rig, 0, second) == 0 && rl_traffic(rig, 1, second) == 0 && rl_traffic(rig, 2, second) == 0 && rig.w.fx.world->aftermath()->rolls().size() == 1, "nothing is sent and no second roll opens");

    // the answers: p1 Need, p2 Greed, p3 Greed
    CHECK(rl_windows(rig, 0) == 1 && rl_windows(rig, 1) == 1 && rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a, "the roll started: the open windows of p1 and p2 stay, and nothing is sent to them again (the stack was listed and is)");
    CHECK(rl_answer(rig, 0, r0.transaction, guid0, 0) && rl_answer(rig, 1, req[1][0].transaction, guid0, 1), "p1 chooses Need, p2 Greed");
    CHECK(rl_windows(rig, 0) == 1 && rl_windows(rig, 1) == 1 && rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a && rig.w.fx.world->aftermath()->rolls().size() == 1,
          "they answered: the windows stay as they are, and the roll runs on");
    CHECK(rl_answer(rig, 2, req[2][0].transaction, guid0, 1), "p3 chooses Greed");
    rig.w.settle();
    for (size_t i = 0; i < 3; ++i) {
        const auto lines = rl_lines_in(rig.w[i].got, pc_cls, before.at[i]);
        CHECK(rl_text(lines) == "p1 0 10, p2 1 90, p3 1 80, p1 0 10 won", ("p" + std::to_string(i + 1) + " reads what each chose and rolled, in order, and then who won: " + rl_text(lines)).c_str());
        CHECK(lines.size() == 4 && rl_items_are(lines, kGlCopper, guid0) && lines[0].player == rig.w.guid_of(0) && lines[1].player == rig.w.guid_of(1) && lines[2].player == rig.w.guid_of(2) &&
                  lines[3].player == rig.w.guid_of(0) && lines[3].victory && !lines[0].victory && !lines[2].victory,
              ("p" + std::to_string(i + 1) + "'s four lines name the players by GUID, the copper by its GUID, and only the last is a victory").c_str());
    }
    CHECK(gl_held(*rig.w[0].s, kGlCopper) == copper_before[0] + copper && gl_held(*rig.w[1].s, kGlCopper) == copper_before[1] && gl_held(*rig.w[2].s, kGlCopper) == copper_before[2],
          "the Need of 10 beat the Greeds of 90 and 80: the copper is in p1's bag, once, and in nobody else's");
    const combat::Corpse* after = rig.corpse(a);
    CHECK(after && after->loot[0].taken && !after->loot[0].rolling && after->loot[0].roll == 0 && after->remaining() == 2 && rig.w.fx.world->aftermath()->rolls().empty(), "the stack is taken, the roll is closed");
    CHECK(gl_removed_slots_in(rig.w[0].got, pc_cls, before.at[0]) == std::vector<int32_t>({0}) && gl_removed_slots_in(rig.w[1].got, pc_cls, before.at[1]) == std::vector<int32_t>({0}) &&
              gl_removed_slots_in(rig.w[2].got, pc_cls, before.at[2]).empty(),
          "the windows of p1 and p2 lose the stack; p3 had none open and is sent no removal");
    CHECK(rl_windows(rig, 0) == 1 && rl_windows(rig, 1) == 1 && rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a && rig.w[0].s->loot_windows_closed() == 0,
          "and no window was sent again and none closed: the oak is still to be rolled for and the Glint is p1's, so something in each window is still his");
    // the stack is gone: a click on it, and a late answer, change nothing
    const GcMarks late(rig.w);
    rl_start(rig, 1, a, 0);
    rl_answer(rig, 2, r0.transaction, guid0, 1);
    CHECK(rl_traffic(rig, 0, late) == 0 && rl_traffic(rig, 1, late) == 0 && rl_traffic(rig, 2, late) == 0, "a click on a stack that was taken, and an answer to a roll that is over, are ignored");
}

AOC_REGISTER_TEST(test_loot_roll_of_three_members);

// -------------------------------------------------------------------------------------------------------------------------------
//  per-item data
// -------------------------------------------------------------------------------------------------------------------------------

/// True when an item's custom data (as the wire carries it) is `data` (as the stack and the bag hold it).
static bool rl_same_data(const std::vector<repl::PersistedCustomData>& wire, const std::vector<svc::ItemCustomData>& data) {
    if (wire.size() != data.size()) return false;
    for (size_t i = 0; i < wire.size(); ++i) {
        if (wire[i].type != data[i].type || wire[i].text != data[i].text) return false;
    }
    return true;
}

static void test_loot_roll_carries_a_stacks_custom_data() {
    std::printf("a stack with per-item data (a fish's length and weight): the window, the roll window and the roll's lines show it, and the winner's bag holds the item with the same data\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 1, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_only);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 1 && ca->loot[0].roll == 2, "a Wolf dies by p1's hand: one stack of copper, rolled for by Need or Greed");
    if (!ca || ca->loot.size() != 1) return;
    // (a creature's tables give no per-item data: the stack is given some here, as the stack of a landed fish has)
    const std::vector<svc::ItemCustomData> data = {{svc::kCustomDataFishLength, "123.5"}, {svc::kCustomDataFishWeight, "7.25"}};
    const_cast<combat::LootStack&>(ca->loot[0]).custom_data = data;
    const int64_t copper = ca->loot[0].quantity;
    rig.open(0, a);
    rig.open(1, a);
    const auto win = gl_windows_in(rig.w[0].got, pc_cls, 0);
    CHECK(win.size() == 1 && win[0].data.storage.size() == 1 && rl_same_data(win[0].data.storage[0].item.custom_data, data), "the loot window shows the stack's item with its data");
    rl_numbers(rig, {10, 90, 80});
    const GcMarks before(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the stack");
    bool windows_carry_it = true;
    std::vector<RlRequest> req[3];
    for (size_t i = 0; i < 3; ++i) {
        req[i] = rl_requests_in(rig.w[i].got, pc_cls, before.at[i]);
        windows_carry_it = windows_carry_it && req[i].size() == 1 && rl_same_data(req[i][0].item.custom_data, data);
    }
    CHECK(windows_carry_it, "each member's roll window names the item with its data");
    if (req[0].size() != 1) return;
    const repl::GuidValue guid0 = loot_guid(a, 0);
    CHECK(rl_answer(rig, 0, req[0][0].transaction, guid0, 0) && rl_answer(rig, 1, req[0][0].transaction, guid0, 1) && rl_answer(rig, 2, req[0][0].transaction, guid0, 1), "p1 chooses Need, p2 and p3 Greed");
    rig.w.settle();
    bool lines_carry_it = true;
    for (size_t i = 0; i < 3; ++i) {
        const auto lines = rl_lines_in(rig.w[i].got, pc_cls, before.at[i]);
        lines_carry_it = lines_carry_it && lines.size() == 4;
        for (const RlLine& l : lines) lines_carry_it = lines_carry_it && rl_same_data(l.item.custom_data, data);
    }
    CHECK(lines_carry_it, "every line of the roll, the winner's too, names the item with its data");
    int64_t held_with_data = 0, held_without = 0;
    for (const svc::InventoryItem& it : rig.w[0].s->inventory().items()) {
        if (it.item_record_id != kGlCopper) continue;
        (it.custom_data == data ? held_with_data : held_without) += it.quantity;
    }
    CHECK(held_with_data == copper && held_without == 0, "the winner's bag holds the item with the same data, once");
    int64_t other_bags = 0;
    for (size_t i = 1; i < 3; ++i) other_bags += gl_held(*rig.w[i].s, kGlCopper);
    CHECK(other_bags == 0 && rig.corpse(a) && rig.corpse(a)->loot[0].taken, "and nobody else's does");
}

AOC_REGISTER_TEST(test_loot_roll_carries_a_stacks_custom_data);

// -------------------------------------------------------------------------------------------------------------------------------
//  forged starts and answers
// -------------------------------------------------------------------------------------------------------------------------------

static void test_loot_roll_forged_calls() {
    std::printf("a roll: a start with no window, from too far, with a wrong GUID, slot or corpse, for a Glint, a Common stack or after 60 s, and a forged answer, change nothing\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 4, 4, 3, group_loot::kNeedOrGreed), "four players enter, p1, p2 and p3 are in a party (Need or Greed for every rarity), p4 is alone");   // (and four Wolves: a, b, c and d below)
    if (!rig.w[3].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const auto at_distance = [&](uint64_t wolf, size_t who, double metres) {
        const world::WorldActor* a = rig.w.fx.world->registry().find(wolf);
        return a && rig.w[who].s->gm_teleport(rig.w[who].conn, a->x + metres * 100.0, a->y, kChatZ, rig.w.t, "the loot test").status == PlayerSession::GmMoveResult::Status::Moved;
    };
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const uint64_t b = rig.next_wolf(rig.copper_only);
    rig.kill(b, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3 && rig.corpse(b), "the first Wolf leaves a corpse of three stacks and the second a corpse");
    if (!ca || ca->loot.size() != 3 || !rig.corpse(b)) return;
    rig.open(0, a);
    rig.open(1, a);
    const GcMarks marks(rig.w);
    const int64_t held[4] = {gl_held(*rig.w[0].s, kGlCopper), gl_held(*rig.w[1].s, kGlCopper), gl_held(*rig.w[2].s, kGlCopper), gl_held(*rig.w[3].s, kGlCopper)};
    const auto nothing_happened = [&](const char* what) {
        bool quiet = rig.w.fx.world->aftermath()->rolls().empty();
        for (size_t i = 0; i < 4; ++i) quiet = quiet && rl_traffic(rig, i, marks) == 0 && gl_held(*rig.w[i].s, kGlCopper) == held[i];
        CHECK(quiet && rig.corpse(a)->remaining() == 3 && !rig.corpse(a)->loot[0].rolling, (std::string(what) + ": no window, no line, no roll, nothing in a bag").c_str());
    };
    CHECK(rl_start(rig, 2, a, 0), "p3, who has no loot window open, clicks the copper");
    nothing_happened("a start with no window open");
    CHECK(rl_start(rig, 3, a, 0), "p4, in no party and with no window, clicks it");
    nothing_happened("a start by a player who shares nothing");
    CHECK(rl_start(rig, 0, a, 0, true, loot_guid(a, 1)), "p1 clicks slot 0 with the GUID of slot 1");
    nothing_happened("a wrong item GUID");
    CHECK(rl_start(rig, 0, a, 0, true, std::nullopt, std::nullopt, 9), "p1 clicks slot 9");
    nothing_happened("a slot that is none");
    CHECK(rl_start(rig, 0, a, 0, true, std::nullopt, rig.corpse(b)->parts->loot_component), "p1 clicks the copper of a with the loot component of another corpse");
    nothing_happened("another corpse's loot component");
    CHECK(rl_start(rig, 0, a, 2), "p1 clicks the Glint certificate");
    nothing_happened("a Glint stack");
    CHECK(at_distance(a, 1, 30.0), "p2 walks 30 m from the corpse (25 m is the most)");
    rig.w.settle();
    CHECK(rl_start(rig, 1, a, 0), "and clicks the copper");
    nothing_happened("a start from too far");
    CHECK(at_distance(a, 1, 2.0), "p2 comes back");
    rig.w.settle();
    // a forged answer to a roll that runs
    const GcMarks pre(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper: a roll opens");
    const auto req = rl_requests_in(rig.w[1].got, pc_cls, pre.at[1]);
    CHECK(req.size() == 1 && rig.w.fx.world->aftermath()->rolls().size() == 1, "p2 was asked, one roll runs");
    if (req.size() != 1) return;
    const repl::GuidValue guid0 = loot_guid(a, 0);
    const GcMarks open(rig.w);
    CHECK(rl_answer(rig, 3, req[0].transaction, guid0, 1), "p4, who was not asked, answers with the roll's transaction");
    CHECK(rl_answer(rig, 1, req[0].transaction, loot_guid(a, 1), 1), "p2 answers with another item's GUID");
    CHECK(rl_answer(rig, 1, {0x1111u, 0x2222u, 0x3333u, 0x4444u}, guid0, 1), "p2 answers with another transaction");
    CHECK(rl_answer(rig, 1, req[0].transaction, guid0, 5), "p2 answers with a roll type of 5");
    bool silent = true;
    for (size_t i = 0; i < 4; ++i) silent = silent && rl_lines_in(rig.w[i].got, pc_cls, open.at[i]).empty();
    CHECK(silent && rig.w.fx.world->aftermath()->rolls().size() == 1, "none of them is counted: no line, and the roll runs on");
    CHECK(rl_answer(rig, 1, req[0].transaction, guid0, 1), "p2 answers Greed");
    CHECK(rl_answer(rig, 1, req[0].transaction, guid0, 0), "and then Need");
    CHECK(rl_answer(rig, 1, req[0].transaction, guid0, 2), "and then Pass");
    for (size_t i = 0; i < 3; ++i) CHECK(rl_lines_in(rig.w[i].got, pc_cls, open.at[i]).size() == 1, ("p" + std::to_string(i + 1) + " reads one line of p2's: his first answer stands").c_str());
    CHECK(rl_lines_in(rig.w[3].got, pc_cls, open.at[3]).empty(), "p4 reads none");
    // the stacks the group does not roll for, and the 60 s
    CHECK(gl_vote_in(rig, 3, Rules{}), "the party votes the game's own rules back (Common on Default, Round Robin)");
    const uint64_t c = rig.next_wolf(rig.copper_only);
    rig.kill(c, 0);
    const combat::Corpse* cc = rig.corpse(c);
    CHECK(cc && cc->loot.size() == 1 && cc->loot[0].roll == 0 && cc->loot[0].claim.holder == rig.w.guid_of(1), "a corpse of Common copper under the game's rules is p2's by the turn, and not rolled for");
    if (!cc) return;
    rig.open(1, c);
    const GcMarks common(rig.w);
    CHECK(rl_start(rig, 1, c, 0), "p2 clicks it");
    CHECK(rl_traffic(rig, 0, common) == 0 && rl_traffic(rig, 1, common) == 0 && rl_traffic(rig, 2, common) == 0, "a Common stack that is the turn's is not rolled for");
    CHECK(gl_vote_in(rig, 3, rl_rules(group_loot::kNeedOrGreed)), "the party votes Need or Greed again");
    const uint64_t d = rig.next_wolf(rig.copper_only);
    CHECK(d != 0, "a fourth Wolf is there");
    if (d == 0) return;
    rig.kill(d, 0);
    rig.open(0, d);
    rig.advance(61.0);
    const GcMarks late(rig.w);
    CHECK(rl_start(rig, 0, d, 0), "p1 clicks the copper of a corpse 61 s after its death");
    CHECK(rl_traffic(rig, 0, late) == 0 && rl_traffic(rig, 1, late) == 0 && rl_traffic(rig, 2, late) == 0 && rig.w.fx.world->aftermath()->rolls().size() == 1, "no roll starts after the 60 s: the stack is free (the one roll still open is the first corpse's)");
}

AOC_REGISTER_TEST(test_loot_roll_forged_calls);

// -------------------------------------------------------------------------------------------------------------------------------
//  everyone passes; a take of a stack that is rolled; Roll or Pass
// -------------------------------------------------------------------------------------------------------------------------------

static void test_loot_roll_everyone_passes() {
    std::printf("a roll by Roll or Pass: Need is not counted, everyone passing frees the stack, the open windows are sent again, and the clicker takes it himself\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 2, 3, 3, group_loot::kRollOrPass), "a party of three whose rules roll for every rarity by Roll or Pass");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "the Wolf leaves copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    CHECK(ca->loot[0].roll == 1 && ca->loot[1].roll == 1, "the copper and the oak are rolled for by Roll or Pass");
    rig.open(0, a);
    rig.open(1, a);
    const GcMarks before(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper");
    const auto req = rl_requests_in(rig.w[2].got, pc_cls, before.at[2]);
    CHECK(req.size() == 1 && req[0].method == 1, "the window says Roll or Pass (method 1: no Need button)");
    if (req.size() != 1) return;
    const repl::GuidValue guid0 = loot_guid(a, 0);
    const GcMarks open(rig.w);
    const std::array<uint32_t, 4> no_guid3{};
    CHECK(rl_answer(rig, 0, req[0].transaction, guid0, 0), "p1 sends Need all the same");
    CHECK(rl_lines_in(rig.w[0].got, pc_cls, open.at[0]).empty() && rig.w.fx.world->aftermath()->rolls().size() == 1, "it is not counted: no line, and he may still answer");
    CHECK(rl_answer(rig, 0, req[0].transaction, guid0, 2), "p1 passes");
    CHECK(rl_windows(rig, 0) == 1 && rl_windows(rig, 1) == 1 && rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a && rig.w.fx.world->aftermath()->rolls().size() == 1 && rig.corpse(a)->loot[0].rolling,
          "he passed, and the others have not: the roll runs on and the windows are as they were (the stack is listed for him all the same)");
    CHECK(rl_answer(rig, 1, req[0].transaction, guid0, 2) && rl_answer(rig, 2, req[0].transaction, guid0, 2), "p2 and p3 pass");
    rig.w.settle();
    for (size_t i = 0; i < 3; ++i) {
        const auto lines = rl_lines_in(rig.w[i].got, pc_cls, open.at[i]);
        CHECK(rl_text(lines) == "p1 2 0, p2 2 0, p3 2 0, - 2 0" && rl_items_are(lines, kGlCopper, guid0) && lines.size() == 4 && lines[3].player == no_guid3 && !lines[3].victory,
              ("p" + std::to_string(i + 1) + " reads three passes and then the line that everyone passed (the zero GUID, a Pass, no victory): " + rl_text(lines)).c_str());
    }
    const combat::Corpse* freed = rig.corpse(a);
    CHECK(freed && !freed->loot[0].taken && freed->loot[0].claim.free() && freed->loot[0].roll == 0 && !freed->loot[0].rolling && rig.w.fx.world->aftermath()->rolls().empty(),
          "the stack is still in the corpse, free for the group, and never rolled for again");
    CHECK(rl_windows(rig, 0) == 2 && rl_windows(rig, 1) == 2 && rl_windows(rig, 2) == 0 && rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a,
          "the open windows of p1 and p2 were sent again, once, and stay open (p3 has none)");
    const auto fresh = gl_windows_in(rig.w[0].got, pc_cls, 0);
    const std::array<uint32_t, 4> w0 = rig.w.guid_of(0);
    const repl::GuidValue p1_guid{w0[0], w0[1], w0[2], w0[3]};   // (a braced list with commas is no macro argument)
    CHECK(fresh.size() == 2 && fresh[1].data.storage.size() == 3 && fresh[1].data.storage[0].check_loot_permission && fresh[1].data.storage[0].loot_permission.size() == 1 &&
              fresh[1].data.storage[0].loot_permission[0] == p1_guid && !fresh[1].data.storage[1].check_loot_permission,
          "the new window shows the copper with the check on and his own GUID (a plain take, and the lock the click left is gone), and the oak still to be rolled for");
    const int64_t copper_before = gl_held(*rig.w[0].s, kGlCopper);
    CHECK(rig.take(0, a, {0}), "p1, who clicked, takes the copper");
    CHECK(gl_held(*rig.w[0].s, kGlCopper) == copper_before + rig.corpse(a)->loot[0].quantity && rig.corpse(a)->loot[0].taken, "it is in his bag");
    CHECK(gl_removed_slots_in(rig.w[1].got, pc_cls, open.at[1]) == std::vector<int32_t>({0}), "and p2's window lost it");
}

AOC_REGISTER_TEST(test_loot_roll_everyone_passes);

static void test_loot_roll_a_stack_being_rolled_cannot_be_taken() {
    std::printf("a take of a stack the group is rolling for is skipped, and the player reads that his group is still rolling; a stack still to be rolled cannot be taken either\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 2, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "the Wolf leaves copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    rig.open(0, a);
    rig.open(1, a);
    // a plain take of the oak, which nobody has clicked yet: a forged one, since the window asks for a roll
    const int64_t oak_before = gl_held(*rig.w[1].s, kGlOak);
    GcMarks marks(rig.w);
    CHECK(rig.take(1, a, {1}), "p2 sends a plain take of the oak, which the group has not begun to roll for");
    CHECK(gl_held(*rig.w[1].s, kGlOak) == oak_before && !rig.corpse(a)->loot[1].taken && gc_since(rig.w, 1, marks).empty(), "it takes nothing and says nothing");
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper: the roll opens");
    const int64_t copper_before = gl_held(*rig.w[1].s, kGlCopper);
    marks = GcMarks(rig.w);
    CHECK(rig.take(1, a, {0}), "p2 sends a plain take of the copper while it is rolled for");
    std::string why;
    CHECK(gl_held(*rig.w[1].s, kGlCopper) == copper_before && !rig.corpse(a)->loot[0].taken && gc_all_hear(rig.w, {1}, {0, 2}, marks, "124 Server: Your group is still rolling for that item.", &why),
          ("the event is skipped and he reads one line: " + why).c_str());
    CHECK(rig.take(1, a, {0, 1}), "a request of both stacks");
    CHECK(rig.corpse(a)->remaining() == 3 && gl_removed_slots_in(rig.w[0].got, pc_cls, 0).empty(), "neither is taken, and no window lost a stack");
    // the roll ends with everyone passing: the take works now
    const auto req = rl_requests_in(rig.w[0].got, pc_cls, 0);
    CHECK(req.size() == 1, "p1 was sent the roll window once");
    if (req.size() != 1) return;
    for (size_t i = 0; i < 3; ++i) rl_answer(rig, i, req[0].transaction, loot_guid(a, 0), 2);
    rig.w.settle();
    CHECK(rig.take(1, a, {0}) && rig.corpse(a)->loot[0].taken && gl_held(*rig.w[1].s, kGlCopper) == copper_before + rig.corpse(a)->loot[0].quantity, "after everyone passed, p2 takes it");
}

AOC_REGISTER_TEST(test_loot_roll_a_stack_being_rolled_cannot_be_taken);

// -------------------------------------------------------------------------------------------------------------------------------
//  a full bag, a relog, then the take
// -------------------------------------------------------------------------------------------------------------------------------

static void test_loot_roll_a_full_bag_and_a_relog() {
    std::printf("a winner whose bag has no room: the stack waits in the corpse for him alone, he reads where it is, the group's windows show it as his, and after a relog he takes it\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 2, 3, 3, group_loot::kNeedOrGreed, /*bagless=*/2), "a party of three; p3 wears no resource bag, so no copper has a home in his bags");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "the Wolf leaves copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    rig.open(0, a);
    rig.open(1, a);
    rl_numbers(rig, {10, 20, 30});
    const GcMarks before(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper");
    const auto req = rl_requests_in(rig.w[2].got, pc_cls, before.at[2]);
    CHECK(req.size() == 1, "p3 was sent the roll window once");
    if (req.size() != 1) return;
    const repl::GuidValue guid0 = loot_guid(a, 0);
    CHECK(rl_answer(rig, 0, req[0].transaction, guid0, 1) && rl_answer(rig, 1, req[0].transaction, guid0, 1) && rl_answer(rig, 2, req[0].transaction, guid0, 0), "p1 and p2 chose Greed, p3 Need");
    rig.w.settle();
    for (size_t i = 0; i < 3; ++i) CHECK(rl_text(rl_lines_in(rig.w[i].got, pc_cls, before.at[i])) == "p1 1 10, p2 1 20, p3 0 30, p3 0 30 won", ("p" + std::to_string(i + 1) + " reads that p3 won").c_str());
    const combat::Corpse* kept = rig.corpse(a);
    CHECK(kept && !kept->loot[0].taken && kept->loot[0].claim.holder == rig.w.guid_of(2) && kept->loot[0].claim.kept && kept->loot[0].roll == 0 && !kept->loot[0].rolling && rig.w.fx.world->aftermath()->rolls().empty(),
          "the copper stays in the corpse as p3's alone, for as long as the corpse lies");
    CHECK(gc_since(rig.w, 2, before) == "124 Server: Your bags are full. Your item is waiting in the corpse." && gc_since(rig.w, 0, before).empty() && gc_since(rig.w, 1, before).empty(), "p3 reads where it is, the others read nothing of it");
    const auto shown = gl_windows_in(rig.w[0].got, pc_cls, 0);
    CHECK(rl_windows(rig, 0) == 2 && rl_windows(rig, 1) == 2 && shown.size() == 2 && gl_perm(shown[1], 0, rig.w.guid_of(0), rig.w.guid_of(2)) == "second",
          "the open windows were sent again: the copper lists p3's GUID, with the check on");
    GcMarks marks(rig.w);
    CHECK(rig.take(0, a, {0}), "p1 takes the copper");
    std::string why;
    CHECK(!rig.corpse(a)->loot[0].taken && gc_all_hear(rig.w, {0}, {1, 2}, marks, "124 Server: That loot belongs to another member of your group.", &why), ("it is not his: " + why).c_str());
    rig.advance(100.0);   // (a kept stack stays the winner's after the 60 s)
    CHECK(rig.take(1, a, {0}) && !rig.corpse(a)->loot[0].taken, "p2 cannot take it 100 s on either");
    // p3 relogs with a resource bag: his new pawn has no right to the corpse, his claim does
    CHECK(rl_relog(rig, 2, 3, 2), "p3 relogs, and now wears a resource bag");
    if (!rig.w[3].s) return;
    rig.open(3, a);
    CHECK(rig.w[3].s->loot_opens() == 1 && rig.w[3].s->loot_actor() == a, "his new session opens the corpse: the stack that names his character is his");
    const int64_t copper_before = gl_held(*rig.w[3].s, kGlCopper);
    CHECK(rig.take(3, a, {0, 1}), "and takes the copper (and asks for the oak, which is not his)");
    CHECK(gl_held(*rig.w[3].s, kGlCopper) == copper_before + rig.corpse(a)->loot[0].quantity && rig.corpse(a)->loot[0].taken && !rig.corpse(a)->loot[1].taken, "the copper is in his bag and the oak is not taken: nothing else became open to him");
}

AOC_REGISTER_TEST(test_loot_roll_a_full_bag_and_a_relog);

// -------------------------------------------------------------------------------------------------------------------------------
//  in the middle: a disband, a logout, a relog, the corpse's time
// -------------------------------------------------------------------------------------------------------------------------------

static void test_loot_roll_a_disband_a_logout_and_a_relog_in_the_middle() {
    std::printf("a roll runs through a logout (a member who is gone cannot win), a disband and a relog (he is not asked again, his answer counts)\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 2, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "the Wolf leaves copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    rl_numbers(rig, {50, 60, 70});
    rig.open(0, a);
    const GcMarks before(rig.w);
    const int64_t copper_before = gl_held(*rig.w[2].s, kGlCopper);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper");
    const auto req = rl_requests_in(rig.w[1].got, pc_cls, before.at[1]);
    CHECK(req.size() == 1, "p2 was sent the roll window once");
    if (req.size() != 1) return;
    const repl::GuidValue guid0 = loot_guid(a, 0);
    CHECK(rl_answer(rig, 0, req[0].transaction, guid0, 0), "p1 chooses Need (50)");
    CHECK(rl_lines_in(rig.w[1].got, pc_cls, before.at[1]).size() == 1, "p2 reads it");
    const int64_t copper = ca->loot[0].quantity;
    // p1 leaves the world: his Need cannot win now
    rig.w[0].s->finish("p1 logs out");
    rig.w[0].s.reset();
    rig.w.settle();
    CHECK(rig.w.fx.world->aftermath()->rolls().size() == 1, "p1 logs out: the roll goes on with the two who are still here to answer");
    // the group is disbanded in the middle (p2 is the leader now)
    CHECK(party_disband(rig.w, 1), "p2 disbands the group");
    rig.w.settle();
    CHECK(rig.w.fx.world->aftermath()->rolls().size() == 1, "the roll does not care");
    // p2 relogs too: his old session's roll window is gone, the new session was not asked; his answer counts all the same
    CHECK(rl_relog(rig, 1, 4, 1), "p2 relogs");
    if (!rig.w[4].s) return;
    const size_t asked_again = rl_requests_in(rig.w[4].got, pc_cls, 0).size();
    CHECK(asked_again == 0, "the new session of p2 is not asked");
    CHECK(rl_answer(rig, 4, req[0].transaction, guid0, 1), "p2 answers Greed through the new session (60)");
    CHECK(rig.w.fx.world->aftermath()->rolls().size() == 1, "p3 has still to answer");
    CHECK(rl_answer(rig, 2, req[0].transaction, guid0, 1), "p3 answers Greed (70)");
    const auto lines = rl_lines_in(rig.w[2].got, pc_cls, before.at[2]);
    CHECK(rl_text(lines) == "p1 0 50, p2 1 60, p3 1 70, p3 1 70 won", ("p3 reads the three answers and that he won, with p1's Need gone from the world: " + rl_text(lines)).c_str());
    CHECK(rl_text(rl_lines_in(rig.w[4].got, pc_cls, 0)) == "p2 1 60, p3 1 70, p3 1 70 won", "the new session of p2 reads what came after he came back");
    CHECK(gl_held(*rig.w[2].s, kGlCopper) == copper_before + copper && gl_held(*rig.w[4].s, kGlCopper) == 0 && rig.corpse(a)->loot[0].taken && rig.w.fx.world->aftermath()->rolls().empty(),
          "the copper went to p3 (the Need of the player who was gone did not count) and the roll is closed");
}

AOC_REGISTER_TEST(test_loot_roll_a_disband_a_logout_and_a_relog_in_the_middle);

static void test_loot_roll_the_corpses_time_runs_out_in_the_middle() {
    std::printf("the corpse does not close while a roll is open, and stays 60 s after a roll that left a stack in it\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 1, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    CHECK(rig.corpse(a) && rig.corpse(a)->loot.size() == 3, "the Wolf leaves a corpse of three stacks");
    if (!rig.corpse(a) || rig.corpse(a)->loot.size() != 3) return;
    const double died = rig.corpse(a)->died_at;
    rig.open(0, a);
    rig.advance(57.0);   // (the roll's 60 s and 5 s end 2 s after the corpse's 120 s)
    const GcMarks before(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper 57 s after the death");
    CHECK(rl_requests_in(rig.w[1].got, pc_cls, before.at[1]).size() == 1, "p2 is asked");
    rig.advance(61.0);   // 118 s after the death
    CHECK(rig.corpse(a) != nullptr, "118 s on, the corpse is there");
    rig.advance(3.0);   // 121 s after the death: the corpse's own time is over, the roll is not
    CHECK(rig.corpse(a) != nullptr && rig.w.fx.world->aftermath()->rolls().size() == 1, "121 s on, the corpse is still there: a roll is open on it");
    CHECK(rig.w[0].s->loot_actor() == a && gl_listeners_removed_in(rig.w[0].got, pc_cls, 0) == 0, "and p1's open window is not closed with it: the corpse waits for the roll");
    rig.advance(0.8);   // 121.8 s: the last half second before the roll's last moment, which is the corpse's own time now
    CHECK(rig.corpse(a) != nullptr && rig.w.fx.world->aftermath()->rolls().size() == 1 && rig.w[0].s->loot_actor() == a && gl_listeners_removed_in(rig.w[0].got, pc_cls, 0) == 0,
          "121.8 s on, the roll is still open: p1's window is not closed in the last half second, since the corpse does not go while the roll runs");
    rig.advance(1.2);   // 123 s: the roll's last moment (57 + 65 = 122 s) has passed
    CHECK(rig.w.fx.world->aftermath()->rolls().empty(), "the roll ended at its time and 5 s, with nobody answering");
    const combat::Corpse* c = rig.corpse(a);
    CHECK(c != nullptr && !c->loot[0].taken && c->loot[0].claim.free() && c->loot[0].roll == 0, "everyone passed: the stack is still there and free");
    CHECK(rl_text(rl_lines_in(rig.w[1].got, pc_cls, before.at[1])) == "- 2 0", "p2 read that everyone passed");
    {
        const auto shown = gl_windows_in(rig.w[0].got, pc_cls, 0);
        const std::array<uint32_t, 4> w0 = rig.w.guid_of(0);
        const repl::GuidValue p1_own{w0[0], w0[1], w0[2], w0[3]};
        CHECK(shown.size() >= 2 && rig.w[0].s->loot_actor() == a && shown.back().data.storage[0].check_loot_permission && shown.back().data.storage[0].loot_permission.size() == 1 &&
                  shown.back().data.storage[0].loot_permission[0] == p1_own && rl_agree(rig, 0, a),
              "the time ran out: p1's open window was sent again, still open, with the stack free (the check on and his own GUID), and it lists what the server counts");
    }
    rig.advance(40.0);   // 163 s: 40 s after the roll
    CHECK(rig.corpse(a) != nullptr, "the corpse stays at least 60 s after a roll that left a stack in it");
    rig.advance(30.0);
    CHECK(rig.corpse(a) == nullptr, "and goes after that");
    (void)died;
}

AOC_REGISTER_TEST(test_loot_roll_the_corpses_time_runs_out_in_the_middle);

// -------------------------------------------------------------------------------------------------------------------------------
//  one sharer; Collect All; Greed All
// -------------------------------------------------------------------------------------------------------------------------------

static void test_loot_roll_one_member_who_shares_has_nobody_to_roll_against() {
    std::printf("one member who shares the corpse: the stacks are free, the window asks for no roll, and a click starts none\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 1, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    const world::WorldActor* actor = rig.w.fx.world->registry().find(a);
    CHECK(actor && rig.w[1].s->gm_teleport(rig.w[1].conn, actor->x + 40000.0, actor->y, kChatZ, rig.w.t, "the loot test").status == PlayerSession::GmMoveResult::Status::Moved &&
              rig.w[2].s->gm_teleport(rig.w[2].conn, actor->x - 40000.0, actor->y, kChatZ, rig.w.t, "the loot test").status == PlayerSession::GmMoveResult::Status::Moved,
          "p2 and p3 stand 400 m from the Wolf");
    rig.w.settle();
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3 && ca->share.members.size() == 1 && ca->loot[0].roll == 0 && ca->loot[1].roll == 0 && ca->loot[0].claim.free(), "only p1 shares it: nothing is rolled for, the stacks are free");
    if (!ca || ca->loot.size() != 3) return;
    rig.open(0, a);
    const auto win = gl_windows_in(rig.w[0].got, pc_cls, 0);
    CHECK(win.size() == 1 && win[0].data.storage[0].check_loot_permission && win[0].data.storage[1].check_loot_permission && win[0].allocation.default_method == 1 && win[0].allocation.by_rarity[0] == 0 && win[0].allocation.by_rarity[6] == 0,
          "his window is the one a corpse without rolls always had: the check on for every slot and the rules at the defaults");
    const GcMarks before(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "he clicks the copper as if the window had asked");
    CHECK(rl_traffic(rig, 0, before) == 0 && rig.w.fx.world->aftermath()->rolls().empty(), "no roll starts");
    const int64_t copper_before = gl_held(*rig.w[0].s, kGlCopper);
    CHECK(rig.take(0, a, {0, 1}) && gl_held(*rig.w[0].s, kGlCopper) == copper_before + rig.corpse(a)->loot[0].quantity && rig.corpse(a)->loot[0].taken && rig.corpse(a)->loot[1].taken, "he takes the copper and the oak at once");
}

AOC_REGISTER_TEST(test_loot_roll_one_member_who_shares_has_nobody_to_roll_against);

/// The eight materials of the Collect All tests: copper, oak, iron, gold, larch, ash, coal and basalt (a table that lists one item eight times gives one stack).  In a resource bag they take
/// 2x2, 1x3, 2x2, 2x2, 1x3, 1x3, 1x1 and 2x2 cells: 26 cells, and the Sanctus bag has 6 x 4 = 24, a new stack going to the first free rectangle by rows and never turned.  So what one member can win
/// and hold depends on WHICH stacks he wins, not only on how many: all eight never fit, and the fourth to sixth stack of some sets leave no 1x3 or 2x2 gap.
static std::vector<int64_t> rl_eight_kinds() {
    return {kGlCopper, kGlOak, 109162169652928ll, 109233986754172ll, 6064628912704782337ll, 6064628912716447747ll, 109162169652923ll, 109162169652926ll};
}

/// The numbers that make member `winners[slot]` (0 to 2) win the roll of each of the eight stacks when all three answer Greed on every row, p1's eight rows first, then p2's, then p3's: the winner
/// rolls 90 and the others 10 and 11 or 12, so the result is the same every time.
static std::vector<uint32_t> rl_numbers_for_eight(const std::array<size_t, 8>& winners) {
    std::vector<uint32_t> out;
    for (size_t member = 0; member < 3; ++member) {
        for (size_t slot = 0; slot < 8; ++slot) out.push_back(winners[slot] == member ? 90u : 10u + static_cast<uint32_t>(member));
    }
    return out;
}

/// What came of one Collect All and Greed All of the eight stacks by a party of three (Need or Greed), with scripted numbers.
struct RlEight {
    uint64_t                 npc = 0;
    int64_t                  total = 0;       // the quantity of all eight stacks
    int64_t                  held_before = 0; // what the three held of the eight materials before
    std::array<size_t, 8>    won_by{};        // the member (0 to 2) each closing line named, in the order the rolls ended
    std::array<std::string, 3> told;          // what each member read in the chat since the click
};

/// p1 clicks all eight stacks in one tick, every member answers Greed on every row in one tick, and the rolls end.  The windows, the eight rolls, the transactions, the 24 choices and the 8 winners are
/// checked here; where each stack went is for the caller.  False when the setup or one of those fails.
static bool rl_eight_run(GlRig& rig, const std::array<size_t, 8>& winners, RlEight& out) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const std::vector<int64_t> kinds = rl_eight_kinds();
    const int64_t eight = rig.tables.table_of(kinds);   // (before the world is made: it reads the tables then)
    const auto held_of_all = [&](const PlayerSession& who) {
        int64_t n = 0;
        for (const int64_t k : kinds) n += gl_held(who, k);
        return n;
    };
    CHECK(rl_party(rig, 1, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return false;
    out.npc = rig.next_wolf(eight);
    rig.kill(out.npc, 0);
    const combat::Corpse* ca = rig.corpse(out.npc);
    CHECK(ca && ca->loot.size() == 8, ("a corpse of eight stacks of eight materials (it holds " + std::to_string(ca ? ca->loot.size() : 0) + ")").c_str());
    if (!ca || ca->loot.size() != 8) return false;
    for (const combat::LootStack& s : ca->loot) out.total += s.quantity;
    for (size_t i = 0; i < 3; ++i) rig.open(i, out.npc);
    const GcMarks before(rig.w);
    for (size_t i = 0; i < 3; ++i) out.held_before += held_of_all(*rig.w[i].s);
    rl_numbers(rig, rl_numbers_for_eight(winners));   // (before the starts: a roll takes the numbers when it begins)
    for (size_t slot = 0; slot < 8; ++slot) rl_start(rig, 0, out.npc, slot, /*settle=*/false);
    rig.w.settle();
    std::vector<RlRequest> req[3];
    for (size_t i = 0; i < 3; ++i) req[i] = rl_requests_in(rig.w[i].got, pc_cls, before.at[i]);
    CHECK(req[0].size() == 8 && req[1].size() == 8 && req[2].size() == 8 && rig.w.fx.world->aftermath()->rolls().size() == 8, "Collect All: each of the three was sent eight windows, once for each stack, and eight rolls are open");
    if (req[0].size() != 8 || req[1].size() != 8 || req[2].size() != 8) return false;
    std::set<std::array<uint32_t, 4>> transactions;
    for (const RlRequest& r : req[0]) transactions.insert(r.transaction);
    CHECK(transactions.size() == 8, "eight different transactions");
    // Greed All: every member answers each row Greed in one tick (the row is found by the item's GUID)
    for (size_t who = 0; who < 3; ++who) {
        for (const RlRequest& r : req[who]) rl_answer(rig, who, r.transaction, r.item.guid, 1, /*settle=*/false);
    }
    rig.w.settle();
    CHECK(rig.w.fx.world->aftermath()->rolls().empty(), "all eight rolls ended");
    bool one_winner_each = true;
    for (size_t i = 0; i < 3; ++i) {
        const auto lines = rl_lines_in(rig.w[i].got, pc_cls, before.at[i]);
        size_t victories = 0, choices = 0, at = 0;
        std::set<std::array<uint32_t, 4>> won_items;
        for (const RlLine& l : lines) {
            if (l.victory) {
                ++victories;
                won_items.insert(std::array<uint32_t, 4>{l.item.guid.a, l.item.guid.b, l.item.guid.c, l.item.guid.d});
                if (i == 0 && at < 8 && l.name.size() == 2 && l.name[0] == 'p') out.won_by[at++] = static_cast<size_t>(l.name[1] - '1');
            } else {
                ++choices;
            }
        }
        one_winner_each = one_winner_each && victories == 8 && choices == 24 && won_items.size() == 8;
        out.told[i] = gc_since(rig.w, i, before);
    }
    CHECK(one_winner_each, "each client read 24 choices and 8 winners, one for each of the eight items");
    return one_winner_each;
}

/// Where the stack in `slot` of corpse `npc` is: "bag" (taken), "corpse, p<n>'s alone" (kept for the winner), "corpse, free" or "gone".
static std::string rl_where(GlRig& rig, uint64_t npc, size_t slot) {
    const combat::Corpse* c = rig.corpse(npc);
    if (!c || slot >= c->loot.size()) return "gone";
    const combat::LootStack& s = c->loot[slot];
    if (s.taken) return "bag";
    if (s.claim.free()) return s.rolling ? "corpse, being rolled" : "corpse, free";
    for (size_t i = 0; i < 3; ++i) {
        if (s.claim.holder == rig.w.guid_of(i)) return "corpse, p" + std::to_string(i + 1) + "'s alone" + (s.claim.kept ? "" : " (a turn)");
    }
    return "corpse, someone else's";
}

/// Player `who` destroys his stack of material `record` in the first resource bag, as the client does (the Remove event naming the bag, the slot and the instance): the way a player makes room.
static bool rl_destroy_material(GlRig& rig, size_t who, int64_t record) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerRequestStorageEvent");
    if (!rpc || !rig.w[who].s) return false;
    for (const svc::InventoryItem& it : rig.w[who].s->inventory().items()) {
        if (it.container != svc::ItemContainer::Resource0 || it.item_record_id != record) continue;
        const auto g = items::guid_of(it.instance_guid);
        if (!g) return false;
        repl::ItemStorageEvent ev;
        ev.type = static_cast<uint8_t>(repl::StorageEventType::Remove);
        ev.item.has_item = true;
        ev.item.record_id = static_cast<uint64_t>(record);
        ev.item.quantity = static_cast<uint32_t>(it.quantity);
        ev.item.quality = static_cast<uint32_t>(it.quality);
        ev.item.guid = *g;
        ev.item.creation_time = items::ticks_of_ms(it.created_at_ms);
        repl::StorageEventContainer target;
        target.object = rig.w[who].s->bootstrap().setup().guids.resource_storage[0];
        target.slots.push_back({it.slot, it.quantity, *g});
        ev.targets.push_back(target);
        ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
        const auto params = repl::storage_event_params(*rpc, ev);
        if (!params) return false;
        rig.w.client_sends(rig.w[who], {rig.w[who].client.actor(rig.w[who].s->channel_of(bs::Role::PlayerController), gl_bunch(pc_cls, "ServerRequestStorageEvent", *params), true)});
        rig.w.settle();
        return true;
    }
    return false;
}

/// The quantity still in the corpse `npc`.
static int64_t rl_left_in(GlRig& rig, uint64_t npc) {
    const combat::Corpse* c = rig.corpse(npc);
    int64_t n = 0;
    if (c) {
        for (const combat::LootStack& s : c->loot) n += s.taken ? 0 : s.quantity;
    }
    return n;
}

static const char* const kRlBagsFull = "124 Server: Your bags are full. Your item is waiting in the corpse.";

static void test_loot_roll_collect_all_and_greed_all() {
    std::printf("Collect All starts eight rolls in one tick and Greed All answers eight rows in one tick: every member is asked once for each, each roll has one winner (scripted: p1 wins three, p2 three, p3 two), and all eight arrive in a bag\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    const std::array<size_t, 8> winners = {0, 1, 2, 0, 1, 2, 0, 1};   // copper, gold, coal to p1; oak, larch, basalt to p2; iron, ash to p3: 9, 10 and 7 cells of the 24 each bag has
    RlEight e;
    if (!rl_eight_run(rig, winners, e)) return;
    CHECK(e.won_by == winners, "the closing lines name the winners the numbers decided");
    const std::vector<int64_t> kinds = rl_eight_kinds();
    const std::array<std::vector<size_t>, 3> wins = {std::vector<size_t>{0, 3, 6}, std::vector<size_t>{1, 4, 7}, std::vector<size_t>{2, 5}};
    for (size_t member = 0; member < 3; ++member) {
        bool exactly_his = true;
        for (size_t slot = 0; slot < 8; ++slot) {
            const bool his = std::find(wins[member].begin(), wins[member].end(), slot) != wins[member].end();
            exactly_his = exactly_his && gl_held(*rig.w[member].s, kinds[slot]) == (his ? 1 : 0);
        }
        CHECK(exactly_his && e.told[member].empty(), ("p" + std::to_string(member + 1) + " holds the stacks he won and no other, and was told nothing").c_str());
    }
    int64_t held_after = 0;
    for (size_t member = 0; member < 3; ++member) {
        for (const int64_t k : kinds) held_after += gl_held(*rig.w[member].s, k);
    }
    CHECK(held_after == e.held_before + e.total && rl_left_in(rig, e.npc) == 0, ("the eight stacks went into the bags once, and into nobody's twice (" + std::to_string(held_after - e.held_before) + " of " + std::to_string(e.total) + ")").c_str());
}

AOC_REGISTER_TEST(test_loot_roll_collect_all_and_greed_all);

static void test_loot_roll_one_member_wins_more_than_his_bag_holds() {
    std::printf("one member wins all eight stacks (26 cells for a 24-cell bag): what does not fit stays in the corpse as his alone, he is told, he takes it after making room, and bags and corpse always add up to eight\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    RlEight e;
    const std::array<size_t, 8> all_p1 = {0, 0, 0, 0, 0, 0, 0, 0};
    if (!rl_eight_run(rig, all_p1, e)) return;
    CHECK(e.won_by == all_p1, "p1 won every roll");
    // the stacks are given in the order the rolls end, each to the first free rectangle of the 6 x 4 bag (never turned): copper 2x2, oak 1x3, iron 2x2, gold 2x2 and larch 1x3 fill the top and left, then the ash
    // (1x3) finds no gap, the coal (1x1) does, and the basalt (2x2) finds none
    const char* const expected[8] = {"bag", "bag", "bag", "bag", "bag", "corpse, p1's alone", "bag", "corpse, p1's alone"};
    bool where_ok = true;
    for (size_t slot = 0; slot < 8; ++slot) where_ok = where_ok && rl_where(rig, e.npc, slot) == expected[slot];
    CHECK(where_ok, "six stacks are in his bag, and the ash and the basalt wait in the corpse as p1's alone");
    const std::vector<int64_t> kinds = rl_eight_kinds();
    int64_t in_bags = 0;
    for (const int64_t k : kinds) in_bags += gl_held(*rig.w[0].s, k);
    CHECK(in_bags == 6 && rl_left_in(rig, e.npc) == 2 && in_bags + rl_left_in(rig, e.npc) == e.total && gl_held(*rig.w[1].s, kinds[0]) == 0 && gl_held(*rig.w[2].s, kinds[0]) == 0,
          "bags and corpse add up to eight: six in his, two in the corpse, and nothing in anyone else's");
    const std::string twice = std::string(kRlBagsFull) + "; " + kRlBagsFull;
    CHECK(e.told[0] == twice && e.told[1].empty() && e.told[2].empty(), "p1 was told twice that his bags are full and the item waits in the corpse, the others nothing");
    CHECK(rig.w.fx.world->aftermath()->rolls().empty() && rig.w[0].s->loot_actor() == e.npc, "no roll is left open, and his window of the corpse is still open with what is his");
    // taking it with no room changes nothing
    rig.take(0, e.npc, {5, 7});
    CHECK(rl_left_in(rig, e.npc) == 2 && gl_held(*rig.w[0].s, kinds[5]) == 0 && gl_held(*rig.w[0].s, kinds[7]) == 0, "he asks for the two with no room: they stay in the corpse, and nothing is lost");
    // making room: the oak (1x3) and the iron (2x2) go, which leaves a gap for each
    CHECK(rl_destroy_material(rig, 0, kinds[1]) && rl_destroy_material(rig, 0, kinds[2]) && gl_held(*rig.w[0].s, kinds[1]) == 0 && gl_held(*rig.w[0].s, kinds[2]) == 0, "he destroys the oak and the iron to make room");
    rig.take(0, e.npc, {5, 7});
    CHECK(gl_held(*rig.w[0].s, kinds[5]) == 1 && gl_held(*rig.w[0].s, kinds[7]) == 1 && rl_left_in(rig, e.npc) == 0, "now the ash and the basalt go into his bag, and the corpse holds nothing");
}

AOC_REGISTER_TEST(test_loot_roll_one_member_wins_more_than_his_bag_holds);

static void test_loot_roll_a_set_that_is_under_24_cells_can_still_not_fit() {
    std::printf("the bag's limit is the shape, not the count of cells: six stacks of 21 cells leave the sixth in the corpse as the winner's, and the other two winners get theirs\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    RlEight e;
    const std::array<size_t, 8> six_to_p1 = {0, 0, 0, 0, 0, 0, 1, 2};
    if (!rl_eight_run(rig, six_to_p1, e)) return;
    const std::vector<int64_t> kinds = rl_eight_kinds();
    CHECK(rl_where(rig, e.npc, 4) == "bag" && rl_where(rig, e.npc, 5) == "corpse, p1's alone" && rl_where(rig, e.npc, 6) == "bag" && rl_where(rig, e.npc, 7) == "bag",
          "p1 won copper, oak, iron, gold, larch and ash (21 cells): the ash finds no 1x3 gap and waits in the corpse as his; p2's coal and p3's basalt are in their bags");
    CHECK(e.told[0] == kRlBagsFull && e.told[1].empty() && e.told[2].empty() && gl_held(*rig.w[1].s, kinds[6]) == 1 && gl_held(*rig.w[2].s, kinds[7]) == 1 && rl_left_in(rig, e.npc) == 1,
          "p1 was told once, the others nothing, and bags and corpse add up to eight");
}

AOC_REGISTER_TEST(test_loot_roll_a_set_that_is_under_24_cells_can_still_not_fit);

// -------------------------------------------------------------------------------------------------------------------------------
//  the follow-ups of the group loot review
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_a_relog_does_not_cost_a_claim() {
    std::printf("a master looter and a turn holder who relog while the corpse lies still open it and take what names them, and nothing else\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(3), "a world with ground and three Wolves");
    if (rig.wolves.size() != 3) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls) && rig.w[2].s, "a party of three");
    if (!rig.w[2].s) return;
    CHECK(gl_vote_in(rig, 3, gloot_master_rules()) && gloot_set_master(rig.w, 0, "p2"), "the party votes every rarity onto Master Looter, and names p2 the master looter");
    rig.w.settle();
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "the Wolf leaves copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    CHECK(ca->loot[0].claim.holder == rig.w.guid_of(1) && ca->loot[0].claim.kept && ca->loot[2].claim.holder == rig.w.guid_of(0), "the copper and the oak are p2's, kept; the Glint is p1's, by the turn");
    // the master looter relogs
    CHECK(rl_relog(rig, 1, 3, 1), "p2 relogs: a new pawn, and he left the group");
    if (!rig.w[3].s) return;
    rig.open(2, a);
    rig.take(2, a, {0, 1});
    CHECK(rig.corpse(a)->remaining() == 3, "p3 cannot take the master looter's stacks: he is in the world again");
    rig.open(3, a);
    CHECK(rig.w[3].s->loot_opens() == 1, "the master looter's new session opens the corpse: a stack names his character");
    const int64_t before = gl_held(*rig.w[3].s, kGlCopper);
    rig.take(3, a, {0, 1, 2});
    CHECK(gl_held(*rig.w[3].s, kGlCopper) > before && rig.corpse(a)->loot[0].taken && rig.corpse(a)->loot[1].taken && !rig.corpse(a)->loot[2].taken, "he takes the copper and the oak, and not the Glint, which is p1's");
}

AOC_REGISTER_TEST(test_group_loot_a_relog_does_not_cost_a_claim);

static void test_group_loot_a_turn_holder_who_relogs_takes_what_names_him() {
    std::printf("a turn holder who relogs while the corpse lies takes the stack that names him, and not the free ones\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(2), "a world with ground and two Wolves");
    if (rig.wolves.size() != 2) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls) && gl_vote_in(rig, 3, gloot_ffa()), "a party of three that votes Free for All");
    if (!rig.w[2].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "the Wolf leaves copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    CHECK(ca->loot[0].claim.free() && ca->loot[1].claim.free() && ca->loot[2].claim.holder == rig.w.guid_of(0), "the copper and the oak are free, the Glint is p1's");
    CHECK(rl_relog(rig, 0, 3, 0), "p1, the turn holder, relogs");
    if (!rig.w[3].s) return;
    rig.open(3, a);
    CHECK(rig.w[3].s->loot_opens() == 1, "his new session opens the corpse");
    const int64_t copper = gl_held(*rig.w[3].s, kGlCopper);
    rig.take(3, a, {0, 1, 2});
    CHECK(rig.corpse(a)->loot[2].taken && rig.w[3].s->loot_taken() == 1, "he takes the Glint, which names him");
    CHECK(!rig.corpse(a)->loot[0].taken && !rig.corpse(a)->loot[1].taken && gl_held(*rig.w[3].s, kGlCopper) == copper, "and not the copper and the oak, which are free for the group he is no longer in");
    rig.open(1, a);
    rig.take(1, a, {0, 1});
    CHECK(rig.corpse(a)->loot[0].taken && rig.corpse(a)->loot[1].taken, "p2, who is in the group, takes them");
    // a corpse that names him nowhere is not his to open
    const uint64_t b = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(b, 1);
    const size_t opens = rig.w[3].s->loot_opens();
    rig.open(3, b);
    CHECK(rig.w[3].s->loot_opens() == opens, "another corpse, whose stacks name nobody of his: the window does not open");
}

AOC_REGISTER_TEST(test_group_loot_a_turn_holder_who_relogs_takes_what_names_him);

static void test_group_loot_a_fighter_far_away_still_shares() {
    std::printf("a member who hit the creature and stands more than 300 m away at its death still shares the corpse\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 4) && gl_group(rig.w, 3, false, pc_cls) && rig.w[3].s, "p1, p2 and p3 are in a party, p4 is alone");
    if (!rig.w[3].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    const world::WorldActor* actor = rig.w.fx.world->registry().find(a);
    CHECK(actor && rig.w[2].s->gm_teleport(rig.w[2].conn, actor->x + 40000.0, actor->y, kChatZ, rig.w.t, "the loot test").status == PlayerSession::GmMoveResult::Status::Moved &&
              rig.w[1].s->gm_teleport(rig.w[1].conn, actor->x - 40000.0, actor->y, kChatZ, rig.w.t, "the loot test").status == PlayerSession::GmMoveResult::Status::Moved,
          "p3 and p2 stand 400 m from the Wolf");
    rig.w.settle();
    rig.hit(a, 2, 5.0);   // p3 hit it from afar
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->rights == std::set<uint64_t>({rig.pawn(0), rig.pawn(2)}), "p1 and p3, who both fought it, may open the corpse; p2, who stood 400 m away and did nothing, may not");
}

AOC_REGISTER_TEST(test_group_loot_a_fighter_far_away_still_shares);

static void test_group_loot_an_ending_session_and_a_full_queue_do_not_stop_the_others() {
    std::printf("a take that leaves a corpse: a member whose session is ending and a member whose reply queue is full do not stop the others from losing the stacks and the window\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 4) && gl_group(rig.w, 4, false, pc_cls) && gl_vote_in(rig, 4, gloot_ffa()), "a party of four that votes Free for All");
    if (!rig.w[3].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "the Wolf leaves copper, oak and a Glint certificate");
    if (!ca || ca->loot.size() != 3) return;
    rig.open(0, a);
    rig.open(1, a);
    rig.open(2, a);
    rig.open(3, a);
    CHECK(rig.w[0].s->loot_watchers_of(a) == 4, "four windows are open on the corpse");
    rig.w[1].s->finish("p2's session ends");   // (it stays in the corpse's list of windows until it is destroyed)
    const size_t p4 = rig.w[3].got.size(), p2 = rig.w[1].got.size(), p3 = rig.w[2].got.size();
    // (the Glint, which is p1's alone, goes first: a window closes when nothing left in it is the player's, and the copper and the oak are everybody's)
    for (const size_t slot : {size_t{2}, size_t{0}, size_t{1}}) {
        // p3's reply queue is full when the stack is taken: steps pile up behind a connection window that is full, so callouts are raised until the queue stops taking more
        for (int i = 0; i < 1500 && rig.w[2].s->replies_pending() + 2 <= PlayerSession::kMaxPendingReplies; ++i) rig.w[2].s->economy_callout_for_test(rig.w[2].conn, "GatheringInterruption_Movement", rig.w.t);
        const size_t waiting = rig.w[2].s->replies_pending();
        CHECK(waiting + 2 > PlayerSession::kMaxPendingReplies, ("p3's reply queue is full (" + std::to_string(waiting) + " steps wait)").c_str());
        CHECK(rig.take(0, a, {slot}), ("p1 takes stack " + std::to_string(slot)).c_str());
    }
    CHECK(rig.corpse(a) && rig.corpse(a)->remaining() == 0, "the corpse is empty");
    CHECK(gl_removed_slots_in(rig.w[3].got, pc_cls, p4) == std::vector<int32_t>({2, 0, 1}) && gl_listeners_removed_in(rig.w[3].got, pc_cls, p4) == 1 && rig.w[3].s->loot_actor() == 0,
          "p4 lost the three stacks one by one and his window closed, though p2's session was ending and p3's queue was full");
    CHECK(gl_removed_slots_in(rig.w[1].got, pc_cls, p2).empty() && gl_listeners_removed_in(rig.w[1].got, pc_cls, p2) == 0, "the session that ends was sent nothing");
    CHECK(gl_listeners_removed_in(rig.w[2].got, pc_cls, p3) == 0 && rig.w[2].s->loot_actor() == a,
          "p3's full queue dropped the removal and the closing of his window, and the server still holds the window his client still shows: a take of it finds every stack gone");
    rig.w.settle();
    CHECK(rig.w[2].s->replies_pending() + 4 <= PlayerSession::kMaxPendingReplies, "(his queue has drained by now)");
    const size_t refused = rig.w[2].s->loot_refused();
    CHECK(rig.take(2, a, {0}) && rig.w[2].s->loot_taken() == 0 && rig.w[2].s->loot_refused() == refused + 1, "and nothing breaks when he presses on a stack of it: the request is refused, he takes nothing");
}

AOC_REGISTER_TEST(test_group_loot_an_ending_session_and_a_full_queue_do_not_stop_the_others);

static void test_group_loot_a_holder_who_leaves_does_not_stop_the_turn() {
    std::printf("a member who held the last corpse leaves the group: the next corpse is the next member's\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(2), "a world with ground and two Wolves");
    if (rig.wolves.size() != 2) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls) && rig.w[2].s, "a party of three");
    if (!rig.w[2].s) return;
    const uint64_t first = rig.next_wolf(rig.copper_only);
    rig.kill(first, 0);
    const combat::Corpse* c1 = rig.corpse(first);
    CHECK(c1 && c1->loot.size() == 1 && c1->loot[0].claim.holder == rig.w.guid_of(0), "the first corpse is p1's, the leader's");
    CHECK(party_leave(rig.w, 0), "p1, who held it, leaves the group");
    rig.w.settle();
    gl_run(rig.w, 8000);
    const uint64_t second = rig.next_wolf(rig.copper_only);
    rig.kill(second, 1);
    const combat::Corpse* c2 = rig.corpse(second);
    CHECK(c2 && c2->loot.size() == 1 && c2->loot[0].claim.holder == rig.w.guid_of(1), "the second corpse is p2's: the member after the holder, and the turn went on");
}

AOC_REGISTER_TEST(test_group_loot_a_holder_who_leaves_does_not_stop_the_turn);

// -------------------------------------------------------------------------------------------------------------------------------
//  what an open window lists: a roll changes it for somebody
// -------------------------------------------------------------------------------------------------------------------------------

/// What a client that follows the game's rules for a loot window shows after the chains from `from` on: a payload opens the window with the stacks it lists for him (the check off, or his GUID in
/// the stack's list), a removal takes a stack out, a window that lists none closes itself, and a close drops it.  `reopened` counts the payloads that reached a window this client had closed, and
/// `empty_payloads` the payloads that list nothing for him (a window the game would not open).
struct RlClient {
    bool              open = false, closed_once = false;
    std::set<int32_t> lists;
    size_t            reopened = 0, empty_payloads = 0;
};

static RlClient rl_client_of(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, const std::array<uint32_t, 4>& me, size_t from) {
    RlClient c;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call_window = party_single_rpc(got[i], pc_cls, "ClientReceiveLootStoragePayload");
        if (call_window) {
            const auto win = repl::parse_loot_payload(*call_window);
            if (!win) continue;
            if (c.closed_once && !c.open) ++c.reopened;
            c.lists.clear();
            for (size_t slot = 0; slot < win->data.storage.size(); ++slot) {
                const repl::StorageSlot& entry = win->data.storage[slot];
                if (!entry.item.has_item) continue;
                bool names_him = false;
                for (const repl::GuidValue& g : entry.loot_permission) names_him = names_him || (g.a == me[0] && g.b == me[1] && g.c == me[2] && g.d == me[3]);
                if (!entry.check_loot_permission || names_him) c.lists.insert(static_cast<int32_t>(slot));
            }
            if (c.lists.empty()) ++c.empty_payloads;
            c.open = !c.lists.empty();
            continue;
        }
        if (party_single_rpc(got[i], pc_cls, "ClientRemoveListenerFromStorage")) {
            c.open = false;
            c.closed_once = true;
            c.lists.clear();
            continue;
        }
        const auto call_event = party_single_rpc(got[i], pc_cls, "ClientReceiveStorageEvent");
        if (!call_event) continue;
        const auto ev = repl::parse_storage_event(*call_event);
        if (!ev || ev->type != static_cast<uint8_t>(repl::StorageEventType::Remove) || ev->targets.size() != 1 || ev->targets[0].slots.empty()) continue;
        c.lists.erase(ev->targets[0].slots[0].slot);
        if (c.open && c.lists.empty()) {   // (the game closes a window that lists none)
            c.open = false;
            c.closed_once = true;
        }
    }
    return c;
}

/// True when what the client of player `who` shows of corpse `npc` (read from the chains from `from` on) is what his session holds: the window is open on both sides or on neither, it lists as many stacks as
/// the server counts for him, and nothing was sent to a window the client had closed.
static bool rl_consistent(GlRig& rig, size_t who, uint64_t npc, size_t from) {
    const combat::Corpse* c = rig.corpse(npc);
    if (!rig.w[who].s) return false;
    const RlClient client = rl_client_of(rig.w[who].got, class_named("AoCPlayerControllerBP_C"), rig.w.guid_of(who), from);
    if (client.reopened != 0 || client.empty_payloads != 0 || client.open != (rig.w[who].s->loot_actor() == npc)) return false;
    return !client.open || (c && client.lists.size() == rig.w[who].s->loot_slots_listed(*c));
}

/// Plays one roll of the stack in slot 0 of corpse `npc` (p1 clicks, then p1, p2 and p3 answer `types`: 0 Need, 1 Greed, 2 Pass; the numbers rolled are `numbers`): every window must be open first.
static bool rl_play(GlRig& rig, uint64_t npc, const std::vector<uint32_t>& numbers, const std::array<uint64_t, 3>& types) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const GcMarks before(rig.w);
    rl_numbers(rig, numbers);
    if (!rl_start(rig, 0, npc, 0)) return false;
    const auto req = rl_requests_in(rig.w[0].got, pc_cls, before.at[0]);
    if (req.size() != 1) return false;
    bool ok = true;
    for (size_t i = 0; i < 3; ++i) ok = rl_answer(rig, i, req[0].transaction, loot_guid(npc, 0), types[i], /*settle=*/false) && ok;
    rig.w.settle();
    return ok;
}

static void test_loot_roll_windows_follow_a_won_roll_and_everyone_passing() {
    std::printf("an open window and a roll: the window stays while something in it is the player's, is sent again when a stack changes hands, and closes (never reopens) when nothing in it is his\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    const int64_t pair = rig.tables.table_of({kGlCopper, kGlGlintT1});   // a stack the group rolls for, and a Glint certificate, which goes with the turn
    CHECK(rl_party(rig, 3, 3, 3, group_loot::kNeedOrGreed), "a party of three whose rules roll for every rarity by Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const auto windows_stay = [&](uint64_t npc, const std::array<bool, 3>& open) {
        bool ok = true;
        for (size_t i = 0; i < 3; ++i) ok = ok && rl_windows(rig, i) == 1 && (rig.w[i].s->loot_actor() == (open[i] ? npc : 0));
        return ok;
    };
    // corpse a (the Glint is p1's): a roll that p3 wins
    const uint64_t a = rig.next_wolf(pair);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 2 && ca->loot[0].roll == 2 && ca->loot[1].claim.holder == rig.w.guid_of(0), "a Wolf dies: one stack the group rolls for and a Glint certificate, p1's by the turn");
    if (!ca || ca->loot.size() != 2) return;
    const GcMarks open_a(rig.w);
    for (size_t i = 0; i < 3; ++i) rig.open(i, a);
    CHECK(windows_stay(a, {true, true, true}), "all three open the corpse: the rolled stack is listed for each of them");
    CHECK(rig.w[0].s->loot_slots_listed(*ca) == 2 && rig.w[1].s->loot_slots_listed(*ca) == 1 && rig.w[2].s->loot_slots_listed(*ca) == 1 && rl_agree(rig, 0, a) && rl_agree(rig, 1, a) && rl_agree(rig, 2, a),
          "p1's window lists the rolled stack and his Glint, p2's and p3's the rolled stack alone, and the payloads list what the server counts");
    const int64_t copper_a = gl_held(*rig.w[2].s, kGlCopper);
    const GcMarks marks_a(rig.w);
    CHECK(rl_play(rig, a, {10, 20, 90}, {1, 1, 1}), "p1 clicks; p1, p2 and p3 choose Greed (10, 20, 90)");
    CHECK(gl_held(*rig.w[2].s, kGlCopper) > copper_a && rig.corpse(a) && rig.corpse(a)->loot[0].taken && !rig.corpse(a)->loot[1].taken, "p3 won: the copper is in his bag, the Glint is still in the corpse");
    CHECK(gl_removed_slots_in(rig.w[2].got, pc_cls, marks_a.at[2]) == std::vector<int32_t>({0}) && gl_listeners_removed_in(rig.w[2].got, pc_cls, marks_a.at[2]) == 1 && rig.w[2].s->loot_actor() == 0,
          "roll won by him: his window lost the stack and closed, since nothing left in it is his");
    CHECK(gl_removed_slots_in(rig.w[1].got, pc_cls, marks_a.at[1]) == std::vector<int32_t>({0}) && gl_listeners_removed_in(rig.w[1].got, pc_cls, marks_a.at[1]) == 1 && rig.w[1].s->loot_actor() == 0,
          "roll won by another: p2's window lost the stack and closed too, the Glint is not his");
    CHECK(gl_removed_slots_in(rig.w[0].got, pc_cls, marks_a.at[0]) == std::vector<int32_t>({0}) && gl_listeners_removed_in(rig.w[0].got, pc_cls, marks_a.at[0]) == 0 && rig.w[0].s->loot_actor() == a &&
              rl_windows(rig, 0) == 1 && rl_windows(rig, 1) == 1 && rl_windows(rig, 2) == 1,
          "p1's window lost the stack and stays open, the Glint is his, and no payload was sent again to anybody");
    CHECK(rl_consistent(rig, 0, a, open_a.at[0]) && rl_consistent(rig, 1, a, open_a.at[1]) && rl_consistent(rig, 2, a, open_a.at[2]) && rl_client_of(rig.w[0].got, pc_cls, rig.w.guid_of(0), open_a.at[0]).lists.size() == 1,
          "and every client shows what its session holds (p1's lists the Glint, p2's and p3's are closed)");
    // corpse b (the Glint is p2's): p2 wins and keeps his window, the others' close
    const uint64_t b = rig.next_wolf(pair);
    rig.kill(b, 0);
    CHECK(rig.corpse(b) && rig.corpse(b)->loot.size() == 2 && rig.corpse(b)->loot[1].claim.holder == rig.w.guid_of(1), "the next Wolf's Glint is p2's, the next member's turn");
    const GcMarks open_b(rig.w);
    for (size_t i = 0; i < 3; ++i) rig.open(i, b);
    const GcMarks marks_b(rig.w);
    CHECK(rl_play(rig, b, {30, 80, 20}, {1, 1, 1}), "p1 clicks; p1, p2 and p3 choose Greed (30, 80, 20)");
    CHECK(rig.corpse(b) && rig.corpse(b)->loot[0].taken && rig.w[1].s->loot_actor() == b && gl_listeners_removed_in(rig.w[1].got, pc_cls, marks_b.at[1]) == 0 && gl_removed_slots_in(rig.w[1].got, pc_cls, marks_b.at[1]) == std::vector<int32_t>({0}),
          "roll won by him, with a stack of his left: p2's window lost the stack and stays open");
    CHECK(rig.w[0].s->loot_actor() == 0 && rig.w[2].s->loot_actor() == 0 && gl_listeners_removed_in(rig.w[0].got, pc_cls, marks_b.at[0]) == 1 && gl_listeners_removed_in(rig.w[2].got, pc_cls, marks_b.at[2]) == 1,
          "p1's and p3's windows closed: the Glint is p2's");
    CHECK(rl_windows(rig, 0) == 2 && rl_windows(rig, 1) == 2 && rl_windows(rig, 2) == 2, "(three windows were opened for the first corpse and three for this one: no payload was sent again)");
    CHECK(rl_consistent(rig, 0, b, open_b.at[0]) && rl_consistent(rig, 1, b, open_b.at[1]) && rl_consistent(rig, 2, b, open_b.at[2]) && rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), open_b.at[1]).lists.size() == 1,
          "and every client shows what its session holds (p2's lists the Glint, p1's and p3's are closed)");
    // corpse c (the Glint is p3's): everyone passes, the stack is free for all and every window is sent again
    const uint64_t c = rig.next_wolf(pair);
    rig.kill(c, 0);
    CHECK(rig.corpse(c) && rig.corpse(c)->loot.size() == 2 && rig.corpse(c)->loot[1].claim.holder == rig.w.guid_of(2), "the third Wolf's Glint is p3's");
    const GcMarks open_c(rig.w);
    for (size_t i = 0; i < 3; ++i) rig.open(i, c);
    const size_t opened[3] = {rl_windows(rig, 0), rl_windows(rig, 1), rl_windows(rig, 2)};
    CHECK(rl_play(rig, c, {1, 1, 1}, {2, 2, 2}), "p1 clicks; everyone passes");
    CHECK(rl_windows(rig, 0) == opened[0] + 1 && rl_windows(rig, 1) == opened[1] + 1 && rl_windows(rig, 2) == opened[2] + 1 && rig.w[0].s->loot_actor() == c && rig.w[1].s->loot_actor() == c &&
              rig.w[2].s->loot_actor() == c,
          "everyone passed: the stack is free for the group, so something in every window is his: all three windows stay open and are sent again once");
    CHECK(rl_agree(rig, 0, c) && rl_agree(rig, 1, c) && rl_agree(rig, 2, c) && rig.w[0].s->loot_slots_listed(*rig.corpse(c)) == 1 && rig.w[2].s->loot_slots_listed(*rig.corpse(c)) == 2,
          "and each lists what the server counts (the free copper for all, the Glint for p3 alone)");
    CHECK(rl_consistent(rig, 0, c, open_c.at[0]) && rl_consistent(rig, 1, c, open_c.at[1]) && rl_consistent(rig, 2, c, open_c.at[2]), "and every client shows what its session holds");
}

AOC_REGISTER_TEST(test_loot_roll_windows_follow_a_won_roll_and_everyone_passing);

static void test_loot_roll_a_stack_kept_for_a_winner_closes_the_other_windows() {
    std::printf("a winner whose bag is full keeps the stack: his window is sent again, the window of a member with nothing else of his closes and stays closed until he presses F\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    const int64_t pair = rig.tables.table_of({kGlCopper, kGlGlintT1});
    CHECK(rl_party(rig, 1, 3, 3, group_loot::kNeedOrGreed, /*bagless=*/2), "a party of three; p3 wears no resource bag");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(pair);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 2 && ca->loot[1].claim.holder == rig.w.guid_of(0), "a Wolf dies: the rolled copper and p1's Glint");
    if (!ca || ca->loot.size() != 2) return;
    for (size_t i = 0; i < 3; ++i) rig.open(i, a);
    const GcMarks before(rig.w);
    CHECK(rl_play(rig, a, {10, 20, 30}, {1, 1, 0}), "p1 clicks; p1 and p2 choose Greed, p3 Need: p3 wins");
    CHECK(gc_since(rig.w, 2, before) == "124 Server: Your bags are full. Your item is waiting in the corpse." && gc_since(rig.w, 0, before).empty() && gc_since(rig.w, 1, before).empty(), "p3 reads that his item waits in the corpse");
    CHECK(rig.corpse(a) && !rig.corpse(a)->loot[0].taken && rig.corpse(a)->loot[0].claim.holder == rig.w.guid_of(2) && rig.corpse(a)->loot[0].claim.kept, "the copper stays in the corpse as p3's");
    CHECK(rl_windows(rig, 0) == 2 && rl_windows(rig, 2) == 2 && rig.w[0].s->loot_actor() == a && rig.w[2].s->loot_actor() == a && rl_agree(rig, 0, a) && rl_agree(rig, 2, a),
          "winner's bag full: p1's window (his Glint) and p3's (his kept copper) were sent again and stay open, each listing what the server counts");
    CHECK(rig.w[1].s->loot_actor() == 0 && rl_windows(rig, 1) == 1 && rig.w[1].s->loot_windows_closed() == 1 && gl_listeners_removed_in(rig.w[1].got, pc_cls, before.at[1]) == 1,
          "p2's window closed: nothing left in it is his (the copper is p3's, the Glint p1's), and no payload was sent to him");
    // F gives the line, nothing opens by itself
    const GcMarks pressed(rig.w);
    rig.open(1, a);
    std::string why;
    CHECK(rl_windows(rig, 1) == 1 && rig.w[1].s->loot_actor() == 0 && gc_all_hear(rig.w, {1}, {0, 2}, pressed, "124 Server: That loot belongs to another member of your group.", &why), ("p2 presses F: one line, no window: " + why).c_str());
    rig.advance(61.0);   // (the Glint's 60 s are over: it is free)
    CHECK(rl_windows(rig, 1) == 1 && rig.w[1].s->loot_actor() == 0, "61 s on, the server opens nothing for p2 by itself");
    CHECK(rl_windows(rig, 2) == 3 && rl_agree(rig, 2, a), "(p3's open window is sent again: the Glint is free for him now)");
    rig.open(1, a);
    CHECK(rl_windows(rig, 1) == 2 && rig.w[1].s->loot_actor() == a && rl_agree(rig, 1, a), "p2 presses F again: the Glint is his now, the window opens, and lists what the server counts");
}

AOC_REGISTER_TEST(test_loot_roll_a_stack_kept_for_a_winner_closes_the_other_windows);

static void test_loot_roll_a_window_is_sent_again_when_a_turns_stack_is_free() {
    std::printf("a mixed corpse: p2's window is open because of free stacks of his, and it is sent again when p1's turn stack (the Glint) becomes free at 60 s\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls) && gl_vote_in(rig, 3, gloot_ffa()), "a party of three that votes Free for All");
    if (!rig.w[2].s) return;
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1);
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3 && ca->loot[0].claim.free() && ca->loot[1].claim.free() && ca->loot[2].claim.holder == g0, "the copper and the oak are free, the Glint is p1's");
    if (!ca || ca->loot.size() != 3) return;
    rig.open(0, a);
    rig.open(1, a);
    const auto first = gl_windows_in(rig.w[1].got, pc_cls, 0);
    CHECK(first.size() == 1 && gl_perm(first[0], 0, g0, g1) == "second" && gl_perm(first[0], 2, g0, g1) == "first" && rig.w[1].s->loot_slots_listed(*ca) == 2 && rl_agree(rig, 1, a),
          "p2's window is open because of the copper and the oak; the Glint in it lists p1's GUID (the game hides it)");
    rig.advance(61.0);
    ca = rig.corpse(a);
    CHECK(ca != nullptr, "the corpse is there 61 s on");
    if (!ca) return;
    const auto later = gl_windows_in(rig.w[1].got, pc_cls, 0);
    CHECK(later.size() == 2 && gl_perm(later[1], 2, g0, g1) == "second" && rl_agree(rig, 1, a) && rig.w[1].s->loot_slots_listed(*ca) == 3 && rig.w[1].s->loot_actor() == a,
          "the Glint's 60 s are over: p2's open window was sent again, once, with the Glint's permission now his own GUID, and lists what the server counts (three)");
    CHECK(rl_windows(rig, 0) == 1 && rig.w[0].s->loot_actor() == a, "p1's window shows no change for him (everything in it was his or free): nothing was sent to it");
    CHECK(rig.take(1, a, {2}) && rig.corpse(a) && rig.corpse(a)->loot[2].taken && rig.w[1].s->loot_taken() == 1, "p2 takes the Glint from the new window");
}

AOC_REGISTER_TEST(test_loot_roll_a_window_is_sent_again_when_a_turns_stack_is_free);

static void test_loot_roll_a_crate_won_by_a_roll_waits_in_the_corpse() {
    std::printf("a crate that is the prize of a roll: it is not handed to the winner, it stays in the corpse for him, and he reads where it is\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    const int64_t crate_table = rig.tables.table_of({kRlCrate});
    CHECK(rl_party(rig, 1, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const uint64_t a = rig.next_wolf(crate_table);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 1 && ca->loot[0].roll == 2 && ca->loot[0].quantity == 1, "a Wolf dies and leaves one crate, rolled for");
    if (!ca || ca->loot.size() != 1) return;
    for (size_t i = 0; i < 3; ++i) rig.open(i, a);
    const GcMarks before(rig.w);
    CHECK(rl_play(rig, a, {10, 90, 20}, {1, 0, 1}), "p1 clicks; p2 chooses Need, p1 and p3 Greed: p2 wins");
    CHECK(gc_since(rig.w, 1, before) == "124 Server: You won a crate. It is waiting in the corpse." && gc_since(rig.w, 0, before).empty() && gc_since(rig.w, 2, before).empty(), "p2 reads that the crate waits in the corpse");
    CHECK(rig.corpse(a) && !rig.corpse(a)->loot[0].taken && rig.corpse(a)->loot[0].claim.holder == rig.w.guid_of(1) && rig.corpse(a)->loot[0].claim.kept && gl_held(*rig.w[1].s, kRlCrate) == 0,
          "the stack is p2's alone and is not in his bag");
    CHECK(rig.w[0].s->loot_actor() == 0 && rig.w[2].s->loot_actor() == 0 && rig.w[1].s->loot_actor() == a && rl_windows(rig, 1) == 2 && rl_agree(rig, 1, a),
          "p1's and p3's windows closed, p2's was sent again with the crate his");
    CHECK(rig.take(1, a, {0}) && rig.corpse(a) && rig.corpse(a)->loot[0].taken, "p2 takes it from the corpse: the crate goes on his back as any crate does");
    (void)pc_cls;
}

AOC_REGISTER_TEST(test_loot_roll_a_crate_won_by_a_roll_waits_in_the_corpse);

static void test_group_loot_a_window_and_a_stack_that_becomes_free_while_it_is_open() {
    std::printf("a window that was open when a turn's 60 s ended: it is sent again at once and stays open through takes; and a take handled before that, in the tick the 60 s end, leaves the server and the client on the same list\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    const int64_t pair = rig.tables.table_of({kGlCopper, kGlGlintT1});   // (a free stack, and a Glint, which goes with the turn: p1's for 60 s)
    CHECK(rig.prepare(3), "a world with ground and three Wolves");
    if (rig.wolves.size() != 3) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls) && gl_vote_in(rig, 3, gloot_ffa()), "a party of three that votes Free for All");
    if (!rig.w[2].s) return;
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0);
    // corpse a: p2 opens it at 50 s: the copper is listed for him, the Glint is p1's
    const uint64_t a = rig.next_wolf(pair);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 2 && ca->loot[0].claim.free() && ca->loot[1].claim.holder == g0, "a Wolf dies: a free copper and p1's Glint");
    if (!ca || ca->loot.size() != 2) return;
    rig.advance(50.0);
    const size_t at_a = rig.w[1].got.size();
    rig.open(1, a);
    RlClient shown = rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), at_a);
    CHECK(shown.open && shown.lists.size() == 1 && shown.lists.count(0) == 1 && rig.w[1].s->loot_actor() == a && rl_consistent(rig, 1, a, at_a), "50 s on, p2 opens it: his client lists the copper alone");
    rig.advance(15.0);   // 65 s: the Glint is free
    ca = rig.corpse(a);
    CHECK(ca != nullptr, "65 s on, the corpse is there");
    if (!ca) return;
    shown = rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), at_a);
    CHECK(shown.open && shown.lists.size() == 2 && rig.w[1].s->loot_windows_refreshed() == 1 && rig.w[1].s->loot_actor() == a && rl_consistent(rig, 1, a, at_a),
          "the Glint's 60 s are over: his open window was sent again, once, and lists both stacks");
    CHECK(rig.take(1, a, {0}) && rig.corpse(a) && rig.corpse(a)->loot[0].taken && rig.w[1].s->loot_taken() == 1, "p2 takes the copper");
    shown = rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), at_a);
    CHECK(shown.open && shown.lists.size() == 1 && shown.lists.count(1) == 1 && rig.w[1].s->loot_actor() == a && rig.w[1].s->loot_windows_closed() == 0 && rl_consistent(rig, 1, a, at_a),
          "his window stays open with the Glint, on both sides");
    rig.open(0, a);
    CHECK(rig.take(0, a, {1}) && rig.corpse(a) && rig.corpse(a)->remaining() == 0, "p1 opens the corpse and takes the Glint: the last stack");
    shown = rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), at_a);
    CHECK(!shown.open && rig.w[1].s->loot_actor() == 0 && shown.reopened == 0 && rl_consistent(rig, 1, a, at_a), "p2's window lost it and closed: on both sides");
    // corpse b (the Glint is p2's by turn): p3 opens it at 50 s, and takes the copper in the tick the 60 s end (the world's clock is past them, his session has not ticked)
    const uint64_t b = rig.next_wolf(pair);
    rig.kill(b, 0);
    CHECK(rig.corpse(b) && rig.corpse(b)->loot.size() == 2 && rig.corpse(b)->loot[1].claim.holder == rig.w.guid_of(1), "the next Wolf's Glint is p2's, the next member's turn");
    rig.advance(50.0);
    const size_t at_b = rig.w[2].got.size();
    rig.open(2, b);
    CHECK(rig.corpse(b) && rl_consistent(rig, 2, b, at_b) && rl_client_of(rig.w[2].got, pc_cls, rig.w.guid_of(2), at_b).lists.size() == 1, "p3 opens the second corpse at 50 s: his client lists the copper alone");
    rig.clock += 15.0;
    rig.w.fx.world->tick_world(rig.clock);   // (the 60 s are over for the world; the sessions have not ticked)
    CHECK(rig.corpse(b) && rig.w[2].s->loot_slots_listed(*rig.corpse(b)) == 2, "the server counts the Glint as his now");
    CHECK(rig.take(2, b, {0}) && rig.corpse(b) && rig.corpse(b)->loot[0].taken, "p3 takes the copper before his window was sent again");
    rig.w.t += std::chrono::seconds(15);
    shown = rl_client_of(rig.w[2].got, pc_cls, rig.w.guid_of(2), at_b);
    CHECK(rl_consistent(rig, 2, b, at_b), "his client's list was the copper alone: server and client agree");
    CHECK(!shown.open && rig.w[2].s->loot_actor() == 0 && rig.w[2].s->loot_windows_refreshed() == 0, "it closed on both sides, since nothing was left in what his client listed, and it was not sent again");
    rig.advance(5.0);
    shown = rl_client_of(rig.w[2].got, pc_cls, rig.w.guid_of(2), at_b);
    CHECK(!shown.open && shown.reopened == 0 && rig.w[2].s->loot_actor() == 0 && rl_consistent(rig, 2, b, at_b), "and the server never opened it again by itself");
    const size_t again_b = rig.w[2].got.size();
    rig.open(2, b);
    shown = rl_client_of(rig.w[2].got, pc_cls, rig.w.guid_of(2), again_b);
    CHECK(shown.open && shown.lists.size() == 1 && shown.lists.count(1) == 1 && rl_consistent(rig, 2, b, again_b), "p3 opens the corpse again: the Glint is his now, and the window opens with it");
    // corpse c (the Glint is p3's): p1 and p2 open it at 50 s; in the tick the 60 s end p1 takes the copper: p2's window closes with it, on both sides
    const uint64_t c = rig.next_wolf(pair);
    rig.kill(c, 0);
    CHECK(rig.corpse(c) && rig.corpse(c)->loot.size() == 2 && rig.corpse(c)->loot[1].claim.holder == rig.w.guid_of(2), "the third Wolf's Glint is p3's");
    rig.advance(50.0);
    const size_t at_c1 = rig.w[0].got.size(), at_c2 = rig.w[1].got.size();
    rig.open(0, c);
    rig.open(1, c);
    CHECK(rig.corpse(c) && rl_consistent(rig, 0, c, at_c1) && rl_consistent(rig, 1, c, at_c2) && rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), at_c2).lists.size() == 1,
          "p1 and p2 open the third corpse at 50 s: each client lists the copper alone");
    rig.clock += 15.0;
    rig.w.fx.world->tick_world(rig.clock);
    CHECK(rig.take(0, c, {0}) && rig.corpse(c) && rig.corpse(c)->loot[0].taken, "p1 takes the copper in the tick the 60 s end");
    rig.w.t += std::chrono::seconds(15);
    shown = rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), at_c2);
    const RlClient shown1 = rl_client_of(rig.w[0].got, pc_cls, rig.w.guid_of(0), at_c1);
    CHECK(!shown.open && !shown1.open && rig.w[0].s->loot_actor() == 0 && rig.w[1].s->loot_actor() == 0 && rl_consistent(rig, 0, c, at_c1) && rl_consistent(rig, 1, c, at_c2),
          "p2's window closed with p1's take and so did p1's own, on both sides: nothing was left in what their clients listed");
    rig.advance(5.0);
    shown = rl_client_of(rig.w[1].got, pc_cls, rig.w.guid_of(1), at_c2);
    CHECK(!shown.open && shown.reopened == 0 && rl_consistent(rig, 0, c, at_c1) && rl_consistent(rig, 1, c, at_c2), "and nothing was opened again by the server");
}

AOC_REGISTER_TEST(test_group_loot_a_window_and_a_stack_that_becomes_free_while_it_is_open);

static void test_loot_roll_a_winner_whose_bags_are_committing_waits() {
    std::printf("a winner whose bags are committing something else: the stack waits in the corpse for 5 s and is given when the commit ends; when it does not end it stays his as for a full bag\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rl_party(rig, 2, 3, 3, group_loot::kNeedOrGreed), "a party of three, Need or Greed");
    if (!rig.w[2].s) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    // the commit ends in 2 s
    const uint64_t a = rig.next_wolf(rig.copper_only);
    rig.kill(a, 0);
    CHECK(rig.corpse(a) && rig.corpse(a)->loot.size() == 1 && rig.corpse(a)->loot[0].roll == 2, "a Wolf dies and leaves one rolled copper");
    if (!rig.corpse(a) || rig.corpse(a)->loot.size() != 1) return;
    for (size_t i = 0; i < 3; ++i) rig.open(i, a);
    rl_numbers(rig, {10, 20, 90});
    const GcMarks before(rig.w);
    CHECK(rl_start(rig, 0, a, 0), "p1 clicks the copper");
    const auto req = rl_requests_in(rig.w[0].got, pc_cls, before.at[0]);
    CHECK(req.size() == 1, "p1 was sent the roll window once");
    if (req.size() != 1) return;
    const repl::GuidValue guid0 = loot_guid(a, 0);
    const int64_t copper_before = gl_held(*rig.w[2].s, kGlCopper);
    rig.w[2].s->hold_bags_for_test(true);
    CHECK(rl_answer(rig, 0, req[0].transaction, guid0, 1) && rl_answer(rig, 1, req[0].transaction, guid0, 1) && rl_answer(rig, 2, req[0].transaction, guid0, 1), "all three choose Greed: p3 rolled 90 and wins");
    CHECK(rl_text(rl_lines_in(rig.w[0].got, pc_cls, before.at[0])) == "p1 1 10, p2 1 20, p3 1 90, p3 1 90 won", "the lines say p3 won");
    CHECK(rig.corpse(a) && !rig.corpse(a)->loot[0].taken && rig.w.fx.world->aftermath()->rolls().size() == 1 && gl_held(*rig.w[2].s, kGlCopper) == copper_before && gc_since(rig.w, 2, before).empty(),
          "his bags are committing: nothing is given, the roll is not closed, and he reads nothing");
    rig.advance(2.0);
    CHECK(rig.corpse(a) && !rig.corpse(a)->loot[0].taken && rig.w.fx.world->aftermath()->rolls().size() == 1 && rl_windows(rig, 0) == 1 && rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a,
          "2 s on it is still waiting, and the windows are as they were");
    rig.w[2].s->hold_bags_for_test(false);
    rig.advance(0.5);
    CHECK(rig.w.fx.world->aftermath()->rolls().empty() && rig.corpse(a) && rig.corpse(a)->loot[0].taken && gl_held(*rig.w[2].s, kGlCopper) == copper_before + rig.corpse(a)->loot[0].quantity && gc_since(rig.w, 2, before).empty(),
          "the commit ended: the copper is in his bag, and he reads nothing");
    CHECK(rl_consistent(rig, 0, a, 0) && rl_consistent(rig, 1, a, 0) && rig.w[0].s->loot_actor() == 0 && rig.w[1].s->loot_actor() == 0, "the corpse is emptied: both open windows closed, on both sides");
    // the commit does not end
    const uint64_t b = rig.next_wolf(rig.copper_only);
    rig.kill(b, 0);
    const GcMarks open_b(rig.w);
    rig.open(0, b);
    rig.open(1, b);
    rl_numbers(rig, {10, 20, 90});
    const GcMarks before_b(rig.w);
    CHECK(rl_start(rig, 0, b, 0), "p1 clicks the copper of the second corpse");
    const auto req_b = rl_requests_in(rig.w[0].got, pc_cls, before_b.at[0]);
    CHECK(req_b.size() == 1, "p1 was sent the roll window once");
    if (req_b.size() != 1) return;
    const int64_t copper_b = gl_held(*rig.w[2].s, kGlCopper);
    rig.w[2].s->hold_bags_for_test(true);
    CHECK(rl_answer(rig, 0, req_b[0].transaction, loot_guid(b, 0), 1) && rl_answer(rig, 1, req_b[0].transaction, loot_guid(b, 0), 1) && rl_answer(rig, 2, req_b[0].transaction, loot_guid(b, 0), 1), "all three choose Greed again: p3 wins");
    rig.advance(6.0);
    const combat::Corpse* cb = rig.corpse(b);
    CHECK(cb && !cb->loot[0].taken && cb->loot[0].claim.holder == rig.w.guid_of(2) && cb->loot[0].claim.kept && rig.w.fx.world->aftermath()->rolls().empty() && gl_held(*rig.w[2].s, kGlCopper) == copper_b,
          "6 s on the wait is over: the copper stays in the corpse as p3's alone");
    CHECK(gc_since(rig.w, 2, before_b) == "124 Server: Your bags are full. Your item is waiting in the corpse." && gc_since(rig.w, 0, before_b).empty() && gc_since(rig.w, 1, before_b).empty(), "p3 reads where it is, as for a full bag");
    CHECK(rig.w[0].s->loot_actor() == 0 && rig.w[1].s->loot_actor() == 0 && rl_consistent(rig, 0, b, open_b.at[0]) && rl_consistent(rig, 1, b, open_b.at[1]), "the open windows of p1 and p2 closed: nothing in them is theirs, on both sides");
    rig.w[2].s->hold_bags_for_test(false);
    rig.open(2, b);
    CHECK(rig.w[2].s->loot_actor() == b && rig.take(2, b, {0}) && rig.corpse(b) && rig.corpse(b)->loot[0].taken && gl_held(*rig.w[2].s, kGlCopper) > copper_b, "when his bags are free he opens the corpse and takes it");
}

AOC_REGISTER_TEST(test_loot_roll_a_winner_whose_bags_are_committing_waits);

// -------------------------------------------------------------------------------------------------------------------------------
//  a window goes with its corpse
// -------------------------------------------------------------------------------------------------------------------------------

/// Player `who` closes the loot window of corpse `npc` himself: ServerCloseLoot(LootContainer), as the client writes it.
static bool rl_close_window(GlRig& rig, size_t who, uint64_t npc) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const combat::Corpse* c = rig.corpse(npc);
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerCloseLoot");
    if (!c || !c->parts || !rpc || !rig.w[who].s) return false;
    emit::FIntrepidNetworkGUID object;
    object.ObjectId = c->parts->container;
    object.ServerId = 60;
    object.Randomizer = 0x6ee87ee4u;
    repl::RpcParams params;
    if (!repl::set_rpc_param(*rpc, params, "LootContainer", repl::Value(object))) return false;
    rig.w.client_sends(rig.w[who], {rig.w[who].client.actor(rig.w[who].s->channel_of(bs::Role::PlayerController), gl_bunch(pc_cls, "ServerCloseLoot", params), true)});
    rig.w.settle();
    return true;
}

static void test_loot_window_a_solo_players_window_closes_before_his_corpse_goes() {
    std::printf("a solo player's open loot window on a corpse with stacks left: the close reaches him once, before the corpse leaves the registry, and the server holds no window\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 1) && rig.w[0].s, "one player, in no group");
    if (!rig.w[0].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    CHECK(rig.corpse(a) && rig.corpse(a)->loot.size() == 3, "his Wolf leaves copper, oak and a Glint certificate");
    if (!rig.corpse(a) || rig.corpse(a)->loot.size() != 3) return;
    const double close_at = rig.corpse(a)->close_at;
    const size_t at = rig.w[0].got.size();
    rig.open(0, a);
    CHECK(rig.w[0].s->loot_actor() == a && gl_windows_in(rig.w[0].got, pc_cls, at).size() == 1, "he opens the corpse and leaves the window open");
    rig.advance(100.0);
    CHECK(rig.corpse(a) && rig.w[0].s->loot_actor() == a && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 0, "100 s on, the corpse and his window are there");
    rig.advance(19.7);   // 119.7 s after the death: half a second before the corpse goes
    CHECK(rig.corpse(a) != nullptr && rig.corpse(a)->close_at == close_at, "the corpse is still in the registry");
    CHECK(gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 1 && rig.w[0].s->loot_actor() == 0 && rig.w[0].s->loot_watchers_of(a) == 0,
          "his window was closed, once, before the corpse left, and the server forgot it");
    rig.advance(1.0);
    CHECK(rig.corpse(a) == nullptr && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 1 && gl_windows_in(rig.w[0].got, pc_cls, at).size() == 1, "the corpse is gone, and he was sent nothing more");
}

AOC_REGISTER_TEST(test_loot_window_a_solo_players_window_closes_before_his_corpse_goes);

static void test_loot_window_two_members_windows_close_before_the_corpse_goes() {
    std::printf("a group's corpse: each member whose window is open on it is closed once before it goes; a member who never opened it is sent nothing\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls) && gl_vote_in(rig, 3, gloot_ffa()), "a party of three that votes Free for All");
    if (!rig.w[2].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_iron);
    rig.kill(a, 0);
    CHECK(rig.corpse(a) && rig.corpse(a)->loot.size() == 3, "a Wolf leaves copper, oak and iron, all free");
    if (!rig.corpse(a) || rig.corpse(a)->loot.size() != 3) return;
    const GcMarks at(rig.w);
    rig.open(0, a);
    rig.open(1, a);
    CHECK(rig.w[0].s->loot_watchers_of(a) == 2 && rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a, "p1 and p2 open the corpse; p3 does not");
    rig.advance(119.7);
    CHECK(rig.corpse(a) != nullptr, "119.7 s on, the corpse is still in the registry");
    CHECK(gl_listeners_removed_in(rig.w[0].got, pc_cls, at.at[0]) == 1 && gl_listeners_removed_in(rig.w[1].got, pc_cls, at.at[1]) == 1 && gl_listeners_removed_in(rig.w[2].got, pc_cls, at.at[2]) == 0 &&
              rig.w[0].s->loot_actor() == 0 && rig.w[1].s->loot_actor() == 0 && rig.w[0].s->loot_watchers_of(a) == 0,
          "p1's window and p2's were closed, once each, and the server holds neither; p3 was sent nothing");
    rig.advance(1.0);
    CHECK(rig.corpse(a) == nullptr && gl_listeners_removed_in(rig.w[0].got, pc_cls, at.at[0]) == 1 && gl_listeners_removed_in(rig.w[1].got, pc_cls, at.at[1]) == 1, "the corpse is gone and nobody was closed twice");
}

AOC_REGISTER_TEST(test_loot_window_two_members_windows_close_before_the_corpse_goes);

static void test_loot_window_a_player_who_closed_his_own_is_not_closed_again() {
    std::printf("a player who closed his loot window himself is sent no close when the corpse goes\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 1) && rig.w[0].s, "one player, in no group");
    if (!rig.w[0].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    CHECK(rig.corpse(a) && rig.corpse(a)->loot.size() == 3, "his Wolf leaves copper, oak and a Glint certificate");
    if (!rig.corpse(a) || rig.corpse(a)->loot.size() != 3) return;
    const size_t at = rig.w[0].got.size();
    rig.open(0, a);
    CHECK(rig.w[0].s->loot_actor() == a, "he opens the corpse");
    const size_t closes = rig.w[0].s->loot_closes();
    CHECK(rl_close_window(rig, 0, a) && rig.w[0].s->loot_closes() == closes + 1 && rig.w[0].s->loot_actor() == 0, "and closes the window himself");
    rig.advance(119.7);
    CHECK(rig.corpse(a) != nullptr && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 0, "119.7 s on, the corpse is there and he is sent no close: his window was closed already");
    rig.advance(1.0);
    CHECK(rig.corpse(a) == nullptr && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 0 && rig.w[0].s->loot_actor() == 0, "the corpse is gone and he was sent nothing");
}

AOC_REGISTER_TEST(test_loot_window_a_player_who_closed_his_own_is_not_closed_again);

static void test_loot_window_nothing_opens_in_the_last_moment() {
    std::printf("a press on a corpse in its last half second opens nothing; just before it, it opens\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 1) && rig.w[0].s, "one player, in no group");
    if (!rig.w[0].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    CHECK(rig.corpse(a) && rig.corpse(a)->loot.size() == 3, "his Wolf leaves copper, oak and a Glint certificate");
    if (!rig.corpse(a) || rig.corpse(a)->loot.size() != 3) return;
    const size_t at = rig.w[0].got.size();
    rig.advance(119.4);   // (the last moment starts at 119.5 s)
    rig.open(0, a);
    CHECK(rig.w[0].s->loot_opens() == 1 && rig.w[0].s->loot_actor() == a && gl_windows_in(rig.w[0].got, pc_cls, at).size() == 1, "119.4 s after the death a press opens it");
    rig.advance(0.2);   // 119.6 s: the window is closed with the corpse
    CHECK(rig.corpse(a) != nullptr && rig.w[0].s->loot_actor() == 0 && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 1, "0.2 s later it is closed, and the corpse is still there");
    const size_t refused = rig.w[0].s->loot_refused();
    rig.open(0, a);
    CHECK(rig.w[0].s->loot_opens() == 1 && rig.w[0].s->loot_actor() == 0 && rig.w[0].s->loot_refused() == refused + 1 && gl_windows_in(rig.w[0].got, pc_cls, at).size() == 1,
          "a press now opens nothing: no window, no payload, the press is refused");
    rig.advance(1.0);
    CHECK(rig.corpse(a) == nullptr && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 1, "the corpse is gone, and he was sent no second close");
}

AOC_REGISTER_TEST(test_loot_window_nothing_opens_in_the_last_moment);

// -------------------------------------------------------------------------------------------------------------------------------
//  a broken-open crate's window and a corpse's window (the same loot_actor_, one at a time)
// -------------------------------------------------------------------------------------------------------------------------------

/// A crate lying next to the players that a Crowbar has broken open: the ground crate of the world (GroundCrates::spawn, then crack), `items` the stacks of three it holds.  The real path of the
/// crate's own window follows: a press on it (ServerInteractWithInteractableComponent, zone 0), ServerRequestLootStorageEvents, ServerCloseLoot.
struct RlCrate {
    uint64_t    actor = 0;
    std::string guid;
};

static bool rl_break_crate(GlRig& rig, uint32_t n, const std::vector<int64_t>& items, RlCrate& out) {
    const std::shared_ptr<world::GroundCrates> crates = rig.w.fx.world->ground_crates();
    if (!crates || !rig.w[0].s) return false;
    const int64_t now_ms = rig.w.fx.world->wall_now_ms();
    char buf[33];
    std::snprintf(buf, sizeof buf, "%08x%08x%08x%08x", 0xc2000000u + n, 0x4000u + n, 0x5000u + n, n | 1u);
    svc::WorldCrate c;
    c.crate_guid = buf;
    c.item_record_id = 6064630197684338693ll;    // a commodity crate
    c.crate_record_id = 6064630928155803648ll;
    c.quality = 1;
    c.durability = 80.0f;
    c.created_at_ms = now_ms - 600000;
    c.dropper_character_id = rig.w[0].s->character_id();   // (his own: no flag of a thief on the take)
    c.dropper_guid = rig.w[0].s->character_id();
    c.x = kChatX + 100.0;
    c.y = kChatY - 100.0;
    c.z = kChatZ;
    c.dropped_at_ms = now_ms - 120000;
    c.public_at_ms = now_ms - 110000;
    c.expires_at_ms = now_ms + 3600000ll * 60;
    std::string err;
    const uint64_t actor = crates->spawn(c, now_ms, err);
    if (actor == 0) return false;
    std::vector<world::CrackedLootStack> loot;
    for (const int64_t item : items) {
        world::CrackedLootStack stack;
        stack.item_record_id = item;
        stack.quantity = 3;
        stack.quality = 1;
        stack.created_at_ms = now_ms;
        loot.push_back(stack);
    }
    if (!crates->crack(c.crate_guid, std::move(loot), 1, false, now_ms + 3600000)) return false;
    out.actor = actor;
    out.guid = c.crate_guid;
    return true;
}

/// Player `who` presses on the crate's interaction.
static bool rl_open_crate(GlRig& rig, size_t who, const RlCrate& crate) {
    const world::GroundCrateEntry* entry = rig.w.fx.world->ground_crates()->find_by_actor(crate.actor);
    if (!entry || !rig.w[who].s) return false;
    repl::InteractRequest q;
    q.interactable.ObjectId = entry->interactable_id;
    q.interactable.ServerId = 60;
    q.interactable.Randomizer = 0x6ee87ee4u;
    q.counter = 1;
    q.zone = 0;
    const schema::ClassSchema& pawn_cls = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn_cls.rpc("ServerInteractWithInteractableComponent");
    const auto params = rpc ? repl::interact_params(*rpc, q) : std::nullopt;
    if (!params) return false;
    rig.w.client_sends(rig.w[who], {rig.w[who].client.actor(rig.w[who].s->channel_of(bs::Role::Pawn), gl_bunch(pawn_cls, "ServerInteractWithInteractableComponent", *params), true)});
    rig.w.settle();
    return true;
}

/// Player `who` asks for the stacks in `slots` of the crate's window he was last shown, as the client does.
static bool rl_take_from_crate(GlRig& rig, size_t who, const RlCrate& crate, const std::vector<size_t>& slots) {
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    const world::GroundCrateEntry* entry = rig.w.fx.world->ground_crates()->find_by_actor(crate.actor);
    const auto windows = gl_windows_in(rig.w[who].got, pc_cls, 0);
    if (!entry || windows.empty() || !rig.w[who].s) return false;
    const repl::LootPayload& win = windows.back();
    repl::ArrayValue events;
    for (const size_t slot : slots) {
        if (slot >= win.data.storage.size()) return false;
        repl::ItemStorageEvent e;
        e.type = static_cast<uint8_t>(repl::StorageEventType::Fill);
        e.move_source.object = entry->loot_storage_guid;
        e.item = win.data.storage[slot].item;
        e.move_source.slots.push_back({static_cast<int32_t>(slot), static_cast<int32_t>(e.item.quantity), e.item.guid});
        repl::StorageEventContainer bag;
        bag.object = rig.w[who].s->bootstrap().setup().guids.backpack;
        e.targets.push_back(bag);
        repl::ElementState es;
        es.values[1] = repl::Value(e);
        events.elements.push_back(std::move(es));
    }
    const schema::RpcSchema* rpc = pc_cls.rpc("ServerRequestLootStorageEvents");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "ItemEvents", repl::Value(std::move(events)))) return false;
    rig.w.client_sends(rig.w[who], {rig.w[who].client.actor(rig.w[who].s->channel_of(bs::Role::PlayerController), gl_bunch(pc_cls, "ServerRequestLootStorageEvents", params), true)});
    rig.w.settle();
    return true;
}

static void test_loot_window_a_broken_crates_window_is_not_forgotten() {
    std::printf("a broken-open crate's window: it holds through the ticks (nothing that looks a corpse up forgets it), carries what it always carried, and a take from it works\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground, combat and loot, and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 1) && rig.w[0].s && rig.w.fx.world->aftermath() != nullptr, "one player, in no group");
    if (!rig.w[0].s) return;
    RlCrate crate;
    CHECK(rl_break_crate(rig, 1, {kGlCopper, kGlOak}, crate), "a commodity crate lies next to him, broken open, with copper and oak in it");
    if (crate.actor == 0) return;
    rig.advance(1.0);   // (the view shows the crate to him)
    const ActorView* view = rig.w[0].s->actor_view();
    CHECK(view && view->state_of(crate.actor) == world::ClientState::Awake, "he sees the crate");
    const size_t at = rig.w[0].got.size();
    CHECK(rl_open_crate(rig, 0, crate), "he presses on it");
    const auto shown = gl_windows_in(rig.w[0].got, pc_cls, at);
    CHECK(shown.size() == 1 && shown[0].data.storage.size() == 2 && rig.w[0].s->loot_actor() == crate.actor && rig.w[0].s->loot_opens() == 1, "its window opens: two stacks, and the session holds it");
    CHECK(!shown.empty() && shown[0].allocation.default_method == 1 && shown[0].allocation.by_rarity[0] == 0 && shown[0].allocation.by_rarity[6] == 0 && shown[0].data.storage[0].check_loot_permission &&
              shown[0].data.storage[0].loot_permission.size() == 1,
          "it carries what it carried before the rolls: the rules at the defaults, the check on and his own GUID on each stack");
    rig.advance(1.5);   // (the ticks: a corpse's refresh and its close with the corpse look at this window)
    CHECK(rig.w[0].s->loot_actor() == crate.actor && gl_windows_in(rig.w[0].got, pc_cls, at).size() == 1 && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 0,
          "1.5 s of ticks later it is still his window: nothing was forgotten, closed or sent again");
    const int64_t copper = gl_held(*rig.w[0].s, kGlCopper);
    CHECK(rl_take_from_crate(rig, 0, crate, {0}), "he asks for the copper");
    CHECK(gl_held(*rig.w[0].s, kGlCopper) == copper + 3 && rig.w[0].s->loot_taken() == 1 && rig.w[0].s->loot_actor() == crate.actor && gl_removed_slots_in(rig.w[0].got, pc_cls, at) == std::vector<int32_t>({0}),
          "it works: the copper is in his bag, the window lost the stack and stays open");
    rig.advance(1.5);
    const int64_t oak = gl_held(*rig.w[0].s, kGlOak);
    CHECK(rl_take_from_crate(rig, 0, crate, {1}) && gl_held(*rig.w[0].s, kGlOak) == oak + 3 && rig.w[0].s->loot_taken() == 2, "the oak too, after more ticks");
    CHECK(rig.w[0].s->loot_actor() == 0 && gl_listeners_removed_in(rig.w[0].got, pc_cls, at) == 1 && rig.w.fx.world->ground_crates()->find_by_actor(crate.actor) == nullptr,
          "the last stack closes the window once and the crate goes");
}

AOC_REGISTER_TEST(test_loot_window_a_broken_crates_window_is_not_forgotten);

static void test_loot_window_a_corpse_and_a_broken_crate_follow_each_other() {
    std::printf("a player who goes from a corpse's window to a crate's and back: each is the window while it is open, the ticks and the corpse's going leave the crate's alone, and a take works from both\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground, combat and loot, and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 1) && rig.w[0].s, "one player, in no group");
    if (!rig.w[0].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    const double t0 = rig.clock;
    rig.kill(a, 0);
    CHECK(rig.corpse(a) && rig.corpse(a)->loot.size() == 3, "his Wolf leaves copper, oak and a Glint certificate");
    if (!rig.corpse(a) || rig.corpse(a)->loot.size() != 3) return;
    RlCrate crate;
    CHECK(rl_break_crate(rig, 2, {kGlCopper, kGlOak}, crate), "a broken-open crate lies next to the corpse");
    if (crate.actor == 0) return;
    rig.advance(1.0);
    const ActorView* crate_view = rig.w[0].s->actor_view();
    CHECK(crate_view && crate_view->state_of(crate.actor) == world::ClientState::Awake, "he sees the crate");
    const size_t at = rig.w[0].got.size();
    rig.open(0, a);
    CHECK(rig.w[0].s->loot_actor() == a && rl_consistent(rig, 0, a, at) && rig.w[0].s->loot_watchers_of(a) == 1, "he opens the corpse: its window is the one he holds");
    CHECK(rl_open_crate(rig, 0, crate), "and then presses on the crate");
    CHECK(rig.w[0].s->loot_actor() == crate.actor && rig.w[0].s->loot_watchers_of(a) == 0 && gl_windows_in(rig.w[0].got, pc_cls, at).size() == 2,
          "the crate's window replaces the corpse's: the session holds the crate, the corpse has no watcher, and the crate's window was sent");
    const size_t after_open = rig.w[0].got.size();
    rig.advance(1.5);
    CHECK(rig.w[0].s->loot_actor() == crate.actor && gl_windows_in(rig.w[0].got, pc_cls, after_open).empty() && gl_listeners_removed_in(rig.w[0].got, pc_cls, after_open) == 0,
          "1.5 s of ticks later the crate's window is still his, and the corpse's refresh and close sent him nothing");
    const int64_t copper = gl_held(*rig.w[0].s, kGlCopper);
    CHECK(rl_take_from_crate(rig, 0, crate, {0}) && gl_held(*rig.w[0].s, kGlCopper) == copper + 3 && rig.w[0].s->loot_actor() == crate.actor && rig.corpse(a)->remaining() == 3,
          "a take from the crate works and touches nothing of the corpse");
    // back to the corpse
    const size_t back_at = rig.w[0].got.size();
    rig.open(0, a);
    CHECK(rig.w[0].s->loot_actor() == a && rl_consistent(rig, 0, a, back_at), "he opens the corpse again: its window is the one he holds");
    rig.advance(1.5);
    CHECK(rig.w[0].s->loot_actor() == a && rl_consistent(rig, 0, a, back_at) && gl_listeners_removed_in(rig.w[0].got, pc_cls, back_at) == 0, "the ticks leave the corpse's window as it was");
    const int64_t corpse_copper = gl_held(*rig.w[0].s, kGlCopper);
    CHECK(rig.take(0, a, {0}) && gl_held(*rig.w[0].s, kGlCopper) > corpse_copper && rig.corpse(a)->loot[0].taken, "a take from the corpse works");
    // the crate again, and the corpse goes while the crate's window is the one he holds
    CHECK(rl_open_crate(rig, 0, crate) && rig.w[0].s->loot_actor() == crate.actor, "he presses on the crate again: the stack left in it is listed");
    const size_t going_at = rig.w[0].got.size();
    rig.advance(119.7 - (rig.clock - t0));   // 119.7 s after the corpse's death: half a second before it goes
    CHECK(rig.corpse(a) != nullptr && rig.w[0].s->loot_actor() == crate.actor && gl_listeners_removed_in(rig.w[0].got, pc_cls, going_at) == 0,
          "the corpse is about to go, and nothing is closed or forgotten of the crate's window");
    rig.advance(1.0);
    CHECK(rig.corpse(a) == nullptr && rig.w[0].s->loot_actor() == crate.actor && gl_listeners_removed_in(rig.w[0].got, pc_cls, going_at) == 0, "the corpse is gone, and the crate's window is still his");
    const int64_t oak = gl_held(*rig.w[0].s, kGlOak);
    CHECK(rl_take_from_crate(rig, 0, crate, {1}) && gl_held(*rig.w[0].s, kGlOak) == oak + 3 && rig.w[0].s->loot_actor() == 0 && gl_listeners_removed_in(rig.w[0].got, pc_cls, going_at) == 1,
          "and a take from it still works, and its last stack closes it");
}

AOC_REGISTER_TEST(test_loot_window_a_corpse_and_a_broken_crate_follow_each_other);
