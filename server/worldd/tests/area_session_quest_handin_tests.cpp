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

// ---- quests from items ------------------------------------------------------------------------------------------------------------------------

constexpr int64_t kNote = 6064631504639492099ll;          // Item_CSQ_0050_PoorlyWrittenNote: its use offers kBurntEnds (the Bandit Messenger drops it)
constexpr int64_t kBurntEnds = 6064634349883298259ll;     // zLegacy_CSQ_RVR_0050_BurntEnds
constexpr int64_t kSamiaInit = 6064632706491547653ll;     // Item_Quest_RVR_Samia_OFF_Init: its use offers kSamiaQuest
constexpr int64_t kSamiaQuest = 6064634349883364889ll;    // zLegacy_SQ_RVR_Samias_OFF_GoTo_Sabah
constexpr int64_t kKennelCollar = 6064631516804153344ll;  // CSQ_ITM_0067_TWW_KennelCollar: an OfferQuest item whose quest is disabled
constexpr int64_t kNcsNote = 6064633781038612480ll;       // NCS_Item_Quest_RVR_0050_BurntEnds_PoorlyWrittenNote
constexpr int64_t kNcsBurntEnds = 6064633781050998785ll;  // RVR_CRIT_QST_BurntEnds_0050_V2
constexpr int64_t kTestTreasureMap = 6064632580934336514ll;   // Test_TreasureMap: its record lists two quests, the first is the offer
constexpr int64_t kTestTreasureHunter = 6064633768110653444ll;

std::vector<repl::RpcCall> test_mailbox_pawn_calls_since(const Harness& h, size_t from);   // (area_session_market_sales_helpers.cpp: the pawn channel's calls)

/// ServerItemUsed as the retail client sends it: the storage (18 the quest bag, 3 the item bag), the slot and the instance the player used.
static BunchWriter item_use_rpc(int storage, int slot, uint32_t n) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerItemUsed");
    if (!rpc) return BunchWriter();
    const auto g = items::guid_of(guid_n(n));
    const repl::GuidValue gv = g ? *g : repl::GuidValue{};
    repl::RpcParams p;
    repl::set_rpc_param(*rpc, p, "Storage", repl::Value::u64(static_cast<uint64_t>(storage)));
    repl::set_rpc_param(*rpc, p, "Slot", repl::Value::i64(slot));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.A", repl::Value::i64(static_cast<int32_t>(gv.a)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.B", repl::Value::i64(static_cast<int32_t>(gv.b)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.C", repl::Value::i64(static_cast<int32_t>(gv.c)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.D", repl::Value::i64(static_cast<int32_t>(gv.d)));
    repl::set_rpc_param(*rpc, p, "RequestedEquipSlot", repl::Value::i64(static_cast<int32_t>(0xFFFFFFFFu)));
    return actor_rpc(pawn, "ServerItemUsed", p);
}

/// The client's destroy of a stack of the item bag: the Remove event naming the bag, the slot and the instance.
static BunchWriter destroy_rpc(Harness& h, int slot, int count, uint32_t n, int64_t record) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    if (!rpc) return BunchWriter();
    const auto g = items::guid_of(guid_n(n));
    const repl::GuidValue gv = g ? *g : repl::GuidValue{};
    repl::ItemStorageEvent ev;
    ev.type = static_cast<uint8_t>(repl::StorageEventType::Remove);
    ev.item.has_item = true;
    ev.item.record_id = static_cast<uint64_t>(record);
    ev.item.quantity = static_cast<uint32_t>(count);
    ev.item.quality = 1;
    ev.item.guid = gv;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    repl::StorageEventContainer target;
    target.object = h.s->bootstrap().setup().guids.backpack;
    target.slots.push_back({slot, count, gv});
    ev.targets.push_back(target);
    ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
    const auto params = repl::storage_event_params(*rpc, ev);
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

/// The window's close as the retail client sends it after an offer: ResponseType 3 (ActionWindow), WindowType 4.
static BunchWriter action_window_close() {
    repl::DialogueResponse r;
    r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::ActionWindow);
    r.window_type = 4;
    r.node_type_id = repl::kDialogueNodeTypeId;
    return dialogue_choice(r);
}

/// How many storage events since `from` name an item record, and how many storage payloads (the resync after a refused request) went to the client.
static size_t storage_events_of(const Harness& h, size_t from, int64_t record) {
    size_t n = 0;
    for (const repl::RpcCall& c : pc_calls_since(h, from)) {
        if (!c.rpc || std::string(c.rpc->name) != "ClientReceiveStorageEvent") continue;
        const auto ev = repl::parse_storage_event(c);
        n += (ev && static_cast<int64_t>(ev->item.record_id) == record) ? 1 : 0;
    }
    return n;
}
static size_t storage_payloads_since(const Harness& h, size_t from) {
    size_t n = 0;
    for (const repl::RpcCall& c : test_mailbox_pawn_calls_since(h, from)) n += (c.rpc && std::string(c.rpc->name) == "ClientReceiveStoragePayload") ? 1 : 0;
    return n;
}

/// The objectives a quest starts with: the ones that are awake or that a start action activates.
static std::vector<int64_t> starting_objectives_of(const content::QuestRow& def) {
    std::vector<int64_t> out;
    for (const content::QuestObjectiveRow& o : def.objectives) {
        bool starts = o.awake;
        for (const content::QuestStartAction& a : def.start_actions) starts = starts || (a.action == "ActivateObjective" && a.objective == o.guid);
        if (starts) out.push_back(o.guid);
    }
    return out;
}

/// What a block says of the dialogue's source (CurrentDialogueInstance.SourceHandle): whether it carries the type, the item and the object, and their values.
struct SeenSource {
    bool                type_sent = false, item_sent = false, object_sent = false;
    int64_t             type = -1;
    repl::ItemInstance  item;
};

static SeenSource source_of(const PcBlock& b) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    SeenSource out;
    if (const schema::RepCommand* c = pc.command("CurrentDialogueInstance.SourceHandle.SourceType")) {
        if (const repl::Value* v = b.state.get(c->handle)) {
            out.type_sent = true;
            if (const auto* u = v->get_if<uint64_t>()) out.type = static_cast<int64_t>(*u);
            else if (const auto* i = v->get_if<int64_t>()) out.type = *i;
        }
    }
    if (const schema::RepCommand* c = pc.command("CurrentDialogueInstance.SourceHandle.ItemSource")) {
        if (const repl::Value* v = b.state.get(c->handle)) {
            out.item_sent = true;
            if (const auto* it = v->get_if<repl::ItemInstance>()) out.item = *it;
        }
    }
    if (const schema::RepCommand* c = pc.command("CurrentDialogueInstance.SourceHandle.ObjectSource")) out.object_sent = b.state.get(c->handle) != nullptr;
    return out;
}

/// Whether the queued panel's element in a block carries the ObjectiveIds list (retail's item offer does not write it).
static bool panel_has_objective_ids(const PcBlock& b) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RepCommand* array = pc.command("CurrentDialogueInstance.QueuedSubDialogues");
    const repl::Value* v = array ? b.state.get(array->handle) : nullptr;
    const auto* list = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!list || list->elements.size() != 1) return false;
    return value_at(pc.elements(*array), list->elements[0], "QueuedSubDialogues.ObjectiveIds") != nullptr;
}

/// The last block of `blocks` that carries the queued panel (null: none does).
static const PcBlock* panel_block(const std::vector<PcBlock>& blocks, uint16_t queue_handle) {
    for (size_t i = blocks.size(); i-- > 0;) {
        for (const uint16_t x : blocks[i].handles) {
            if (x == queue_handle) return &blocks[i];
        }
    }
    return nullptr;
}

static void test_item_offer_content() {
    std::printf("quests from items: the content.db's link from an item to the quest its use offers\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    CHECK(data->quests.item_offers.size() == 32, "the content.db links 32 items (the OfferQuest items) to a quest each");
    CHECK(qb.item_offer(kNote) == kBurntEnds, "the Poorly Written Note names zLegacy_CSQ_RVR_0050_BurntEnds");
    CHECK(qb.item_offer(kNcsNote) == kNcsBurntEnds && qb.item_offer(kSamiaInit) == kSamiaQuest, "its NCS twin and the Samia item name theirs");
    CHECK(qb.item_offer(kTestTreasureMap) == kTestTreasureHunter, "an item whose record lists two quests offers the first");
    CHECK(qb.item_offer(kBread) == 0 && qb.item_offer(0) == 0, "an item that offers no quest has none (the Suspicious Bread, no item)");
    size_t missing = 0, disabled = 0;
    std::set<int64_t> distinct;
    for (const auto& [item, quest] : data->quests.item_offers) {
        const content::QuestRow* def = qb.quest(quest);
        missing += def ? 0 : 1;
        disabled += def && def->disabled ? 1 : 0;
        distinct.insert(quest);
    }
    CHECK(missing == 0 && disabled == 3 && distinct.size() == 25, "every quest is in the data; 3 of the items name a disabled quest; the 32 items name 25 quests");
    const content::QuestRow* collar = qb.quest(qb.item_offer(kKennelCollar));
    CHECK(collar && collar->disabled, "the Kennel Collar's quest is a disabled one");
}

static void test_item_quest_offer() {
    std::printf("quests from items: using the Poorly Written Note opens the offer window, the item stays\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    const content::QuestRow* def = qb.quest(kBurntEnds);
    const content::QuestRow* samia = qb.quest(kSamiaQuest);
    CHECK(def && !def->disabled && !def->repeatable && def->activation.empty() && samia && !samia->disabled && !samia->repeatable,
          "the data: the quests the Note and the Samia item offer are enabled, not repeatable and have no rule of their own");
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RepCommand* queued_cmd = pc.command("CurrentDialogueInstance.QueuedSubDialogues");
    CHECK(queued_cmd != nullptr, "the build has the panel queue");
    if (!def || !samia || !queued_cmd) return;
    const uint16_t kQueue = queued_cmd->handle;
    const std::vector<int64_t> starting = starting_objectives_of(*def);
    CHECK(!starting.empty(), "the quest starts with at least one objective");

    // the character carries the Note in the quest bag (where the game keeps it: the use comes with storage 18), a Kennel Collar whose quest is disabled, and Samia items in the item bag
    FakeQuestApi api;
    std::vector<svc::InventoryItem> items = kit();
    items.push_back(make_item(ItemContainer::Quest, 0, kNote, 310, 2));
    items.push_back(make_item(ItemContainer::Quest, 1, kKennelCollar, 314));
    items.push_back(make_item(Bag, 5, kSamiaInit, 312));
    items.push_back(make_item(Bag, 6, kSamiaInit, 313));
    QuestHarness h(api, *data, log_after_start(), cyb_record(items));
    h.play();
    h.run(milliseconds(1500));
    const auto note_stays = [&]() {
        const svc::InventoryItem* n = h.s->inventory().at(ItemContainer::Quest, 0);
        return n && n->item_record_id == kNote && n->instance_guid == guid_n(310) && n->quantity == 2;
    };
    CHECK(note_stays() && !h.s->talk().open() && h.s->quest_log().find(kBurntEnds) == nullptr, "the Note is in the quest bag, no conversation is open and the quest is not in the log");

    // the use: an NPC-less conversation with one QuestAccept panel for the quest, and nothing happens to the item
    size_t from = h.got.size();
    h.client_request(item_use_rpc(18, 0, 310), h.pawn_ch);
    auto blocks = pc_blocks_since(h, from);
    CHECK(h.s->talk().open() && h.s->talk().item_offer() && h.s->talk().sub() && h.s->talk().sub()->quest == kBurntEnds && h.s->talk().sub()->type == 2,
          "the use opens a conversation with no NPC whose one panel is the offer of the Note's quest");
    CHECK(!blocks.empty() && has_handle(blocks, kQueue), "the PlayerController's CurrentDialogueInstance carries the queued panel");
    if (!blocks.empty()) {
        const SeenPanel panel = panel_of(blocks.back());
        CHECK(panel.count == 1 && panel.type == 2 && panel.quest == kBurntEnds && panel.preview_quest == kBurntEnds && panel.node == 0 && panel.pending_next == 0,
              "one QuestAccept (2) entry names the quest in QuestId and QuestPreview.QuestId, with no node");
        CHECK(panel.initial == starting, "the panel's InitialObjectives are the objectives the quest starts with (modelled: the retail rule for more than one is not recorded)");
    }
    const PcBlock* offer_block = panel_block(blocks, kQueue);
    CHECK(offer_block != nullptr && !panel_has_objective_ids(*offer_block), "the item's panel carries no ObjectiveIds (retail's does not)");
    if (offer_block) {
        const SeenSource src = source_of(*offer_block);
        const auto note_guid = items::guid_of(guid_n(310));
        CHECK(src.type_sent && src.type == 1, "the offer carries SourceHandle.SourceType 1 (an item)");
        CHECK(src.item_sent && src.item.has_item && static_cast<int64_t>(src.item.record_id) == kNote && note_guid && src.item.guid == *note_guid && src.item.quantity == 2,
              "... and SourceHandle.ItemSource: the used Note, by its record, its instance guid and its quantity");
        CHECK(!src.object_sent, "... and no ObjectSource: an item offer has no world actor");
    }
    CHECK(h.s->quest_log().find(kBurntEnds) == nullptr && h.s->uses_applied() == 1 && h.s->uses_refused() == 0, "the use is counted as applied, and starts nothing by itself");
    CHECK(note_stays() && storage_events_of(h, from, kNote) == 0 && storage_payloads_since(h, from) == 0, "the Note stays: no storage event for it, no resync");

    // a second use while the window is open is refused; the storage is told again, the window and the item stay
    h.run(milliseconds(2100));
    from = h.got.size();
    size_t refused = h.s->uses_refused();
    h.client_request(item_use_rpc(18, 0, 310), h.pawn_ch);
    CHECK(h.s->uses_refused() == refused + 1 && h.s->talk().item_offer() && !has_handle(pc_blocks_since(h, from), kQueue) && storage_payloads_since(h, from) >= 1 && note_stays(),
          "a use while the window is open is refused: no second panel, the storage told again, the window and the item as they were");

    // a choice of the NPC kind is no answer to the panel: refused, the window stays
    from = h.got.size();
    refused = h.s->dialogue_refused();
    h.client_request(dialogue_choice(choice_of(1, 0)), h.pc_ch);
    CHECK(h.s->dialogue_refused() == refused + 1 && h.s->talk().item_offer() && pc_blocks_since(h, from).empty(), "a line of a node chosen in the item's window is refused and the window stays");

    // Decline: nothing starts, the window clears, the item stays; the item can be used again
    from = h.got.size();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Decline), h.pc_ch);
    CHECK(!h.s->talk().open() && h.s->quest_log().find(kBurntEnds) == nullptr && h.s->quests_taken() == 0 && has_handle(pc_blocks_since(h, from), kQueue) && quest_blocks_since(h, from).empty(),
          "a Decline starts nothing and clears the window and its queue");
    CHECK(note_stays() && storage_events_of(h, from, kNote) == 0, "the Note stays after a Decline");
    {
        const std::vector<PcBlock> cleared = pc_blocks_since(h, from);
        const PcBlock* clear_block = panel_block(cleared, kQueue);
        const SeenSource gone = clear_block ? source_of(*clear_block) : SeenSource{};
        CHECK(gone.type_sent && gone.type == 0 && gone.item_sent && !gone.item.has_item, "the clear takes the item source away too: SourceType back to 0 and an empty ItemSource");
    }
    h.run(milliseconds(300));

    // Close, and the window close the retail client sends (ActionWindow): nothing starts either
    h.client_request(item_use_rpc(18, 0, 310), h.pawn_ch);
    CHECK(h.s->talk().item_offer(), "the Note offers its quest again after a Decline");
    from = h.got.size();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Close), h.pc_ch);
    CHECK(!h.s->talk().open() && h.s->quests_taken() == 0 && has_handle(pc_blocks_since(h, from), kQueue), "a Close ends the window and starts nothing");
    h.run(milliseconds(300));
    h.client_request(item_use_rpc(18, 0, 310), h.pawn_ch);
    CHECK(h.s->talk().item_offer(), "the window is open once more");
    from = h.got.size();
    h.client_request(action_window_close(), h.pc_ch);
    CHECK(!h.s->talk().open() && h.s->quests_taken() == 0 && has_handle(pc_blocks_since(h, from), kQueue) && note_stays(), "the window close of the retail client (ActionWindow) ends it and starts nothing");
    h.run(milliseconds(300));

    // an Accept with no conversation open is refused and changes nothing
    from = h.got.size();
    refused = h.s->dialogue_refused();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Accept), h.pc_ch);
    CHECK(h.s->dialogue_refused() == refused + 1 && h.s->quests_taken() == 0 && h.s->quest_log().find(kBurntEnds) == nullptr && quest_blocks_since(h, from).empty() && pc_blocks_since(h, from).empty(),
          "an Accept with no conversation open starts nothing and sends nothing");

    // Accept: the quest starts, the Journal is told, the window clears, and the Note stays
    h.client_request(item_use_rpc(18, 0, 310), h.pawn_ch);
    CHECK(h.s->talk().item_offer(), "the window is open for the Accept");
    from = h.got.size();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Accept), h.pc_ch);
    const qs::QuestInstance* taken = h.s->quest_log().find(kBurntEnds);
    CHECK(taken && h.s->quests_taken() == 1 && !h.s->talk().open(), "an Accept starts the quest and ends the conversation");
    CHECK(!quest_blocks_since(h, from).empty(), "the client was told of the new quest (the Journal)");
    CHECK(has_handle(pc_blocks_since(h, from), kQueue), "the queued panel is cleared");
    CHECK(note_stays() && storage_events_of(h, from, kNote) == 0, "the Note stays in the quest bag, no storage event names it");
    // the retail client closes its window after the Accept: nothing is open, nothing changes
    from = h.got.size();
    h.client_request(action_window_close(), h.pc_ch);
    CHECK(h.s->quests_taken() == 1 && pc_blocks_since(h, from).empty() && !h.s->talk().open(), "the window close that follows the Accept changes nothing");
    // a second Accept (a double click) is refused: the quest is not taken twice
    from = h.got.size();
    refused = h.s->dialogue_refused();
    const size_t log_size = h.s->quest_log().instances().size();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Accept), h.pc_ch);
    CHECK(h.s->dialogue_refused() == refused + 1 && h.s->quests_taken() == 1 && h.s->quest_log().instances().size() == log_size && quest_blocks_since(h, from).empty(),
          "a second Accept is refused (the log has the quest once)");
    h.saved();
    {
        const svc::SavedQuestLog saved = api.log(kCyb);
        bool has = false;
        for (const auto& q : saved.instances) has = has || q.record_id == kBurntEnds;
        CHECK(has, "the saved log holds the quest the item offered");
    }

    // a use while the quest is in the log is refused: no window, the storage told again
    h.run(milliseconds(2100));
    from = h.got.size();
    refused = h.s->uses_refused();
    h.client_request(item_use_rpc(18, 0, 310), h.pawn_ch);
    CHECK(h.s->uses_refused() == refused + 1 && !h.s->talk().open() && !has_handle(pc_blocks_since(h, from), kQueue) && storage_payloads_since(h, from) >= 1 && note_stays(),
          "a use while the quest is active is refused: no window, the storage told again, the Note stays");
    // ... and so is a use after the quest is done (it is not repeatable)
    api.queue(kCyb, "finish", "zLegacy_CSQ_RVR_0050_BurntEnds");
    h.commands();
    CHECK(h.s->quest_log().find(kBurntEnds) == nullptr && h.s->quest_log().completions(kBurntEnds) >= 1, "a GM finished the quest: it is done");
    h.run(milliseconds(2100));
    from = h.got.size();
    refused = h.s->uses_refused();
    h.client_request(item_use_rpc(18, 0, 310), h.pawn_ch);
    CHECK(h.s->uses_refused() == refused + 1 && !h.s->talk().open() && !has_handle(pc_blocks_since(h, from), kQueue) && note_stays(), "a use after the quest is done is refused: it is not repeatable");

    // an item whose quest is disabled is refused
    h.run(milliseconds(2100));
    from = h.got.size();
    refused = h.s->uses_refused();
    h.client_request(item_use_rpc(18, 1, 314), h.pawn_ch);
    CHECK(h.s->uses_refused() == refused + 1 && !h.s->talk().open() && !has_handle(pc_blocks_since(h, from), kQueue) && storage_payloads_since(h, from) >= 1 &&
              h.s->inventory().at(ItemContainer::Quest, 1) && h.s->inventory().at(ItemContainer::Quest, 1)->item_record_id == kKennelCollar,
          "a use of an item whose quest is disabled is refused: no window, the storage told again, the item stays");

    // the item bag: the Samia item offers its quest from slot 5; the item leaves the bag before the Accept: refused, the window closes, nothing starts
    h.run(milliseconds(2100));
    from = h.got.size();
    h.client_request(item_use_rpc(3, 5, 312), h.pawn_ch);
    CHECK(h.s->talk().item_offer() && h.s->talk().sub() && h.s->talk().sub()->quest == kSamiaQuest && has_handle(pc_blocks_since(h, from), kQueue) && h.s->inventory().at(Bag, 5),
          "the use of an item of the item bag opens its offer too, and the item stays");
    // the destroy and the Accept arrive in one datagram, so that no tick closes the window between them
    from = h.got.size();
    refused = h.s->quests_refused();
    h.client_sends({h.client.actor(h.pc_ch, destroy_rpc(h, 5, 1, 312, kSamiaInit), true), h.client.actor(h.pc_ch, sub_dialogue_response(repl::SubDialogueResponse::Accept), true)});
    h.settle();
    CHECK(h.s->inventory().at(Bag, 5) == nullptr, "the item was destroyed");
    CHECK(h.s->quest_log().find(kSamiaQuest) == nullptr && h.s->quests_refused() == refused + 1 && !h.s->talk().open() && has_handle(pc_blocks_since(h, from), kQueue),
          "an Accept after the item left the bag is refused: the quest is not taken and the window closes");
    // ... and the window of an item that leaves is closed by the server at its next tick
    h.run(milliseconds(300));
    h.client_request(item_use_rpc(3, 6, 313), h.pawn_ch);
    CHECK(h.s->talk().item_offer(), "the second Samia item opens the window");
    from = h.got.size();
    h.client_request(destroy_rpc(h, 6, 1, 313, kSamiaInit), h.pc_ch);   // (the request settles the ticks that follow it)
    CHECK(h.s->inventory().at(Bag, 6) == nullptr && !h.s->talk().open() && has_handle(pc_blocks_since(h, from), kQueue), "the server closes the window of an item that left the bag");
    from = h.got.size();
    refused = h.s->dialogue_refused();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Accept), h.pc_ch);
    CHECK(h.s->dialogue_refused() == refused + 1 && h.s->quest_log().find(kSamiaQuest) == nullptr && quest_blocks_since(h, from).empty(), "the Accept that comes after is refused");

    // the NPC's offer is unchanged: Sosha offers Corrupted Memories at her click, and an Accept takes it
    ClientDialogue client;
    std::vector<PcBlock> last;
    from = h.got.size();
    h.click();
    for (const PcBlock& b : pc_blocks_since(h, from)) client.apply(b.state);
    CHECK(h.s->talk().open() && !h.s->talk().item_offer(), "the click on Sosha opens her talk, not an item's window");
    bool npc_source_quiet = true;   // an NPC's talk writes no SourceType and no ItemSource (the item offers before it left both at their defaults)
    for (const PcBlock& b : pc_blocks_since(h, from)) {
        const SeenSource s = source_of(b);
        npc_source_quiet = npc_source_quiet && !s.type_sent && !s.item_sent;
    }
    CHECK(walk_to_offer(h, client, last) && h.s->talk().sub() && h.s->talk().sub()->quest == kCorruptedMemories, "her lines lead to the offer of Corrupted Memories");
    for (const PcBlock& b : last) {
        const SeenSource s = source_of(b);
        npc_source_quiet = npc_source_quiet && !s.type_sent && !s.item_sent;
    }
    const PcBlock* npc_offer = panel_block(last, kQueue);
    CHECK(npc_source_quiet && npc_offer != nullptr && panel_has_objective_ids(*npc_offer), "the NPC's offer is written as before: no SourceType and no ItemSource, and the panel keeps its ObjectiveIds list");
    const size_t taken_before = h.s->quests_taken();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Accept), h.pc_ch);
    CHECK(h.s->quest_log().find(kCorruptedMemories) != nullptr && h.s->quests_taken() == taken_before + 1 && !h.s->talk().open(), "an Accept of the NPC's offer takes the quest and ends the talk, as before");
}

void run_area_session_quest_handin_tests() {
    test_quest_hand_in();
    test_quest_hand_in_engine();
    test_item_offer_content();
    test_item_quest_offer();
}
