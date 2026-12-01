// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_quest_gm_zone_tests.cpp: quest refusals, GM commands
//  and zone-start tests split from quest_session_tests.inc
// ============================================================================
#include "area_session_quest_helpers.h"

// ---- refusals change nothing ----------------------------------------------------------------------------------------------------------------

static void test_quest_refusals() {
    std::printf("quests: refusals change nothing\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    FakeQuestApi api;
    // a character who has the quest already is not offered it, and an Accept that arrives anyway changes nothing
    svc::SavedQuestLog have;
    {
        qs::QuestLog log(7);
        log.start(*qb.quest(kCorruptedMemories), 0.5, 0);
        log.set_variable("WelcomeToVerra", 1);
        have = log.to_saved();
    }
    QuestHarness h(api, *data, have);
    h.play();
    h.run(milliseconds(1500));
    CHECK(h.s->quests_on() && h.s->quest_log().instances().size() == 1, "a character who has the quest joins with it");
    size_t from = h.got.size();
    h.client_request(sub_dialogue_response(repl::SubDialogueResponse::Accept), h.pc_ch);
    CHECK(quest_blocks_since(h, from).empty() && h.s->quest_log().instances().size() == 1 && h.s->quests_taken() == 0, "an Accept with no panel open changes nothing");
    from = h.got.size();
    h.click();
    CHECK(!h.s->talk().open() && pc_blocks_since(h, from).empty(), "the click on Sosha shows no window: the quest is in the log and her own talk has nothing to say");

    // Welcome to Verra cannot be abandoned: its record says so, and the server refuses it too
    const content::QuestRow* welcome = qb.quest(kWelcomeToVerra);
    CHECK(welcome && !welcome->can_abandon && welcome->objectives.size() == 9, "K11: the data says Welcome to Verra cannot be abandoned (9 objectives)");
    api.queue(kCyb, "give", "RVR_FTUE_QST_1400_WelcomeToVerra");
    h.commands();
    const qs::QuestInstance* w = h.s->quest_log().find(kWelcomeToVerra);
    CHECK(w != nullptr, "a GM give puts it in the log whatever its rules say");
    if (w) {
        const qs::Guid128 g = w->guid;
        from = h.got.size();
        const size_t refused = h.s->quests_refused();
        h.client_request(abandon_rpc({g}), h.pc_ch);
        CHECK(h.s->quest_log().find(kWelcomeToVerra) != nullptr && quest_blocks_since(h, from).empty() && h.s->quests_refused() == refused + 1, "K11: an abandon of it is refused by the server, and nothing changes");
        CHECK(h.s->quest_log().variable("WelcomeToVerra") == 1, "its start action set the player variable WelcomeToVerra");
        // a call that names one quest it may drop and one it may not drops the first only
        const qs::QuestInstance* cm = h.s->quest_log().find(kCorruptedMemories);
        from = h.got.size();
        if (cm) h.client_request(abandon_rpc({g, cm->guid}), h.pc_ch);
        CHECK(h.s->quest_log().find(kWelcomeToVerra) != nullptr && h.s->quest_log().find(kCorruptedMemories) == nullptr && quest_blocks_since(h, from).size() == 1, "a call naming both drops only the one that may be abandoned, in one block");
    }
    // the same rules for a quest given again: it is in the log, so it is refused and nothing doubles
    api.queue(kCyb, "give", "RVR_FTUE_QST_1400_WelcomeToVerra");
    from = h.got.size();
    h.commands();
    CHECK(h.s->quest_log().instances().size() == 1 && quest_blocks_since(h, from).empty(), "a second give of a quest in the log changes nothing");
    // a quest that does not exist, a quest that is not in the log, an unknown command
    api.queue(kCyb, "give", "NoSuchQuest");
    api.queue(kCyb, "abandon", "RVR_HAR_QST_1000_CorruptedMemories");
    api.queue(kCyb, "frobnicate", "RVR_HAR_QST_1000_CorruptedMemories");
    from = h.got.size();
    h.commands();
    CHECK(h.s->quest_log().instances().size() == 1 && quest_blocks_since(h, from).empty(), "a quest that is not in the data, a quest that is not in the log and an unknown command change nothing");
    // the client's own debug calls are refused when the world has no GM commands
    from = h.got.size();
    h.client_request(debug_start_rpc(kCorruptedMemories, true), h.pc_ch);
    CHECK(h.s->quest_log().find(kCorruptedMemories) == nullptr && quest_blocks_since(h, from).empty(), "the client's own debug start is refused when GM commands are off");
}

// ---- GM commands, the quest items ------------------------------------------------------------------------------------------------------

static void test_quest_gm() {
    std::printf("quests: the GM's commands, the quest items\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    const qs::QuestBook qb(data->quests);
    FakeQuestApi api;
    std::vector<svc::InventoryItem> items = kit();
    items.push_back(make_item(ItemContainer::Quest, 0, kRockSack, 300, 3));
    QuestHarness h(api, *data, log_after_start(), cyb_record(items), /*gm=*/true);
    h.play();
    h.run(milliseconds(1500));
    const auto sacks = [&] {
        int n = 0;
        for (const svc::InventoryItem& it : h.s->inventory().items()) n += it.item_record_id == kRockSack ? it.quantity : 0;
        return n;
    };
    CHECK(sacks() == 3, "the character carries three Goblin Rock Sacks in the quest bag");
    const content::QuestRow* rootways = qb.quest(kOfTheRootways);
    CHECK(rootways && !rootways->activation.empty(), "Of the Rootways has an activation rule (Welcome to Verra done and a player variable)");
    // give: the rule is bypassed
    size_t from = h.got.size();
    api.queue(kCyb, "give", "RVR_FTUE_QST_1415_OfTheRootways");
    h.commands();
    CHECK(h.s->quest_log().find(kOfTheRootways) != nullptr, "questctl give: Of the Rootways is in the log although its rule does not hold");
    CHECK(quest_blocks_since(h, from).size() == 1, "... and the client got one block");
    // finish: out of the log, counted
    api.queue(kCyb, "finish", "RVR_FTUE_QST_1415_OfTheRootways");
    h.commands();
    CHECK(h.s->quest_log().instances().empty() && h.s->quest_log().completions(kOfTheRootways) == 1, "questctl finish: out of the log, finished once");
    // a finished quest that is not repeatable is refused by the rules, whoever asks
    {
        dl::Facts facts;
        dl::Evaluator ev(*data->book, facts);
        CHECK(h.s->quest_log().can_start(rootways, ev, false) == qs::Create::QuestNotRepeatable && h.s->quest_log().can_start(rootways, ev, true) == qs::Create::QuestNotRepeatable,
              "it is not repeatable: refused by the rules, and a GM bypass skips only the activation rule");
    }
    // set-var, clear
    api.queue(kCyb, "set-var", {}, "PickedSamias", 1);
    h.commands();
    CHECK(h.s->quest_log().variable("PickedSamias") == 1, "questctl set-var PickedSamias 1");
    api.queue(kCyb, "clear");
    h.commands();
    CHECK(h.s->quest_log().completions(kOfTheRootways) == 0 && h.s->quest_log().variable("PickedSamias") == 0, "questctl clear: the finished quests and the variables are forgotten");

    // the client's own debug call
    from = h.got.size();
    h.client_request(debug_start_rpc(kCorruptedMemories, false), h.pc_ch);
    {
        const size_t sent = quest_blocks_since(h, from).size();
        const bool in_log = h.s->quest_log().find(kCorruptedMemories) != nullptr;
        if (!in_log || sent != 1) std::printf("  [info] after the debug start: %zu quest(s) in the log, %zu quest block(s) sent, GM RPCs seen %zu, answered %zu\n", h.s->quest_log().instances().size(), sent, h.s->gm_rpcs_received(), h.s->gm_rpcs_answered());
        CHECK(in_log && sent == 1, "ServerDebugStartQuest takes Corrupted Memories (GM commands on)");
    }
    // Of the Rootways by the debug call with the rules asked: its rule does not hold
    from = h.got.size();
    h.client_request(debug_start_rpc(kOfTheRootways, false), h.pc_ch);
    CHECK(h.s->quest_log().find(kOfTheRootways) == nullptr && quest_blocks_since(h, from).empty(), "ServerDebugStartQuest with the rules asked refuses Of the Rootways: its activation rule does not hold, nothing changes");
    from = h.got.size();
    h.client_request(debug_start_rpc(kOfTheRootways, true), h.pc_ch);
    CHECK(h.s->quest_log().find(kOfTheRootways) != nullptr && quest_blocks_since(h, from).size() == 1, "... and with the rules bypassed it takes it");

    // K5, K7: four quests in one log: every instance and objective guid is unique, and so is every replication id
    api.queue(kCyb, "give", "RVR_FTUE_QST_1400_WelcomeToVerra");
    api.queue(kCyb, "give", "CSQ_RVR_0031_ROR_RainOfRocks");
    from = h.got.size();
    h.commands();
    {
        std::set<std::string> guids;
        size_t expected = 0;
        for (const qs::QuestInstance& q : h.s->quest_log().instances()) {
            guids.insert(q.guid.hex());
            ++expected;
            for (const qs::ObjectiveState& o : q.objectives) { guids.insert(o.guid.hex()); ++expected; }
        }
        CHECK(h.s->quest_log().instances().size() == 4 && guids.size() == expected, "K5: four quests in the log, every instance and objective guid different");
        std::set<int32_t> cache_ids, vars_ids;   // (each array counts its ids on its own)
        for (const qs::QuestInstance& q : h.s->quest_log().instances()) { cache_ids.insert(q.cache_id); vars_ids.insert(q.vars_id); }
        CHECK(cache_ids.size() == 4 && vars_ids.size() == 4 && cache_ids.count(repl::kIndexNone) == 0 && vars_ids.count(repl::kIndexNone) == 0, "K7: every item of each array has a replication id of its own");
    }

    // K11: an abandon takes the quest's items: the quest bag loses the sacks, the client is told, the saved inventory has none
    const qs::QuestInstance* rain = h.s->quest_log().find(kRainOfRocks);
    CHECK(rain != nullptr, "Rain of Rocks is in the log");
    if (rain) {
        const qs::Guid128 g = rain->guid;
        from = h.got.size();
        h.client_request(abandon_rpc({g}), h.pc_ch);
        CHECK(h.s->quest_log().find(kRainOfRocks) == nullptr && sacks() == 0, "K11: the abandon took the quest out of the log, and the sacks out of the quest bag");
        size_t removes = 0;
        for (const repl::RpcCall& c : pc_calls_since(h, from)) {
            if (!c.rpc || std::string(c.rpc->name) != "ClientReceiveStorageEvent") continue;
            const auto ev = repl::parse_storage_event(c);
            removes += (ev && ev->type == static_cast<uint8_t>(repl::StorageEventType::Remove) && static_cast<int64_t>(ev->item.record_id) == kRockSack) ? 1 : 0;
        }
        CHECK(removes == 1, "K11: the client was told with one Remove event for the sacks");
    }
    h.end();
    bool saved_has_sacks = false;
    for (const auto& inv : h.sink.inventories) {
        for (const svc::InventoryItem& it : inv) saved_has_sacks = saved_has_sacks || it.item_record_id == kRockSack;
    }
    CHECK(!h.sink.inventories.empty() && !saved_has_sacks, "K11: the inventory handed to the saver when the session ended has no sacks");
    CHECK(api.log(kCyb).instances.size() == 3, "the saved log holds the three quests that are left");
}

// ---- the zone that starts a quest ----------------------------------------------------------------------------------------------------

/// The dialogue conditions' view of a log: its variables and quest states.
struct LogFacts : dl::Facts {
    const qs::QuestLog& log;
    explicit LogFacts(const qs::QuestLog& l) : log(l) {}
    int64_t player_variable(const std::string& n) const override { return log.variable(n); }
    std::optional<int64_t> quest_count(int64_t quest, const std::string& query) const override { return log.quest_count(quest, query); }
};

static void test_quest_zone() {
    std::printf("quests: the starting area starts Welcome to Verra\n");
    std::string why;
    const auto data = quest_test_data(why);
    if (!data) { std::printf("  [skip] SKIP: %s\n", why.c_str()); return; }
    CHECK(world::zoi_at(kStartingAreaX, kStartingAreaY) == static_cast<uint64_t>(kStartingAreaZoi), "the test spot is inside the zone that starts Welcome to Verra");
    CHECK(world::zoi_at(bootstrap::kDefaultSpawn.x, bootstrap::kDefaultSpawn.y) == static_cast<uint64_t>(kStartingAreaZoi), "so is the default spawn, where a new character starts");
    CHECK(world::zoi_at(kJoevaX, kJoevaY) != static_cast<uint64_t>(kStartingAreaZoi), "Joeva is not");
    const qs::QuestBook qb(data->quests);
    CHECK(qb.zone_quests(kStartingAreaZoi) == std::vector<int64_t>({kWelcomeToVerra}), "the data lists Welcome to Verra as the zone's quest");
    const content::QuestRow* welcome = qb.quest(kWelcomeToVerra);
    FakeQuestApi api;
    // a character who stands elsewhere gets nothing
    {
        svc::Character in_joeva = cyb_record();
        in_joeva.has_position = true;
        in_joeva.position = {kJoevaX, kJoevaY, bootstrap::kDefaultSpawn.z, 0.0f};
        QuestHarness h(api, *data, svc::SavedQuestLog{}, in_joeva);
        h.play();
        h.run(milliseconds(3500));
        CHECK(h.s->quest_log().instances().empty() && h.s->quests_taken() == 0, "a character outside the zone gets no quest");
    }
    // a character who has been through it (the variable is set) gets nothing either
    {
        QuestHarness h(api, *data, log_after_start());
        h.play();
        h.run(milliseconds(3500));
        CHECK(h.s->quest_log().instances().empty() && h.s->quests_taken() == 0, "a character in the zone whose variable is set gets no quest: it starts once");
    }
    // a new character, at the default spawn, gets the quest within a second of the phase-in, and only once
    QuestHarness h(api, *data, svc::SavedQuestLog{});
    h.play();
    h.run(milliseconds(3500));
    const qs::QuestInstance* w = h.s->quest_log().find(kWelcomeToVerra);
    CHECK(w != nullptr && welcome != nullptr, "a new character standing in the zone got Welcome to Verra");
    if (!w || !welcome) return;
    CHECK(h.s->quest_log().variable("WelcomeToVerra") == 1 && w->objectives.size() == 9 && h.s->quests_taken() == 1, "its start action set WelcomeToVerra, and all nine objectives are in the instance");
    h.run(milliseconds(3000));
    CHECK(h.s->quest_log().instances().size() == 1 && h.s->quests_taken() == 1, "the zone starts it once, not every second");
    const auto blocks = quest_blocks_since(h, 0);
    bool sent = false;
    for (const QuestBlock& b : blocks) {
        for (const SeenQuest& q : quests_in(b)) {
            sent = sent || (q.record == kWelcomeToVerra && q.objectives.size() == 9 && q.variables.size() == 4 + 7 * 9);
        }
    }
    CHECK(sent, "the client was sent it, with its nine objectives and sixty-seven variables");
    h.saved();
    CHECK(api.log(kCyb).instances.size() == 1 && api.log(kCyb).variables.size() == 1, "the quest and the variable were saved");
    // a GM abandon takes it out (the player cannot); its rule says once, so it is not offered again
    api.queue(kCyb, "abandon", "RVR_FTUE_QST_1400_WelcomeToVerra");
    h.commands();
    h.run(milliseconds(3000));
    CHECK(h.s->quest_log().instances().empty() && h.s->quests_taken() == 1, "a GM abandon takes it out, and the zone does not start it again");
    LogFacts facts(h.s->quest_log());
    dl::Evaluator ev(*data->book, facts);
    CHECK(h.s->quest_log().can_start(welcome, ev, false) == qs::Create::FailedActivationRules && h.s->quest_log().can_start(welcome, ev, true) == qs::Create::Ok,
          "the rule refuses it now (the variable is set); a GM start skips the rule");
}

void run_area_session_quest_gm_zone_tests() {
    test_quest_refusals();
    test_quest_gm();
    test_quest_zone();
}
