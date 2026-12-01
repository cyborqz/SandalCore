// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_quest_handin_tests.cpp: quest hand-in session and
//  engine tests split from quest_session_tests.inc
// ============================================================================
#include "area_session_quest_helpers.h"
#include "quest/engine.h"

// ---- the hand-in to a person (quests part 3, slice 2) ---------------------------------------------------------------------------------------

constexpr int64_t kBeyamInstance = 6064634726276071434ll;        // Cleric Beyam of Samia's Hope
constexpr int64_t kBeyamRoot = 6064634722647147783ll;            // his conversation (RVR_FTUE_DIR_ClericBeyam)
constexpr int64_t kHungryForMore = 6064634722458600699ll;
constexpr int64_t kBeyamMeet01 = 6064634722650227976ll;          // where his talk starts while the hand-in objective is active
constexpr int64_t kBeyamTurnIn = 6064634722658551050ll;          // Meet04: the hand-in node, at the end of the talk
constexpr int64_t kBreadObjective = 6064634722533704963ll;       // SpeakTo_ClericBeyam, a TurnIn objective
constexpr int64_t kPilferedObjective = 6064634722552710404ll;    // Interact_PillferedGoods: the hand-in activates it
constexpr int64_t kBread = 6064634776923734016ll;                // the Suspicious Bread

/// A stack the player picks in the hand-in panel.
struct HandInPickSpec {
    int64_t     item = 0;
    qs::Guid128 stack;
    int32_t     quantity = 1;
    uint8_t     location = 3;   // EItemLocation: Backpack
};

/// ServerRequestItemDelivery as the client's dialogue widget sends it: one row for each objective (ContextGuid = the quest instance's guid, ObjectiveId) with the items picked for it (the item
/// record, no copy of the item instance, and for each stack its guid, the quantity taken from it and where it lies).
static BunchWriter delivery_rpc(int64_t quest, const qs::Guid128& context, const std::vector<std::pair<int64_t, std::vector<HandInPickSpec>>>& rows) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestItemDelivery");
    if (!rpc) return BunchWriter();
    const auto at = [&](std::string_view path) -> uint16_t {
        for (const schema::RepCommand& c : rpc->element_commands) {
            if (path == c.path) return c.handle;
        }
        std::printf("  [FAIL] ServerRequestItemDelivery has no element command %s\n", std::string(path).c_str());
        std::exit(2);
    };
    repl::ArrayValue deliveries;
    for (const auto& [objective, picks] : rows) {
        repl::ElementState d;
        d.values[at("DeliveryItems.ContextGuid.A")] = repl::Value::i64(static_cast<int32_t>(context.a));
        d.values[at("DeliveryItems.ContextGuid.B")] = repl::Value::i64(static_cast<int32_t>(context.b));
        d.values[at("DeliveryItems.ContextGuid.C")] = repl::Value::i64(static_cast<int32_t>(context.c));
        d.values[at("DeliveryItems.ContextGuid.D")] = repl::Value::i64(static_cast<int32_t>(context.d));
        d.values[at("DeliveryItems.ObjectiveId")] = repl::Value::i64(objective);
        repl::ArrayValue items;
        std::vector<int64_t> seen;
        for (const HandInPickSpec& p : picks) {
            if (std::find(seen.begin(), seen.end(), p.item) != seen.end()) continue;
            seen.push_back(p.item);
            repl::ElementState row;
            row.values[at("Items.ItemRecordId")] = repl::Value::i64(p.item);
            row.values[at("Items.SelectedItems")] = repl::Value(repl::ArrayValue{});
            repl::ArrayValue stacks;
            for (const HandInPickSpec& q : picks) {
                if (q.item != p.item) continue;
                repl::ElementState s;
                s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.A")] = repl::Value::i64(static_cast<int32_t>(q.stack.a));
                s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.B")] = repl::Value::i64(static_cast<int32_t>(q.stack.b));
                s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.C")] = repl::Value::i64(static_cast<int32_t>(q.stack.c));
                s.values[at("ItemQuantityAndLocations.FItemInstanceGuid.D")] = repl::Value::i64(static_cast<int32_t>(q.stack.d));
                s.values[at("ItemQuantityAndLocations.Quantity")] = repl::Value::i64(q.quantity);
                s.values[at("ItemQuantityAndLocations.InventoryLocated")] = repl::Value::u64(q.location);
                stacks.elements.push_back(std::move(s));
            }
            row.values[at("Items.ItemQuantityAndLocations")] = repl::Value(std::move(stacks));
            items.elements.push_back(std::move(row));
        }
        d.values[at("DeliveryItems.Items")] = repl::Value(std::move(items));
        deliveries.elements.push_back(std::move(d));
    }
    repl::RpcParams params;
    if (!repl::set_rpc_param(*rpc, params, "QuestRecordId", repl::Value::i64(quest)) || !repl::set_rpc_param(*rpc, params, "DeliveryItems", repl::Value(std::move(deliveries)))) return BunchWriter();
    return actor_rpc(pc, "ServerRequestItemDelivery", params);
}

/// The objective ids a block's queued panel lists (QueuedSubDialogues.ObjectiveIds).
static std::vector<int64_t> panel_objective_ids(const PcBlock& b) {
    std::vector<int64_t> out;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RepCommand* array = pc.command("CurrentDialogueInstance.QueuedSubDialogues");
    const repl::Value* v = array ? b.state.get(array->handle) : nullptr;
    const auto* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!list || list->elements.size() != 1) return out;
    const Cmds elems = pc.elements(*array);
    if (const repl::Value* iv = value_at(elems, list->elements[0], "QueuedSubDialogues.ObjectiveIds")) {
        if (const auto* ids = iv->get_if<repl::ArrayValue>()) {
            for (const repl::ElementState& it : ids->elements) {
                const auto g = it.values.find(1);
                const auto* x = g == it.values.end() ? nullptr : g->second.get_if<int64_t>();
                if (x) out.push_back(*x);
            }
        }
    }
    return out;
}

static void test_quest_hand_in() {
    std::printf("quests: the hand-in to a person (Hungry For More: the Suspicious Bread to Cleric Beyam)\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    const content::QuestRow* def = qb.quest(kHungryForMore);
    const content::QuestAcceptRow* turn = data->book->turn_in(kBeyamTurnIn);
    if (!def || !turn) { std::printf("  [skip] SKIP: this content.db has no hand-in nodes (contentc 37)\n"); return; }

    // the data
    const content::DialogueNodeRow* node = data->book->node(kBeyamTurnIn);
    CHECK(node && node->type == "TurnIn" && turn->quest == kHungryForMore && turn->on_success == 0 && turn->objectives == std::vector<int64_t>({kBreadObjective}),
          "the data: Meet04 is a TurnIn node of Hungry For More, lists the bread objective and names no node to go on at");
    const content::QuestObjectiveRow& first = def->objectives[0];
    CHECK(first.guid == kBreadObjective && first.type == "TurnIn" && !first.crate && first.count == 1 && first.items == std::vector<int64_t>({kBread}) && first.sources.size() == 1 &&
              first.sources[0].instance == kBeyamInstance && first.sources[0].node == kBeyamMeet01,
          "the first objective takes one Suspicious Bread to Beyam, his talk starting at Meet01");
    size_t pilfered = def->objectives.size();
    for (size_t i = 0; i < def->objectives.size(); ++i) {
        if (def->objectives[i].guid == kPilferedObjective) pilfered = i;
    }
    CHECK(pilfered < def->objectives.size(), "the quest has the objective the hand-in activates");
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RepCommand* queued_cmd = pc.command("CurrentDialogueInstance.QueuedSubDialogues");
    CHECK(queued_cmd && pc.rpc("ServerRequestItemDelivery"), "the build has the panel queue and the delivery call");
    if (pilfered >= def->objectives.size() || !queued_cmd || !pc.rpc("ServerRequestItemDelivery")) return;
    const uint16_t kQueue = queued_cmd->handle;

    // the character carries three of the bread in one stack (the quest hands out one; three show that the objective takes only what it needs)
    FakeQuestApi api;
    std::vector<svc::InventoryItem> items = kit();
    items.push_back(make_item(Bag, 2, kBread, 300, 3));
    const qs::Guid128 stack{0xA0000000u + 300u, 0x1000u + 300u, 0x2000u + 300u, 300u};
    // ... and two more in the quest bag (where a quest item is kept): a hand-in takes from there too
    items.push_back(make_item(ItemContainer::Quest, 0, kBread, 301, 2));
    const qs::Guid128 quest_bag_stack{0xA0000000u + 301u, 0x1000u + 301u, 0x2000u + 301u, 301u};
    QuestHarness h(api, *data, log_after_start(), cyb_record(items));
    if (world::WorldActor* a = h.fx.world->registry().find(h.talker)) {   // Beyam stands where Sosha Terim does
        a->npc.instance_guid = kBeyamInstance;
        a->npc.dialogue_root = kBeyamRoot;
        a->npc.name = "Cleric Beyam";
    }
    h.play();
    h.run(milliseconds(1500));
    const size_t bag_items_before = h.s->inventory().count(Bag);
    api.queue(kCyb, "give", "RVR_SH_QST_1421_HungryForMore");
    h.commands();
    const qs::QuestInstance* qi = h.s->quest_log().find(kHungryForMore);
    CHECK(qi && qi->objectives.size() == def->objectives.size() && qi->objectives[0].active && !qi->objectives[0].completed, "a GM gave the quest: its first objective, the hand-in, is active");
    if (!qi) return;
    const qs::Guid128 context = qi->guid;
    const int64_t bread = h.s->inventory().count_of(kBread);
    CHECK(bread >= 3, "the character carries the bread");
    // the quest bag's stack of the bread (a quest item) and the item bag's stack lie where they were put; nothing of the quest start moved them or put bread in the item bag
    CHECK(h.s->inventory().at(ItemContainer::Quest, 0) && h.s->inventory().at(ItemContainer::Quest, 0)->item_record_id == kBread && h.s->inventory().at(ItemContainer::Quest, 0)->quantity >= 2 &&
              h.s->inventory().at(Bag, 2) && h.s->inventory().at(Bag, 2)->quantity == 3 && h.s->inventory().count(Bag) == bag_items_before,
          "the bread is in the quest bag (a stack of 2 or more) and in the item bag (a stack of 3), and the quest start put none in a third place");

    // the click: his talk starts where the active hand-in objective names; the lines lead to the hand-in node and the panel is queued on top of it
    ClientDialogue client;
    size_t from = h.got.size();
    h.click();
    auto blocks = pc_blocks_since(h, from);
    CHECK(h.s->talk().open() && h.s->talk().state().shown_node == kBeyamMeet01 && h.s->talk().state().greeting, "the click opens his talk at Meet01, the node the hand-in objective names");
    for (const PcBlock& b : blocks) client.apply(b.state);
    std::vector<PcBlock> last;
    CHECK(walk_to_offer(h, client, last), "three lines lead to the hand-in node and the panel is queued");
    const dl::Talk::Sub sub = h.s->talk().sub().value_or(dl::Talk::Sub{});
    CHECK(sub.type == 3 && sub.quest == kHungryForMore && sub.node == kBeyamTurnIn && sub.pending_next == 0 && sub.objectives == std::vector<int64_t>({kBreadObjective}),
          "the panel is the hand-in panel (3) of Hungry For More at Meet04, listing the bread objective");
    if (!last.empty()) {
        CHECK(has_handle(last, kQueue), "the block that shows the panel carries QueuedSubDialogues");
        const SeenPanel panel = panel_of(last.back());
        CHECK(panel.count == 1 && panel.type == 3 && panel.quest == kHungryForMore && panel.node == kBeyamTurnIn && panel.pending_next == 0, "one ItemTurnIn (3) panel for the quest at the hand-in node");
        CHECK(panel_objective_ids(last.back()) == std::vector<int64_t>({kBreadObjective}), "K1: the panel's ObjectiveIds are the bread objective of the quest");
    }

    // a close at the panel takes nothing and ends the talk; the panel is there again at the next walk
    from = h.got.size();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Close), h.pc_ch);
    CHECK(!h.s->talk().open() && h.s->inventory().count_of(kBread) == bread && has_handle(pc_blocks_since(h, from), kQueue), "a close at the panel ends the talk, takes nothing, and clears the queue");
    h.click();
    CHECK(h.s->talk().open() && walk_to_offer(h, client, last), "the talk and the panel come again");

    // calls that must change nothing: another quest, a stack the character does not carry, one that holds another item, more than the stack holds, an objective the panel does not list, a bag the
    // hand-in does not look in, and a call that delivers nothing
    const auto refused_call = [&](const char* label, BunchWriter call) {
        const size_t refused = h.s->hand_ins_refused();
        const size_t blocks_before = h.got.size();
        h.client_request(std::move(call), h.pc_ch);
        CHECK(h.s->hand_ins_refused() == refused + 1 && h.s->hand_ins() == 0 && h.s->inventory().count_of(kBread) == bread && pc_blocks_since(h, blocks_before).empty() && quest_blocks_since(h, blocks_before).empty() &&
                  h.s->talk().sub().has_value(),
              label);
    };
    refused_call("a delivery for another quest is refused: nothing is taken, the panel stays", delivery_rpc(kRainOfRocks, context, {{kBreadObjective, {{kBread, stack, 1, 3}}}}));
    refused_call("a stack the character does not carry is refused", delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kBread, qs::Guid128{1, 2, 3, 4}, 1, 3}}}}));
    refused_call("an item the objective does not take is refused", delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kRockSack, stack, 1, 3}}}}));
    refused_call("more than the stack holds is refused", delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kBread, stack, 4, 3}}}}));
    refused_call("an objective the panel does not list is refused", delivery_rpc(kHungryForMore, context, {{kPilferedObjective, {{kBread, stack, 1, 3}}}}));
    refused_call("a stack in a bag the hand-in does not look in is refused", delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kBread, stack, 1, 4}}}}));
    refused_call("more than a stack of the quest bag holds is refused", delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kBread, quest_bag_stack, 40, 18}}}}));
    refused_call("a stack named in the item bag that lies in the quest bag is refused", delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kBread, quest_bag_stack, 1, 3}}}}));
    refused_call("a delivery of no item is refused", delivery_rpc(kHungryForMore, context, {{kBreadObjective, {}}}));
    CHECK(h.s->quest_log().find(kHungryForMore)->objectives[0].count == 0, "the objective has counted nothing");

    // the delivery: the two of the quest bag's stack are picked, the objective takes the one it needs, from that stack and no other
    const int32_t quest_stack_before = h.s->inventory().at(ItemContainer::Quest, 0) ? h.s->inventory().at(ItemContainer::Quest, 0)->quantity : 0;
    from = h.got.size();
    h.client_request(delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kBread, quest_bag_stack, 2, 18}}}}), h.pc_ch);
    CHECK(h.s->hand_ins() == 1 && h.s->hand_in_items() == 1 && h.s->inventory().count_of(kBread) == bread - 1, "one bread leaves (the objective takes one; the two it does not need stay)");
    CHECK(h.s->inventory().at(ItemContainer::Quest, 0) && h.s->inventory().at(ItemContainer::Quest, 0)->quantity == quest_stack_before - 1 && h.s->inventory().at(Bag, 2) && h.s->inventory().at(Bag, 2)->quantity == 3,
          "it left the quest bag's stack (one fewer), the stack of the item bag was not touched");
    const qs::QuestInstance* after = h.s->quest_log().find(kHungryForMore);
    CHECK(after && after->objectives[0].completed && !after->objectives[0].active && after->objectives[0].count == 1, "the objective counted it and is done");
    CHECK(after && after->objectives[pilfered].active, "its success activated the next objective (the rations)");
    const auto quests_sent = quest_blocks_since(h, from);
    CHECK(quests_sent.size() >= 1, "the client was told of the quest's change (the quest component's block)");
    const auto talk_sent = pc_blocks_since(h, from);
    CHECK(!h.s->talk().open() && has_handle(talk_sent, kQueue), "the talk ends (the hand-in node names none to go on at) and the queue is cleared");
    for (const PcBlock& b : talk_sent) client.apply(b.state);
    CHECK(client.lines.empty() && client.shown_node == 0, "K3: the talk is cleared on the client");

    // a delivery with no panel open is refused
    {
        const size_t refused = h.s->hand_ins_refused();
        const int64_t have = h.s->inventory().count_of(kBread);
        h.client_request(delivery_rpc(kHungryForMore, context, {{kBreadObjective, {{kBread, stack, 1, 3}}}}), h.pc_ch);
        CHECK(h.s->hand_ins_refused() == refused + 1 && h.s->inventory().count_of(kBread) == have && h.s->hand_ins() == 1, "a delivery while no panel is open is refused");
    }
    h.saved();
    const svc::SavedQuestLog saved = api.log(kCyb);
    CHECK(saved.instances.size() == 1 && saved.instances[0].record_id == kHungryForMore, "the log was saved with the quest");
}

/// The engine alone: the hand-in objectives a talk completes (the optional crest of The Root of the Problem is done at the last node of Eudoxia's talk, there is no hand-in node for it), the
/// talk that starts at the node such an objective names, and the objectives the hand-in refuses.
static void test_quest_hand_in_engine() {
    std::printf("quests: hand-in objectives in the engine (a talk that completes one, the node its talk starts at)\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    constexpr int64_t kRootOfTheProblem = 6064634676114292751ll;
    constexpr int64_t kCrestObjective = 6064634676179763221ll;
    constexpr int64_t kEudoxiaInstance = 6064630378330849304ll;
    constexpr int64_t kDeliverCrest1 = 6064634682362167750ll;
    const qs::QuestBook qb(data->quests);
    const content::QuestRow* def = qb.quest(kRootOfTheProblem);
    size_t crest = def ? def->objectives.size() : 0;
    for (size_t i = 0; def && i < def->objectives.size(); ++i) {
        if (def->objectives[i].guid == kCrestObjective) crest = i;
    }
    CHECK(def && crest < def->objectives.size() && def->objectives[crest].type == "TurnIn" && def->objectives[crest].optional && !def->objectives[crest].crate &&
              def->objectives[crest].sources.size() == 1 && def->objectives[crest].sources[0].instance == kEudoxiaInstance && def->objectives[crest].sources[0].node == kDeliverCrest1,
          "the data: the crest is an optional hand-in objective of The Root of the Problem whose person is Eudoxia, her talk starting at DeliverCrest_1");
    if (!def || crest >= def->objectives.size()) return;

    qs::QuestLog log(7);
    dl::Facts facts;
    dl::Evaluator ev(*data->book, facts);
    std::vector<qs::Effect> effects;
    qs::Engine eng(log, qb, ev, facts, effects, 10.0);
    eng.start(*def, 0);
    const qs::QuestInstance* q = log.find(kRootOfTheProblem);
    CHECK(q && q->objectives.size() == def->objectives.size() && !q->objectives[crest].active, "the quest is taken; the crest objective waits");
    CHECK(qs::dialogue_entry(log, qb, kEudoxiaInstance) == 0, "Eudoxia's talk starts at no node of the crest while it waits");
    content::DialogueActionRow activate;
    activate.action = "ActivateObjective";
    activate.quest = kRootOfTheProblem;
    activate.objective = kCrestObjective;
    eng.dialogue_action(activate);
    q = log.find(kRootOfTheProblem);
    CHECK(q && q->objectives[crest].active && !q->objectives[crest].completed, "the crest objective is active (the crest was found)");
    CHECK(qs::dialogue_entry(log, qb, kEudoxiaInstance) == kDeliverCrest1, "an active hand-in objective names the node Eudoxia's talk starts at");
    CHECK(qs::dialogue_entry(log, qb, kEudoxiaInstance + 1) == 0, "... for her and nobody else");

    // the hand-in call for an objective that is not a hand-in objective, or not active, takes nothing
    content::DialogueActionRow other;
    other.action = "CompleteDialogueObjective";
    other.quest = kRootOfTheProblem;
    other.objective = def->objectives[0].guid;   // the first objective is not a hand-in objective
    CHECK(def->objectives[0].type != "TurnIn" && !eng.dialogue_turn_in(other, true) && eng.turn_in(kRootOfTheProblem, def->objectives[0].guid, 1) == 0, "a talk and a delivery name an objective that is no hand-in: nothing counts");
    CHECK(eng.turn_in(kRootOfTheProblem, kCrestObjective, 0) == 0 && eng.turn_in(kRootOfTheProblem + 1, kCrestObjective, 1) == 0, "no count, or a quest the character does not have: nothing counts");

    // the talk completes it
    content::DialogueActionRow done;
    done.action = "CompleteDialogueObjective";
    done.quest = kRootOfTheProblem;
    done.objective = kCrestObjective;
    CHECK(eng.dialogue_turn_in(done, true), "the node's CompleteDialogueObjective counts for the hand-in objective it names");
    q = log.find(kRootOfTheProblem);
    CHECK(q && q->objectives[crest].completed && !q->objectives[crest].active && q->objectives[crest].count == def->objectives[crest].count, "the crest objective is done");
    CHECK(qs::dialogue_entry(log, qb, kEudoxiaInstance) == 0, "and her talk starts at that node no more");
    CHECK(!eng.dialogue_turn_in(done, true) && eng.turn_in(kRootOfTheProblem, kCrestObjective, 1) == 0, "a done objective counts nothing more");

    // starting a quest: an objective that starts awake starts active and nothing activates it, so its start actions did not run (Hungry For More once gave no Suspicious Bread)
    constexpr int64_t kBreadTable = 6064634776945885185ll;     // RVR_RT_QST_1421_CorruptedBread: the first objective of Hungry For More gives it when it starts
    constexpr int64_t kExtractTable = 6064634676809564264ll;   // the Heartwood Extract: the first objective of The Root of the Problem
    const auto granted_at_start = [&](const qs::QuestBook& book, const content::QuestRow& d) {
        qs::QuestLog l(11);
        std::vector<qs::Effect> fx;
        qs::Engine e(l, book, ev, facts, fx, 30.0);
        e.start(d, 0);
        e.settle();
        std::vector<int64_t> tables;
        for (const qs::Effect& x : fx) {
            if (x.kind == qs::Effect::Kind::GrantTable) tables.insert(tables.end(), x.tables.begin(), x.tables.end());
        }
        return tables;
    };
    const content::QuestRow* hfm = qb.quest(kHungryForMore);
    CHECK(hfm && hfm->start_actions.empty() && !hfm->objectives.empty() && hfm->objectives[0].awake && hfm->objectives[0].on_start.size() == 1 && hfm->objectives[0].on_start[0].action == "GrantItem" &&
              hfm->objectives[0].on_start[0].reward_table == kBreadTable,
          "the data: Hungry For More has no start action of its own; its first objective starts awake and its start action gives the bread's table");
    if (hfm) CHECK(granted_at_start(qb, *hfm) == std::vector<int64_t>({kBreadTable}), "starting Hungry For More gives the bread's table, once");
    {
        const std::vector<int64_t> tables = granted_at_start(qb, *def);
        CHECK(std::count(tables.begin(), tables.end(), kExtractTable) == 1, "starting The Root of the Problem gives its Heartwood Extract, once");
    }
    {   // an objective that starts awake AND is activated by a start action of the quest gives its start action once
        content::QuestData synthetic;
        content::QuestRow row;
        row.guid = 9001;
        row.name = "synthetic";
        content::QuestObjectiveRow o;
        o.guid = 9101;
        o.type = "Interact";
        o.count = 1;
        o.awake = true;
        content::QuestAction give;
        give.action = "GrantItem";
        give.reward_table = 7;
        o.on_start.push_back(give);
        row.objectives.push_back(o);
        content::QuestAction activate_it;
        activate_it.action = "ActivateObjective";
        activate_it.quest = 9001;
        activate_it.objective = 9101;
        row.start_actions.push_back(activate_it);
        synthetic.quests[row.guid] = row;
        const qs::QuestBook book(synthetic);
        const content::QuestRow* r = book.quest(9001);
        CHECK(r && granted_at_start(book, *r) == std::vector<int64_t>({7}), "a start action that activates an objective that started active does not run its start actions twice");
    }
}

void run_area_session_quest_handin_tests() {
    test_quest_hand_in();
    test_quest_hand_in_engine();
}
