// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_talents_tests.cpp: D1 stage 2 talents, action bar, weapon swap and regeneration tests
// ============================================================================
#include "items_session_fixture.h"

static void test_d1s2_join() {
    std::printf("plan D1, stage 2: the join lists the character's trees, abilities and bar\n");
    Harness h(record_with_scrolls());
    CHECK(h.mirror.unreadable == 0, "everything the server sent reads");
    const std::vector<int64_t> captured = bs::captured_bard_known_abilities();
    const auto records = bs::captured_bard_records_to_load();
    CHECK(h.s->known_abilities() == captured && h.mirror.known == captured, "a level-1 Bard's KnownAbilities are the captured Bard's, in the session and on the client");
    // the records: the captured 58 and, after the Book's combo, the combo of the two-hander this record carries in its bag (kit weapons only in the capture)
    std::vector<int64_t> expected_records;
    for (size_t i = 0; i < records.size(); ++i) {
        expected_records.push_back(records[i].guid);
        if (i == 12) expected_records.push_back(6064630480735371270ll);   // Gear_Weapon_Sword_2H_Starter's combo, carried in the bag
    }
    if (h.s->record_abilities() != expected_records || h.mirror.records != expected_records) {
        std::printf("    session %zu, client %zu, expected %zu\n", h.s->record_abilities().size(), h.mirror.records.size(), expected_records.size());
        for (size_t i = 0; i < expected_records.size(); ++i) {
            const int64_t a = i < h.s->record_abilities().size() ? h.s->record_abilities()[i] : 0, b = i < h.mirror.records.size() ? h.mirror.records[i] : 0;
            if (a != expected_records[i] || b != expected_records[i]) {
                std::printf("    first difference at %zu: session %lld, client %lld, expected %lld\n", i, static_cast<long long>(a), static_cast<long long>(b),
                            static_cast<long long>(expected_records[i]));
                break;
            }
        }
    }
    CHECK(h.s->record_abilities() == expected_records && h.mirror.records == expected_records && records.size() == 58,
          "...and the records the captured 58 with the bag's two-hander's combo after the Book's (as the retail character's carried weapons: after the combo, before the tail)");
    const int64_t bard = tree_guid(h, "Bard");
    CHECK(client_list(h, bard) == std::vector<int64_t>{rank_named(h, "Bard", "Bard_Rhetoric")}, "the XPTracker lists the Bard tree with its one auto-granted rank (Rhetoric)");
    size_t professions = 0;
    for (const char* name : {"Mining", "Herbalism", "Lumberjacking", "Hunting", "Fishing"}) professions += client_list(h, tree_guid(h, name)).size();
    CHECK(professions == 9 && client_list(h, content::kGuidUniversalTree).empty(), "...and the gathering trees' nine ranks (1, 1, 1, 3 and 3), no Universal rank at level 1");
    CHECK(h.s->talents() && h.s->talents()->purchased().empty(), "nothing is bought");
    // the bar: the default is the captured bar
    const auto cap = captured_default_payload();
    CHECK(cap && !cap->auto_granted && cap->slots.size() == 5, "(the captured default bar decodes: five slots)");
    if (cap && h.s->action_bar().slots() != sorted_slots(cap->slots)) {
        const auto describe = [](const std::vector<repl::ActionbarSlot>& slots, const char* who) {
            for (const repl::ActionbarSlot& x : slots) {
                std::printf("    %s: bank %d slot %d type %u instigator %u ability %lld rank %lld pet %lld item %lld combo %u\n", who, x.bank_index, x.slot_index,
                            static_cast<unsigned>(x.use.use_type), static_cast<unsigned>(x.use.instigator), static_cast<long long>(x.use.ability_id),
                            static_cast<long long>(x.use.skill_rank_id), static_cast<long long>(x.use.pet_command_id), static_cast<long long>(x.use.item_record_id),
                            static_cast<unsigned>(x.use.combo_button));
            }
        };
        describe(h.s->action_bar().slots(), "session ");
        describe(cap->slots, "captured");
    }
    CHECK(cap && h.s->action_bar().slots() == sorted_slots(cap->slots), "the session's default bar for a level-1 Bard is the captured one (as a set of slots): QuickWit on bank 0 slot 0, the weapon bank's Guard, Sprint, swap and Dodge");
    // ServerRequestClientLoad sends it once, as one payload
    const size_t payloads = h.mirror.bar_payloads.size();
    const size_t from = h.mirror.sequence.size();
    h.request(client_load_rpc(), h.pc_ch);
    CHECK(h.mirror.bar_payloads.size() == payloads + 1 && count_tag(sequence_since(h, from), "P") == 1 && client_bar_is(h, h.s->action_bar()), "ServerRequestClientLoad: the bar goes out once, as one payload, and the client has exactly it");
    CHECK(cap && distinct_slots(h.mirror.bar_payloads.back().slots) == sorted_slots(cap->slots), "...and it is the captured payload, slot for slot (retail lists bank 4's slot 4 before slot 3; the set is the same)");
    CHECK(h.sink.progress.empty() && !h.s->progress_changed(), "nothing is saved at the join");
}
// CoA + C Y B

static void test_d1s2_purchase() {
    std::printf("plan D1, stage 2: a purchase is answered as the retail server answers\n");
    Harness h(bard_at(3));   // two Archetype, two Stamina and two Weapon points; Rhetoric and Flourish granted
    const int64_t bard = tree_guid(h, "Bard");
    const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing"), shielding = rank_named(h, "Bard", "Bard_Dance_Shielding");
    const tl::Node* menacing_node = node_named(h, "Bard", "Bard_Music_Menacing");
    CHECK(menacing_node->name == "Bard_Music_Menacing" && h.s->known_abilities().size() == 58, "(a level-3 Bard knows 58 abilities: Flourish joined the captured 57)");
    CHECK(client_list(h, bard).size() == 3 && h.s->action_bar().at(0, 1) && h.s->action_bar().at(0, 1)->use_type == repl::ActionbarUseType::Skill, "(Rhetoric, Flourish and the Flute are listed, and the two skills are on the bar)");
    const size_t known_before = h.mirror.known.size();

    // a rank with an ability: A, L, U (retail's shape 1)
    size_t from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
    CHECK(h.s->talent_requests_applied() == 1 && h.mirror.unreadable == 0, "the purchase is applied and everything the server sent reads");
    CHECK(sequence_since(h, from) == (std::vector<std::string>{"A", "L", "U"}), "the reply is the abilities' update, the tree's list and the skill update, in that order");
    CHECK(h.mirror.known.size() == known_before + 1 && h.mirror.known.back() == menacing_node->ranks[0].ability && h.mirror.known == h.s->known_abilities() &&
              h.mirror.records.size() == h.s->record_abilities().size() && h.mirror.records.back() == menacing_node->ranks[0].ability,
          "KnownAbilities and the records grow by the rank's ability, appended at the end (the client's lists are the session's)");
    CHECK(client_list(h, bard) == (std::vector<int64_t>{rank_named(h, "Bard", "Bard_Rhetoric"), catalog_of(h).auto_ranks(*catalog_of(h).tree(bard), 3)[1].rank->guid, kInstrumentFlute, menacing}),
          "the tree's whole list: the two granted ranks, the Flute the character picked, then the bought one");
    CHECK(h.mirror.skill_updates.size() == 1 && h.mirror.skill_updates[0].skill_id == menacing_node->skill && h.mirror.skill_updates[0].skill_tree_id == bard &&
              h.mirror.skill_updates[0].rank_id == 0 && !h.mirror.skill_updates[0].is_refunding && h.mirror.skill_updates[0].use_hint,
          "ClientUpdateSkillOnActionbar: the Skill, the tree, the default rank id, not a refund, with the hint");
    CHECK(h.s->action_bar().at(0, 2) && h.s->action_bar().at(0, 2)->skill_rank_id == menacing && h.s->action_bar().at(0, 2)->ability_id == menacing_node->ranks[0].ability,
          "the skill is on the first empty slot of the class pages (a design choice, not retail's)");
    CHECK(h.sink.progress.size() == 1 && h.sink.progress[0].second.replace_skill_ranks && h.sink.progress[0].second.skill_ranks.size() == 1 &&
              h.sink.progress[0].second.skill_ranks[0].tree_guid == bard && h.sink.progress[0].second.skill_ranks[0].rank_guids == (std::vector<int64_t>{kInstrumentFlute, menacing}) &&
              h.sink.progress[0].second.replace_action_bar && h.sink.progress[0].second.action_bar.size() == 7,
          "the ranks and the bar are handed to the sink at once (the weapon bank's four slots, QuickWit, Flourish and Menacing)");

    // a second rank, which needs a point spent in the tree first
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{shielding, bard, true}})), h.pawn_ch);
    CHECK(h.s->talent_requests_applied() == 2 && sequence_since(h, from) == (std::vector<std::string>{"A", "L", "U"}) && h.s->talents()->points_left(*catalog_of(h).tree(bard), catalog_of(h).point_type(tl::Point::Archetype)) == 0,
          "Dance of Shielding (a point spent in the tree first): bought with the second point");

    // a refund of an ability rank: A, L and no U
    from = h.mirror.sequence.size();
    const size_t updates = h.mirror.skill_updates.size();
    h.request(purchase_rpc(build_of({{shielding, bard, false}})), h.pawn_ch);
    CHECK(sequence_since(h, from) == (std::vector<std::string>{"A", "L"}) && h.mirror.skill_updates.size() == updates, "a refund: the abilities' update and the list, no skill update");
    CHECK(h.mirror.known == h.s->known_abilities() && h.mirror.known.back() == menacing_node->ranks[0].ability && !h.s->action_bar().has_skill(shielding) &&
              h.s->talents()->points_left(*catalog_of(h).tree(bard), catalog_of(h).point_type(tl::Point::Archetype)) == 1,
          "the ability left the lists (a removal at the tail: the count shrinks), its slot is free, the point is back");

    // a swap: the refund and a purchase in one call
    from = h.mirror.sequence.size();
    const int64_t leech = rank_named(h, "Bard", "Bard_Music_Leech");
    h.request(purchase_rpc(build_of({{leech, bard, true}, {menacing, bard, false}})), h.pawn_ch);
    CHECK(h.s->talent_requests_applied() == 4 && count_tag(sequence_since(h, from), "A") == 1 && count_tag(sequence_since(h, from), "L") == 1 && count_tag(sequence_since(h, from), "U") == 1,
          "a swap (refund Menacing, buy Leech) is one reply: one abilities update, one list, one skill update");
    CHECK(h.mirror.known == h.s->known_abilities() && std::find(h.mirror.known.begin(), h.mirror.known.end(), menacing_node->ranks[0].ability) == h.mirror.known.end() &&
              client_list(h, bard).back() == leech,
          "the client's lists have Leech's ability and not Menacing's; its tree list ends with Leech");

    // a respec: every bought rank in one call
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{leech, bard, false}})), h.pawn_ch);
    CHECK(h.s->talents()->purchased(bard) == std::vector<int64_t>{kInstrumentFlute} && client_list(h, bard).size() == 3 && count_tag(sequence_since(h, from), "U") == 0 &&
              h.s->known_abilities().size() == 58 && h.mirror.known == h.s->known_abilities(),
          "a respec leaves the two granted ranks and the Flute (a free pick, not in the call) listed, and the abilities of the level only: no skill update");
    h.s->finish("end");
    CHECK(!h.sink.progress.empty() && h.sink.progress.back().second.replace_skill_ranks && h.sink.progress.back().second.skill_ranks.size() == 1 &&
              h.sink.progress.back().second.skill_ranks[0].rank_guids == std::vector<int64_t>{kInstrumentFlute},
          "the end hands the ranks over once more: the Flute alone");
}

static void test_d1s2_passives() {
    std::printf("plan D1, stage 2: a passive's effect item, a marker's end\n");
    svc::Character bard = bard_at(3);
    bard.experience.push_back({kScepterLine, kLineXpLevel2, 0});   // the weapon ranks below are bought at their lines' levels (weapon XP): both lines at level 2
    bard.experience.push_back({kAxe2HLine, kLineXpLevel2, 0});
    Harness h(bard);
    const int64_t universal = content::kGuidUniversalTree;
    // a Universal rank: a 1 s marker; a weapon rank of the line in hand (the Scepter): 0.1 s or infinite as its record says
    const tl::Node* un = node_where(h, "Universal", [](const tl::Node& n) {
        return n.ranks.front().effect != 0 && !n.ranks.front().effect_infinite && n.ranks.front().costs.size() == 1 && n.ranks.front().costs[0].quantity == 2;
    });
    const tl::Node* wp = node_where(h, "Weapon_1H_Scepter", [](const tl::Node& n) {
        return n.ranks.front().effect != 0 && n.ranks.front().costs.size() == 1 && n.ranks.front().costs[0].quantity <= 2;
    });
    CHECK(un && wp, un ? "(the fixture has a Scepter weapon rank to buy)" : "(the fixture has a Universal marker rank to buy)");
    if (!un || !wp) return;
    size_t from = h.mirror.sequence.size();
    const size_t items_before = h.mirror.effect_items.size();
    h.request(purchase_rpc(build_of({{un->ranks.front().guid, universal, true}})), h.pawn_ch);
    const auto seq = sequence_since(h, from);
    CHECK(count_tag(seq, "E+") == 1 && count_tag(seq, "L") == 1 && h.mirror.effect_items.size() == items_before + 1 && seq.back() == (un->auto_hotbar ? "U" : "L"),
          "a Universal rank: its effect item, the list and (the node has the flag) the skill update");
    const auto item = h.mirror.effect_items.rbegin()->second;
    CHECK(item.guid == un->ranks.front().effect && std::fabs(item.duration - static_cast<float>(un->ranks.front().effect_duration)) < 1e-6f && item.duration == 1.0f,
          "the item is the rank's effect with the record's duration: a 1 s marker");
    CHECK(h.s->effect_markers_pending() == 1, "the session has the marker's end to send");
    advance(h, 1100);
    CHECK(h.mirror.effects_removed >= 1 && h.mirror.effect_items.size() == items_before && h.s->effect_markers_pending() == 0, "a second later the server removes the marker's item itself");
// -- C | O | A . C Y B --

    from = h.mirror.sequence.size();
    const size_t before_w = h.mirror.effect_items.size();
    h.request(purchase_rpc(build_of({{wp->ranks.front().guid, tree_guid(h, "Weapon_1H_Scepter"), true}})), h.pawn_ch);
    CHECK(count_tag(sequence_since(h, from), "E+") == 1 && h.mirror.effect_items.size() == before_w + 1, "a rank of the weapon line in hand (the Scepter): its effect item");
    if (wp->ranks.front().effect_infinite) {
        const auto w = h.mirror.effect_items.rbegin()->second;
        CHECK(w.duration > 1e30f && h.s->effect_markers_pending() == 0, "an infinite effect: FLT_MAX and no end");
    } else {
        advance(h, 400);
        CHECK(h.mirror.effect_items.size() == before_w, "a marker: its item is gone 0.1 s later");
    }
    // a weapon rank of a line that is not in hand: no item (retail sent none)
    const tl::Node* other = node_where(h, "Weapon_2H_Axe", [](const tl::Node& n) { return n.ranks.front().effect != 0 && n.ranks.front().costs.size() == 1 && n.ranks.front().costs[0].quantity <= 2; });
    if (other) {
        from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{other->ranks.front().guid, tree_guid(h, "Weapon_2H_Axe"), true}})), h.pawn_ch);
        const auto s2 = sequence_since(h, from);
        CHECK(count_tag(s2, "E+") == 0 && count_tag(s2, "L") == 1 && h.s->talent_requests_applied() == 3, "a rank of an axe tree while a scepter is in hand: the list, no effect item");
    }
    // a refund whose item is gone sends no removal; a refund of a passive whose item is on the pawn removes it
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{un->ranks.front().guid, universal, false}})), h.pawn_ch);
    CHECK(count_tag(sequence_since(h, from), "E-") == 0 && count_tag(sequence_since(h, from), "L") == 1, "a refund of a marker that has ended: the list alone (L, as retail's weapon and Universal refunds)");
}

static void test_d1s2_refusals() {
    std::printf("plan D1, stage 2: refused purchases change nothing\n");
    const auto state = [](const Harness& h) {
        return std::make_tuple(h.s->known_abilities(), h.s->record_abilities(), h.s->talents()->purchased(), h.s->action_bar().slots().size(), h.s->progress());
    };
    {
        Harness h(bard_at(1));
        const int64_t bard = tree_guid(h, "Bard");
        const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing");
        const auto before = state(h);
        const auto list = client_list(h, bard);
        size_t from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 1 && h.s->talent_requests_applied() == 0 && state(h) == before, "no points at level 1: refused, nothing changes");
        CHECK(sequence_since(h, from) == std::vector<std::string>{"L"} && client_list(h, bard) == list, "the client is corrected: the tree's unchanged list is sent again, nothing else");
        CHECK(h.sink.progress.empty() && !h.s->failed(), "nothing is saved, the session carries on");
// CoA and C | Y | B

        // the other refusals, one request each (the resync budget lets four corrections through at once)
        const int64_t rhetoric = rank_named(h, "Bard", "Bard_Rhetoric");
        const int64_t shielding = rank_named(h, "Bard", "Bard_Dance_Shielding");
        struct Case {
            const char* what;
            repl::SkillBuild build;
        };
        std::vector<Case> cases;
        cases.push_back({"a refund of an auto-granted rank", build_of({{rhetoric, bard, false}})});
        cases.push_back({"a rank twice in one request", build_of({{menacing, bard, true}, {menacing, bard, true}})});
        cases.push_back({"an unknown rank", build_of({{424242, bard, true}})});
        cases.push_back({"an unknown tree", build_of({{menacing, 424242, true}})});
        cases.push_back({"a refund of a rank that is not bought", build_of({{shielding, bard, false}})});
        cases.push_back({"a profession tree", build_of({{rank_named(h, "Mining", "Mining_SurveyPylon"), tree_guid(h, "Mining"), true}})});
        cases.push_back({"another class's tree", build_of({{rank_named(h, "Tank", "Tank_Grit"), tree_guid(h, "Tank"), false}})});
        cases.push_back({"the auto-granted rank bought", build_of({{rhetoric, bard, true}})});
        size_t refused = 1;
        for (const Case& c : cases) {
            h.step(milliseconds(2100));   // the resync budget refills
            h.request(purchase_rpc(c.build), h.pawn_ch);
            ++refused;
            const std::string msg = std::string(c.what) + ": refused, nothing changes";
            CHECK(h.s->talent_requests_refused() == refused && state(h) == before && h.s->talent_requests_applied() == 0, msg.c_str());
        }
    }
    {
        Harness h(bard_at(25));   // points are no issue: the gates are
        const int64_t bard = tree_guid(h, "Bard");
        const int64_t shielding = rank_named(h, "Bard", "Bard_Dance_Shielding"), conflict = rank_named(h, "Bard", "Bard_Story_Conflict");
        const auto before = state(h);
        h.request(purchase_rpc(build_of({{shielding, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 1 && state(h) == before, "a missing prerequisite (a point spent in the tree) is refused");
        h.step(milliseconds(2100));   // the resync budget refills
        h.request(purchase_rpc(build_of({{conflict, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 2 && state(h) == before, "a story needs ten points spent in the tree: refused");
        h.step(milliseconds(2100));
        h.request(purchase_rpc(build_of({{424242, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 3 && state(h) == before, "an unknown Guid: refused");
        h.step(milliseconds(2100));
        h.request(purchase_rpc(build_of({{rank_named(h, "Bard", "Bard_Rhetoric"), bard, false}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 4 && state(h) == before, "a refund of an auto-granted rank: refused");
        h.step(milliseconds(2100));
        const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing");
        h.request(purchase_rpc(build_of({{menacing, bard, true}, {menacing, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 5 && state(h) == before, "a rank twice in one request: refused whole");
        h.step(milliseconds(2100));
        // (the cap on a request's size is the plan's: test_worldd_talents refuses 257 entries; a request that long is partial bunches the fake client does not send)
        h.request(purchase_rpc(build_of({{menacing, bard, false}, {shielding, bard, false}, {conflict, bard, false}, {menacing, bard, false}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 6 && state(h) == before && !h.s->failed(), "a refund of ranks that are not bought, one of them twice: refused");
        h.step(milliseconds(2100));
        h.request(purchase_rpc(build_of({{rank_named(h, "Mining", "Mining_SurveyPylon"), tree_guid(h, "Mining"), true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 7 && state(h) == before, "a profession tree: refused");
        h.step(milliseconds(2100));
        h.request(purchase_rpc(build_of({{rank_named(h, "Tank", "Tank_Grit"), tree_guid(h, "Tank"), true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 8 && state(h) == before, "another class's tree: refused");
        h.step(milliseconds(2100));
        // an empty request
        h.request(purchase_rpc(build_of({})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 9 && state(h) == before, "an empty request: refused");
        // dependents: bought in order, refunded in the wrong one
        h.step(milliseconds(2100));
        h.request(purchase_rpc(build_of({{menacing, bard, true}, {shielding, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_applied() == 1 && h.s->talents()->purchased(bard).size() == 3, "(Menacing and Shielding bought in one request, beside the Flute: the second counts the first's point)");
    }
    {
        // spam within the budget: twelve requests in one datagram
        Harness h(bard_at(25));
        const int64_t bard = tree_guid(h, "Bard");
        const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing");
        std::vector<fake::Bunch> burst;
        for (int i = 0; i < 12; ++i) burst.push_back(h.client.actor(h.pawn_ch, purchase_rpc(build_of({{menacing, bard, i % 2 == 0}})), true));
        h.client_sends(std::move(burst));
        h.settle();
        CHECK(h.s->requests_dropped() >= 4 && h.s->talent_requests_applied() + h.s->talent_requests_refused() <= PlayerSession::kTalentBurst && !h.s->failed(),
              "twelve purchases at once: at most the burst are judged, the rest dropped and counted");
        CHECK(h.s->talents()->purchased(bard).size() <= 1, "(and the state is one the rules allow)");
    }
}

static void test_d1s2_bar() {
    std::printf("plan D1, stage 2: the action bar is stored, saved and sent\n");
    Harness h(bard_at(1));
    const auto slot = [](int bank, int s, uint8_t type, int64_t ability = 0, int64_t rank = 0) {
        repl::ActionbarSlot x;
        x.bank_index = bank;
        x.slot_index = s;
        x.use.use_type = type;
        x.use.ability_id = ability;
        x.use.skill_rank_id = rank;
        return x;
    };
    const size_t sent = h.got.size();
    h.request(set_slot_rpc(slot(0, 3, repl::ActionbarUseType::Ability, content::kGuidSprint)), h.pc_ch);
    CHECK(h.s->bar_sets_applied() == 1 && h.s->action_bar().at(0, 3) && h.s->action_bar().at(0, 3)->ability_id == content::kGuidSprint, "ServerSetActionbarSlotUseData: the slot is stored");
    CHECK(pc_calls_since(h, sent).empty() && h.sink.progress.size() == 1 && h.sink.progress[0].second.replace_action_bar && h.sink.progress[0].second.action_bar.size() == 6,
          "no reply to it; the bar (six slots now) is handed to the sink");
    // a clear of the slot QuickWit is on
    h.request(set_slot_rpc(slot(0, 0, repl::ActionbarUseType::None)), h.pc_ch);
    CHECK(!h.s->action_bar().at(0, 0) && h.s->action_bar().size() == 5, "a UseType of None clears a slot");
    // out of range
    const size_t refused = h.s->bar_sets_refused();
    for (const repl::ActionbarSlot& bad : {slot(20, 0, 1, 5), slot(0, 16, 1, 5), slot(-1, 0, 1, 5), slot(0, -3, 1, 5), slot(30000, 30000, 1, 5)}) {
        h.step(milliseconds(120));
        h.request(set_slot_rpc(bad), h.pc_ch);
    }
    CHECK(h.s->bar_sets_refused() == refused + 5 && h.s->action_bar().size() == 5 && !h.s->failed(), "a bank or slot out of range (five of them): refused and counted, the bar is as it was");
    // an enumeration the client does not have is refused, too
    repl::ActionbarSlot odd = slot(1, 1, 1, 5);
    odd.use.instigator = 7;
    h.step(milliseconds(120));
    h.request(set_slot_rpc(odd), h.pc_ch);
    CHECK(h.s->bar_sets_refused() == refused + 6 && !h.s->action_bar().at(1, 1), "an instigator the client does not have: refused");
    // a skill the client places itself is on the bar once
    const int64_t flourish_rank = rank_named(h, "Bard", "Bard_Rhetoric");
    h.step(milliseconds(120));
    h.request(set_slot_rpc(slot(1, 4, repl::ActionbarUseType::Skill, 6064630736949673984ll, flourish_rank)), h.pc_ch);
    CHECK(h.s->action_bar().at(1, 4) && !h.s->action_bar().at(0, 0), "a skill the client sets elsewhere is on the new slot");
    // spam: a burst of 30 in one datagram
    std::vector<fake::Bunch> burst;
    for (int i = 0; i < 30; ++i) burst.push_back(h.client.actor(h.pc_ch, set_slot_rpc(slot(2, i % 12, 1, 5)), true));
    h.client_sends(std::move(burst));
    h.settle();
    CHECK(h.s->requests_dropped() >= 14 && !h.s->failed(), "thirty slot sets at once: the burst is judged, the rest dropped and counted");
    // the load: the stored bar, once
    const size_t payloads = h.mirror.bar_payloads.size();
    h.step(milliseconds(2100));
    h.request(client_load_rpc(), h.pc_ch);
    CHECK(h.mirror.bar_payloads.size() == payloads + 1 && client_bar_is(h, h.s->action_bar()) && h.mirror.bar_payloads.back().slots == h.s->action_bar().wire_slots() &&
              distinct_slots(h.mirror.bar_payloads.back().slots) == h.s->action_bar().slots(),
          "ServerRequestClientLoad sends the stored bar, whole, once (the weapon bank as retail lists it, three times)");
    h.s->finish("end");
    CHECK(h.sink.progress.back().second.action_bar.size() == h.s->action_bar().size(), "the end hands the bar over once more");
}
// [C:Y:B ~ C-O-A]

static void test_d1s2_join_bar_lists_the_weapon_bank_three_times() {
    std::printf("plan D1, bar animation probe 2: the join's bar payload lists the weapon bank as retail does\n");
    Harness h(record_with_scrolls());
    h.request(client_load_rpc(), h.pc_ch);
    const std::vector<repl::ActionbarSlot>& slots = h.mirror.bar_payloads.back().slots;
    std::vector<int> bank4;
    size_t others = 0;
    for (const repl::ActionbarSlot& x : slots) {
        if (x.bank_index == repl::ActionbarBank::Weapon) bank4.push_back(x.slot_index);
        else ++others;
    }
    CHECK(bank4 == (std::vector<int>{1, 2, 4, 3, 1, 2, 4, 3, 1, 2, 4, 3}), "bank 4's slots 1, 2, 4, 3 are listed three times, line 131's order");
    CHECK(others == h.s->action_bar().size() - 4 && slots.size() == others + 12,
          "...and every other slot once (a level-1 Bard: QuickWit, so 13 slots in all; retail's 24 of the retail capture also hold slots of a higher-level bar and banks 2 and 18)");
    CHECK(client_bar_is(h, h.s->action_bar()) && h.s->action_bar().size() == 5, "the client's bar is the stored one (five slots): the copies are the same slots");
}

static void test_d1s2_purchase_reply_waits_84_ms() {
    std::printf("plan D1, bar animation probe 1: a purchase is answered 84 ms after the request, in one tick\n");
    Harness h(bard_at(3));
    const int64_t bard = tree_guid(h, "Bard");
    const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing");
    CHECK(h.s->purchase_reply_delay() == milliseconds(84) && PlayerSession::kPurchaseReplyDelay == milliseconds(84), "the default delay is retail's median, 84 ms");
    const size_t from = h.mirror.sequence.size();
    const size_t chains = h.got.size();
    h.client_sends({h.client.actor(h.pawn_ch, purchase_rpc(build_of({{menacing, bard, true}})), true)});
    h.flush();
    CHECK(h.s->talent_requests_applied() == 1 && h.got.size() == chains && h.s->replies_pending() == 3,
          "the request is applied in its own tick and nothing is sent: the pawn's update, the XPTracker and the skill update wait");
    h.step(milliseconds(10));
    CHECK(h.got.size() == chains && h.s->replies_pending() == 3, "10 ms after the request: still nothing on the wire (neither on the PlayerController's channel nor the pawn's)");
    h.step(milliseconds(73));
    CHECK(h.got.size() == chains && h.s->replies_pending() == 3, "83 ms after it: still nothing");
    h.step(milliseconds(1));
    CHECK(sequence_since(h, from) == (std::vector<std::string>{"A", "L", "U"}) && h.s->replies_pending() == 0,
          "84 ms after it, in one tick: the pawn's update, then the XPTracker, then the skill update");
    bool one_packet = h.got.size() == chains + 3;
    for (size_t i = chains; one_packet && i < h.got.size(); ++i) one_packet = h.packet_of[i] == h.packet_of[chains];
    CHECK(one_packet, "...and the three chains go in one packet (retail: 116 of 123 replies)");

    // two requests inside the delay keep their order, and a refund after a purchase is answered after it
    const int64_t leech = rank_named(h, "Bard", "Bard_Music_Leech");
    const size_t from2 = h.mirror.sequence.size();
    h.client_sends({h.client.actor(h.pawn_ch, purchase_rpc(build_of({{leech, bard, true}})), true)});
    h.step(milliseconds(20));
    h.client_sends({h.client.actor(h.pawn_ch, purchase_rpc(build_of({{leech, bard, false}})), true)});
    h.settle();
    CHECK(h.s->talent_requests_applied() == 3 && count_tag(sequence_since(h, from2), "U") == 1 && h.mirror.known == h.s->known_abilities() &&
              !h.s->action_bar().has_skill(leech),
          "a purchase and its refund 20 ms apart: both answered after their delay, in order, and the client ends with the session's lists");

    // a delay of 0 answers in the tick of the request
    Harness z(bard_at(3));
    z.s->set_purchase_reply_delay(milliseconds(0));
    const size_t zfrom = z.mirror.sequence.size();
    z.client_sends({z.client.actor(z.pawn_ch, purchase_rpc(build_of({{menacing, tree_guid(z, "Bard"), true}})), true)});
    z.flush();
    CHECK(sequence_since(z, zfrom) == (std::vector<std::string>{"A", "L", "U"}), "a delay of 0 sends the reply in the tick of the request, as before");
}
// [C.Y.B - C.O.A]

static void test_d1s2_purchase_sets_have_their_own_allowance() {
    std::printf("plan D1, stage 2: the client's Sets after a big purchase are not held to the bar budget\n");
    Harness h(bard_at(25));
    const int64_t bard = tree_guid(h, "Bard");
    std::vector<std::pair<int64_t, int64_t>> bought;   // (ability, rank) of the actives bought
    if (const tl::Tree* tree = catalog_of(h).tree(bard)) {
        for (const tl::Node& n : tree->nodes) {
            if (n.ranks.empty() || n.ranks.front().ability == 0 || !n.auto_hotbar) continue;
            const size_t before = h.s->talent_requests_applied();
            h.step(milliseconds(2100));   // the budgets refill
            h.request(purchase_rpc(build_of({{n.ranks.front().guid, bard, true}})), h.pawn_ch);
            if (h.s->talent_requests_applied() > before) bought.emplace_back(n.ranks.front().ability, n.ranks.front().guid);
        }
    }
    const size_t K = bought.size();
    std::printf("    (%zu active ranks bought)\n", K);
    CHECK(K >= 4, "(a level-25 Bard buys at least four actives one request at a time)");
    // the client puts each bought skill on a slot of its own (banks 1-3) and sends the Sets in one frame: 20 of them, more than the bar budget's 16
    const size_t N = 20;
    std::vector<fake::Bunch> burst;
    std::vector<repl::ActionbarSlot> sent;
    for (size_t i = 0; i < N; ++i) {
        repl::ActionbarSlot x;
        x.bank_index = 1 + static_cast<int>(i / 12);
        x.slot_index = static_cast<int>(i % 12);
        if (i < K) {
            x.use.use_type = repl::ActionbarUseType::Skill;
            x.use.ability_id = bought[i].first;
            x.use.skill_rank_id = bought[i].second;
        } else {
            x.use.use_type = repl::ActionbarUseType::Ability;
            x.use.ability_id = 5000 + static_cast<int64_t>(i);
        }
        sent.push_back(x);
        burst.push_back(h.client.actor(h.pc_ch, set_slot_rpc(x), true));
    }
    const size_t dropped = h.s->requests_dropped();
    h.client_sends(std::move(burst));
    h.settle();
    size_t held = 0;
    for (const repl::ActionbarSlot& x : sent) {
        const repl::ActionbarUseData* at = h.s->action_bar().at(x.bank_index, x.slot_index);
        held += (at && *at == x.use) ? 1 : 0;
    }
    CHECK(held == N && h.s->requests_dropped() == dropped && h.s->bar_sets_applied() == N,
          "all 20 Sets of the client are stored where it put them (the purchases' allowance, then the bar budget's 16): none dropped");
    size_t copies = 0;
    for (const repl::ActionbarSlot& x : h.s->action_bar().slots()) {
        if (x.bank_index < actionbar::kClassBanks && x.use.use_type == repl::ActionbarUseType::Skill) ++copies;
    }
    CHECK(copies <= K, "...and a bought skill is on the class pages once (the server's own placement moved with the client's Set)");
    // the allowance is spent: the next burst is the bar budget's again (16, then drops)
    std::vector<fake::Bunch> more;
    for (int i = 0; i < 24; ++i) {
        repl::ActionbarSlot x;
        x.bank_index = 3;
        x.slot_index = i % 12;
        x.use.use_type = repl::ActionbarUseType::Ability;
        x.use.ability_id = 9000 + i;
        more.push_back(h.client.actor(h.pc_ch, set_slot_rpc(x), true));
    }
    h.step(milliseconds(2100));
    const size_t dropped2 = h.s->requests_dropped();
    h.client_sends(std::move(more));
    h.settle();
    CHECK(h.s->requests_dropped() > dropped2 && !h.s->failed(), "(a burst with no purchase before it is still held to the budget)");
}

static void test_d1s2_level_grants() {
    std::printf("plan D1, stage 2: a level grants the class tree's ranks as well as the Universal tree's\n");
    Harness h(record_with_scrolls());
    const int64_t bard = tree_guid(h, "Bard");
    const size_t from = h.mirror.sequence.size();
    h.request_both(item_used(3, 4, guid_n(210)), item_activate(3, 4, guid_n(210)));   // the level-10 scroll
    const auto seq = sequence_since(h, from);
    CHECK(h.s->progress().level == 10 && count_tag(seq, "A") == 1 && count_tag(seq, "U") == 5 && count_tag(seq, "E+") == 3,
          "level 10: one abilities update, five skill updates (Flourish, Resonant Weapon, Fortissimo of the Bard; Sprint Training I and Endurance Training I) and three effect items");
    CHECK(h.s->known_abilities().size() == 57 + 2 && h.mirror.known == h.s->known_abilities() && h.s->known_abilities()[57] == catalog_of(h).auto_ranks(*catalog_of(h).tree(bard), 10)[1].rank->ability,
          "Flourish and Fortissimo join KnownAbilities, appended (Resonant Weapon is a passive)");
    CHECK(client_list(h, bard).size() == 4 && client_list(h, content::kGuidUniversalTree).size() == 2, "the Bard tree's list has the four ranks of level 10, the Universal tree's two");
    CHECK(h.s->action_bar().at(0, 1) && h.s->action_bar().at(0, 2) && !h.s->action_bar().at(0, 3), "the granted skills with an ability (Flourish, Fortissimo) are on the bar after QuickWit: slots 1 and 2");
    CHECK(!h.sink.progress.empty() && h.sink.progress.back().second.replace_action_bar && h.sink.progress.back().second.action_bar.size() == 5 + 2, "the progress carries the bar");
}
// [C_Y_B + CoA]

static void test_d1s2_class_change() {
    std::printf("plan D1, stage 2: a class scroll switches the class live, and each class keeps its ranks\n");
    Harness h(bard_at(3));
    const int64_t bard = tree_guid(h, "Bard"), tank = tree_guid(h, "Tank");
    const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing");
    h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
    const std::vector<int64_t> bard_known = h.s->known_abilities();
    CHECK(h.s->talent_requests_applied() == 1 && h.s->action_bar().has_skill(menacing), "(a Bard with Menacing bought)");
    const auto quickwit = h.s->action_bar().at(0, 0);
    CHECK(quickwit && quickwit->use_type == repl::ActionbarUseType::Skill, "(and QuickWit on bank 0 slot 0)");
    // the rank id by value: `quickwit` points into the bar's map, and the class change erases that entry
    const int64_t quickwit_rank = quickwit ? quickwit->skill_rank_id : 0;

    const size_t from = h.mirror.sequence.size();
    const size_t payloads = h.mirror.bar_payloads.size();
    h.request_both(item_used(3, 6, guid_n(212)), item_activate(3, 6, guid_n(212)));   // the Tank scroll
    CHECK(h.s->class_id() == 7 && h.s->uses_applied() == 1 && h.mirror.unreadable == 0, "the Tank scroll is used and everything the server sent reads");
    // the abilities: the Bard's are gone, the Tank's are in, on the session and on the client
    const tl::Tree* ttree = catalog_of(h).tree(tank);
    const std::vector<int64_t> tank_abilities = h.s->talents()->abilities(*ttree);
    CHECK(!tank_abilities.empty(), "(the Tank tree lists abilities at level 3)");
    bool no_bard = true;
    for (const int64_t a : bard_known) {
        const bool bard_tree_ability = a == catalog_of(h).auto_ranks(*catalog_of(h).tree(bard), 3)[0].rank->ability || a == menacing_ability_of(h, menacing);
        if (bard_tree_ability) no_bard = no_bard && std::find(h.s->known_abilities().begin(), h.s->known_abilities().end(), a) == h.s->known_abilities().end();
    }
    CHECK(no_bard && h.mirror.known == h.s->known_abilities() && h.mirror.records.size() == h.s->record_abilities().size(), "the Bard tree's abilities left KnownAbilities and the records, on the client too");
    CHECK(std::find(h.s->known_abilities().begin(), h.s->known_abilities().end(), tank_abilities[0]) != h.s->known_abilities().end() &&
              h.s->known_abilities().front() == bs::general_unstuck() && std::equal(h.s->known_abilities().end() - 45, h.s->known_abilities().end(), bs::static_known_tail().begin()),
          "the Tank tree's abilities are in, Unstuck is first and the static tail is last");
    // the trees: the Bard's list left the client's map, the Tank's came
    CHECK(client_list(h, bard).empty() && client_list(h, tank).size() == h.s->talents()->list(*ttree).size() && !client_list(h, tank).empty(), "the XPTracker: the Bard tree's item is gone, the Tank tree's list is there");
    // the bar: the Bard's skills are sent cleared, the Tank's placed; one payload
    CHECK(h.mirror.bar_payloads.size() == payloads + 1 && count_tag(sequence_since(h, from), "P") == 1 && client_bar_is(h, h.s->action_bar()), "the bar goes out in one payload and the client's bar is the session's");
    bool cleared = false;
    for (const repl::ActionbarSlot& s : h.mirror.bar_payloads.back().slots) cleared = cleared || (s.use.use_type == repl::ActionbarUseType::None);
    CHECK(cleared && !h.s->action_bar().has_skill(menacing) && !h.s->action_bar().has_skill(quickwit_rank), "the payload holds cleared slots (UseType None) for the Bard's skills, which are off the bar");
    for (const auto& [key, use] : h.mirror.bar) {
        if (use.use_type == repl::ActionbarUseType::Skill) {
            const auto ref = catalog_of(h).find(tank, use.skill_rank_id);
            CHECK(ref.ok(), "every skill on the client's bar is a Tank skill");
        }
    }
    // the stats and the class
    CHECK(h.s->bootstrap().setup().class_record_guid == 108640201692798ll && h.s->character_stats()->class_enum() == 7 && stats_match(h, nullptr, true),
          "CombatInfo's class, the stats and the client's arrays are the Tank's");
    CHECK(h.s->talents()->purchased(bard) == (std::vector<int64_t>{kInstrumentFlute, menacing}), "the Bard's bought rank (and the Flute) is kept under the Bard tree");
    CHECK(h.sink.progress.back().second.class_id == 7 && h.sink.progress.back().second.skill_ranks.size() == 1 && h.sink.progress.back().second.skill_ranks[0].tree_guid == bard,
          "the saved progress: class 7, the Bard tree's ranks kept");

    // a Tank buys a rank of its own tree; the Bard's tree is refused now
    h.step(milliseconds(2100));
    h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
    CHECK(h.s->talent_requests_refused() == 1, "the Bard's tree cannot be bought by a Tank");
    // and back: the Bard scroll returns the Bard's ranks, ability and bar slot
    h.request_both(item_used(3, 7, guid_n(213)), item_activate(3, 7, guid_n(213)));   // the Bard scroll
    std::vector<int64_t> back_sorted = h.s->known_abilities(), before_sorted = bard_known;
    std::sort(back_sorted.begin(), back_sorted.end());
    std::sort(before_sorted.begin(), before_sorted.end());
    CHECK(h.s->class_id() == 2 && back_sorted == before_sorted && h.mirror.known == h.s->known_abilities(),
          "back to Bard: KnownAbilities are the Bard's again, with Menacing (the join's order, not the live append's)");
    CHECK(client_list(h, bard).size() == 4 && client_list(h, tank).empty() && h.s->action_bar().has_skill(menacing) && client_bar_is(h, h.s->action_bar()),
          "the Bard tree's list is back with the bought rank, the Tank tree's is gone, Menacing is on the bar again");
}

static void test_d1s2_relog() {
    std::printf("plan D1, stage 2: a relog keeps the ranks and the bar\n");
    svc::Character record = bard_at(3);
    std::vector<int64_t> known_before, records_before;
    actionbar::Bar bar_before;
    std::map<int64_t, std::vector<int64_t>> purchased_before;
    svc::Progress saved;
    {
        Harness h(record);
        const int64_t bard = tree_guid(h, "Bard");
        h.request(purchase_rpc(build_of({{rank_named(h, "Bard", "Bard_Music_Menacing"), bard, true}, {rank_named(h, "Bard", "Bard_Music_Leech"), bard, true}})), h.pawn_ch);
        repl::ActionbarSlot s;
        s.bank_index = 1;
        s.slot_index = 7;
        s.use.use_type = repl::ActionbarUseType::Ability;
        s.use.ability_id = content::kGuidSprint;
        s.use.combo_button = 3;
        h.step(milliseconds(150));
        h.request(set_slot_rpc(s), h.pc_ch);
        const tl::Node* un = node_where(h, "Universal", [](const tl::Node& n) { return n.ranks.front().costs.size() == 1 && n.ranks.front().costs[0].quantity == 2; });
        if (un) h.request(purchase_rpc(build_of({{un->ranks.front().guid, content::kGuidUniversalTree, true}})), h.pawn_ch);
        known_before = h.s->known_abilities();
        records_before = h.s->record_abilities();
        bar_before = h.s->action_bar();
        purchased_before = h.s->talents()->purchased();
        h.s->finish("end");
        saved = h.sink.progress.back().second;
        record.level = saved.level;
        record.class_id = saved.class_id;
        record.experience = saved.experience;
        for (const svc::TreeRanks& t : saved.skill_ranks) record.skill_ranks.push_back(t);
        for (const svc::ActionbarSlot& a : saved.action_bar) record.action_bar.push_back(a);
    }
    CHECK(saved.replace_skill_ranks && !saved.skill_ranks.empty() && saved.replace_action_bar && !saved.action_bar.empty(), "(the session saved ranks and a bar)");
    Harness again(record);
    CHECK(again.s->talents() && again.s->talents()->purchased() == purchased_before, "the second login has the same bought ranks, tree by tree, in order");
    CHECK(again.s->action_bar() == bar_before, "...the same bar, slot for slot (the item guid and the combo button included)");
    // KnownAbilities are the join's order of the same ranks: the same set, the bought ranks in tree order
    std::vector<int64_t> a = known_before, b = again.s->known_abilities();
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    CHECK(a == b && again.mirror.known == again.s->known_abilities(), "...the same KnownAbilities as a set (the join lists them in tree order, a live purchase appended) and the client has them");
    const int64_t bard = tree_guid(again, "Bard");
    CHECK(client_list(again, bard) == again.s->talents()->list(*catalog_of(again).tree(bard)) && client_list(again, bard).size() == 5, "the client's Bard tree list: the two granted ranks, the Flute and the two bought");
    CHECK(client_list(again, content::kGuidUniversalTree).size() == 1 && again.mirror.unreadable == 0, "...and the Universal tree's: the one bought rank (the level grants none before 5)");
    const size_t payloads = again.mirror.bar_payloads.size();
    again.request(client_load_rpc(), again.pc_ch);
    CHECK(again.mirror.bar_payloads.size() == payloads + 1 && client_bar_is(again, bar_before), "the load sends the stored bar");
}

static void test_d1s2_weapon_swap() {
    std::printf("plan D1, stage 2: swapping weapons moves the combo to the end\n");
    Harness h(bard_at(1));
    const auto before = h.s->known_abilities();
    const size_t before_records = h.s->record_abilities().size();
    CHECK(before.size() == 57 && before[11] == 6064631845843960261ll, "(the Scepter's combo is KnownAbilities' element 11)");
    const size_t from = h.mirror.sequence.size();
    h.request(ranged_rpc(true), h.pawn_ch);
    CHECK(h.s->weapon_swaps() == 1 && h.s->using_ranged_weapon() && count_tag(sequence_since(h, from), "A") == 1, "ServerSetUseRangedWeapon(true): one abilities update");
    const auto after = h.s->known_abilities();
    CHECK(after.size() == 57 && after.back() == 6064631012536680449ll && std::find(after.begin(), after.end(), 6064631845843960261ll) == after.end() && h.mirror.known == after,
          "KnownAbilities keep their count: the Scepter's combo left, the Book's is the last element, on the client too");
    CHECK(h.s->record_abilities().back() == 6064631012536680449ll && h.s->record_abilities().size() == before_records && h.mirror.records == h.s->record_abilities() &&
              std::find(h.s->record_abilities().begin(), h.s->record_abilities().end(), 6064631845843960261ll) != h.s->record_abilities().end(),
          "the records: the Book's combo is the last element, the Scepter's stays carried, the count is the same");
    const repl::Subobject* owner = h.s->bootstrap().pawn().find(h.s->bootstrap().setup().guids.owner_info);
    const repl::Value* line = owner ? owner->obj.state.get(*owner->obj.schema, "WeaponSkillLineId.Guid") : nullptr;
    CHECK(line && line->get_if<int64_t>() && *line->get_if<int64_t>() == 6064631670991093890ll, "OwnerInfo.WeaponSkillLineId follows: Weapon_Ranged_Book");
    // plan E1, stage 3 fix: retail answers the swap with the pawn's CombatInfo too: bIsUsingRangedWeapon follows the request (the retail capture, every one of
    // its 8 swaps: an 18-bit UPlayerCombatInfo block beside the AbilityComponent's, the StatsComponent's and OwnerInfo's); the client's weapon follows it
    const auto ranged_flag = [&]() -> std::optional<bool> {
        const repl::Subobject* combat = h.s->bootstrap().pawn().find(h.s->bootstrap().setup().guids.combat_info);
        const repl::Value* v = combat ? combat->obj.state.get(*combat->obj.schema, "bIsUsingRangedWeapon") : nullptr;
        if (!v || !v->get_if<bool>()) return std::nullopt;
        return *v->get_if<bool>();
    };
    CHECK(ranged_flag() == std::optional<bool>(true), "CombatInfo.bIsUsingRangedWeapon is true on the pawn (retail 403: the CombatInfo block of the swap's reply)");
    // swapping to the set it already uses is nothing
    const size_t again_from = h.mirror.sequence.size();
    h.step(milliseconds(120));
    h.request(ranged_rpc(true), h.pawn_ch);
    CHECK(h.s->weapon_swaps() == 1 && sequence_since(h, again_from).empty(), "the same set again: nothing changes, nothing is sent");
    // and back
    h.step(milliseconds(120));
    h.request(ranged_rpc(false), h.pawn_ch);
    CHECK(h.s->weapon_swaps() == 2 && h.s->known_abilities().back() == 6064631845843960261ll && h.s->known_abilities().size() == 57, "back to the melee set: the Scepter's combo is the last again");
    CHECK(ranged_flag() == std::optional<bool>(false), "...and CombatInfo.bIsUsingRangedWeapon is false again");
}

/// The weapon swap clears the ranged swing's least gap: a Book swing, a swap to the melee set and back, and a second Book swing 0.12 s after the first.  On the
/// old record the Book's 0.63 s least gap would refuse it; the swap clears the record, so it is taken.  `ability_ends_sent` counts the ClientEndAbility replies:
/// a taken trigger sends none, a refused one sends the end.
static void test_d1s2_weapon_swap_clears_the_swing_gap() {
    std::printf("a weapon swap clears the ranged swing's least gap\n");
    Harness h(bard_at(1), true, /*real_db=*/true);   // (the combos are the real content.db's: the fixture's rules do not run them in the pipeline)
    h.request(ranged_rpc(true), h.pawn_ch);   // (the Book is the ranged set's weapon)
    const int64_t book = h.s->known_abilities().back();
    CHECK(book == 6064631012536680449ll, "(the Book's combo is the last known ability)");
    if (book != 6064631012536680449ll) return;
    const emit::FIntrepidNetworkGUID ability = h.s->bootstrap().setup().guids.ability;
    int32_t id = 900;
    CHECK(h.s->pipeline() != nullptr, "(the session has a pipeline)");
    if (h.s->pipeline()) {
        CHECK(h.s->pipeline()->known(book), "(the pipeline knows the Book's combo)");
        CHECK(h.s->pipeline()->handles(book), "(the pipeline handles the Book's combo)");
    }
    const BunchWriter first = ability_trigger(ability, book, id++, 0);
    CHECK(first.bit_pos() > 0, "(the first swing's trigger writes)");
    if (first.bit_pos() == 0) return;
    const size_t ends = h.s->ability_ends_sent();
    h.client_sends({h.client.actor(h.pawn_ch, first, true)});
    h.step();
    CHECK(h.s->ability_ends_sent() == ends, "the first Book swing is taken (no ClientEndAbility)");
    h.step(milliseconds(100));
    // the two swaps and the second swing in one datagram: the client's times, 0.12 s after the first trigger
    const BunchWriter away = ranged_rpc(false), back = ranged_rpc(true), second = ability_trigger(ability, book, id++, 1);
    CHECK(away.bit_pos() > 0 && back.bit_pos() > 0 && second.bit_pos() > 0, "(the two swaps and the second swing write)");
    if (away.bit_pos() == 0 || back.bit_pos() == 0 || second.bit_pos() == 0) return;
    h.client_sends({h.client.actor(h.pawn_ch, away, true), h.client.actor(h.pawn_ch, back, true), h.client.actor(h.pawn_ch, second, true)});
    CHECK(h.s->ability_ends_sent() == ends, "the Book swing 0.12 s after the first, across a swap, is taken, not held to the old record");
}

/// The ranks the stats hold are the Book's for the weapon in hand: the join (character setup) and every swap (refresh_rank_mods) hand the line in hand to Book::held_ranks.  The
/// Bard carries the Scepter (main hand) and the Book (ranged) with both weapon lines at level 25; the Scepter's tree grants ranks and the Book's does not, so the stats show
/// which weapon is in hand.
static void test_weapon_ranks_follow_the_hand() {
    std::printf("the ranks the stats hold follow the weapon in hand\n");
    constexpr int64_t kScepterLineType = 6064632150851584017ll, kBookLineType = 6064632150850207758ll, kBookLine = 6064631670991093890ll, kMaxLineXp = 5718160;
    svc::Character record = bard_at(1);
    record.experience.push_back({kScepterLineType, kMaxLineXp, 0});
    record.experience.push_back({kBookLineType, kMaxLineXp, 0});
    Harness h(record);
    const tl::Book* book = h.s->talents();
    const auto line_in_hand = [&]() -> int64_t {
        const repl::Subobject* info = h.s->bootstrap().pawn().find(h.s->bootstrap().setup().guids.owner_info);
        const repl::Value* v = info ? info->obj.state.get(*info->obj.schema, "WeaponSkillLineId.Guid") : nullptr;
        return v && v->get_if<int64_t>() ? *v->get_if<int64_t>() : 0;
    };
    const auto same_ranks = [](const std::vector<sg::SkillRank>& a, const std::vector<sg::SkillRank>& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i) {
            if (!(a[i].cls == b[i].cls) || !(a[i].skill == b[i].skill)) return false;
        }
        return true;
    };
    const auto stats_hold = [&](int64_t line) { return book && h.s->character_stats() && same_ranks(h.s->character_stats()->ranks(), book->held_ranks(line)); };
    const int64_t scepter_line = line_in_hand();
    CHECK(book && scepter_line != 0 && scepter_line != kBookLine, "(the Scepter's weapon line is in hand)");
    if (!book || scepter_line == 0) return;
    CHECK(!same_ranks(book->held_ranks(scepter_line), book->held_ranks(kBookLine)) && !same_ranks(book->held_ranks(scepter_line), book->held_ranks(0)),
          "(the Scepter's weapon tree grants ranks that neither the Book's tree nor an empty hand holds, so the stats show which weapon is in hand)");
    CHECK(stats_hold(scepter_line), "at the join the stats hold the ranks of the weapon line in hand (the Scepter's)");
    h.request(ranged_rpc(true), h.pawn_ch);
    CHECK(line_in_hand() == kBookLine && stats_hold(kBookLine) && !stats_hold(scepter_line), "after the swap to the Book the stats hold the Book's ranks and no longer the Scepter's");
    h.step(milliseconds(120));
    h.request(ranged_rpc(false), h.pawn_ch);
    CHECK(line_in_hand() == scepter_line && stats_hold(scepter_line), "...and after the swap back the Scepter's again");
}
// [C-O-A x C Y B]

/// The talents: nodes that offer a choice of skills (a SkillTreeSlot) are ranks of the tree like any other (the first stage-2 draft left them out, and the
/// client's every talent purchase was refused: "entry 1 names a rank that is not in tree Bard"). What the client asks for is answered with the retail
/// shapes (A L U for an ability, E+ L U for a marker passive), the pick is one option of a slot at a time, a swap is one call, and a relog keeps it.
static void test_d1s2_talent_slots() {
    std::printf("plan D1, stage 2: talents (nodes that offer a choice of skills) are bought like any rank\n");
    using V = std::vector<std::string>;
    svc::Character record = record_with_scrolls();
    record.level = 25;   // no Instrument picked yet
    svc::Progress saved;
    std::map<int64_t, std::vector<int64_t>> purchased_before;
    actionbar::Bar bar_before;
    std::vector<int64_t> known_before;
    int64_t hymn_aoe_rank = 0;
    {
        Harness h(record);
        const int64_t bard = tree_guid(h, "Bard");
        std::vector<const tl::Node*> instrument, hymn;
        for (const tl::Node& n : catalog_of(h).tree(bard)->nodes) {
            if (n.name == "Bard_Passive_Instrument") instrument.push_back(&n);
            if (n.name == "Bard_Song_Hymn") hymn.push_back(&n);
        }
        CHECK(instrument.size() == 3 && hymn.size() == 2 && instrument[0]->slot != 0 && hymn[0]->slot != 0, "(the Bard's Instrument slot offers three skills and the Hymn slot two)");
        if (instrument.size() != 3 || hymn.size() != 2) return;
        const auto seq = [&](size_t from) {
            V out;
            for (const std::string& t : sequence_since(h, from)) {
                if (t != "S") out.push_back(t);
            }
            return out;
        };
        const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing");
        const int64_t flute = instrument[0]->ranks.front().guid, fiddle = instrument[1]->ranks.front().guid;
        const int64_t hymn_rank = hymn[0]->ranks.front().guid;
        hymn_aoe_rank = hymn[1]->ranks.front().guid;

        // an instrument song before an Instrument is picked: refused, nothing changes, the client's list is corrected
        const std::vector<int64_t> list0 = client_list(h, bard);
        size_t from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 1 && h.s->talent_requests_applied() == 0 && seq(from) == V{"L"} && client_list(h, bard) == list0,
              "a song that needs an Instrument, before one is picked: refused, and the client's unchanged list is sent again");

        // the Flute: a talent with a marker effect and no ability (retail shape S2: E+ L U)
        h.step(milliseconds(2100));
        from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{flute, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_applied() == 1 && seq(from) == (V{"E+", "L", "U"}) && client_list(h, bard).back() == flute && h.mirror.unreadable == 0,
              "picking the Flute (a talent of a slot): E+ L U, the rank is in the client's list");
        CHECK(h.mirror.skill_updates.size() == 1 && h.mirror.skill_updates[0].skill_id == instrument[0]->skill && h.mirror.skill_updates[0].skill_tree_id == bard &&
                  h.mirror.skill_updates[0].rank_id == 0 && !h.mirror.skill_updates[0].is_refunding && h.mirror.skill_updates[0].use_hint,
              "ClientUpdateSkillOnActionbar: the option's own Skill (not the slot's), the tree, the default rank id, the hint");
        // another option of the slot while the Flute stands: refused
        h.step(milliseconds(2100));
        h.request(purchase_rpc(build_of({{fiddle, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 2 && h.s->talents()->purchased(bard) == std::vector<int64_t>{flute}, "the Fiddle while the Flute is picked: refused (one option of a slot at a time)");
        // a swap in one call (the marker of the Flute has ended by then)
        advance(h, 1200);
        from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{flute, bard, false}, {fiddle, bard, true}})), h.pawn_ch);
        const std::vector<int64_t> swapped = client_list(h, bard);
        CHECK(h.s->talent_requests_applied() == 2 && seq(from) == (V{"E+", "L", "U"}) && swapped.back() == fiddle && std::count(swapped.begin(), swapped.end(), flute) == 0,
              "a swap Flute -> Fiddle is one call: one reply (E+ L U), the client's list has the Fiddle and not the Flute");
// (CoA | C-Y-B)

        // the song that needed an Instrument, and a talent with an ability: A L U (retail shape S1), the ability in both lists, on the bar
        advance(h, 1200);
        from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_applied() == 3 && seq(from) == (V{"A", "L", "U"}), "Menacing, once an Instrument is picked: A L U");
        h.step(milliseconds(150));
        from = h.mirror.sequence.size();
        const size_t updates = h.mirror.skill_updates.size();
        h.request(purchase_rpc(build_of({{hymn_rank, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_applied() == 4 && seq(from) == (V{"A", "L", "U"}), "the Hymn talent (a node of a slot with an ability, a point spent in the tree first): A L U");
        CHECK(h.mirror.skill_updates.size() == updates + 1 && h.mirror.skill_updates.back().skill_id == hymn[0]->skill && h.mirror.skill_updates.back().skill_tree_id == bard &&
                  h.mirror.skill_updates.back().use_hint,
              "...its skill update names the Hymn option's Skill");
        CHECK(h.mirror.known == h.s->known_abilities() && std::count(h.mirror.known.begin(), h.mirror.known.end(), hymn[0]->ranks.front().ability) == 1 &&
                  h.mirror.known.back() == hymn[0]->ranks.front().ability && h.mirror.records.back() == hymn[0]->ranks.front().ability,
              "the ability is appended to the client's KnownAbilities and records");
        CHECK(h.s->action_bar().has_skill(hymn_rank) && client_list(h, bard).back() == hymn_rank, "the Hymn is on the stored bar (a design choice) and in the tree's list");
        // the other Hymn option is refused; a swap to it is one call
        h.step(milliseconds(2100));
        h.request(purchase_rpc(build_of({{hymn_aoe_rank, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_refused() == 3, "the AOE Hymn beside the Hymn: refused");
        h.step(milliseconds(2100));
        from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{hymn_rank, bard, false}, {hymn_aoe_rank, bard, true}})), h.pawn_ch);
        CHECK(h.s->talent_requests_applied() == 5 && seq(from) == (V{"A", "L", "U"}) &&
                  std::count(h.mirror.known.begin(), h.mirror.known.end(), hymn[0]->ranks.front().ability) == 0 &&
                  std::count(h.mirror.known.begin(), h.mirror.known.end(), hymn[1]->ranks.front().ability) == 1 && !h.s->action_bar().has_skill(hymn_rank) &&
                  h.s->action_bar().has_skill(hymn_aoe_rank),
              "a swap Hymn -> Hymn (AOE): one call, one reply (A L U); the old ability leaves both lists and the bar, the new one is in them");
        // the client puts the skill where it wants it (ServerSetActionbarSlotUseData): the stored bar follows, the skill is on it once
        repl::ActionbarSlot slot;
        slot.bank_index = 1;
        slot.slot_index = 5;
        slot.use.use_type = repl::ActionbarUseType::Skill;
        slot.use.ability_id = hymn[1]->ranks.front().ability;
        slot.use.skill_rank_id = hymn_aoe_rank;
        h.step(milliseconds(150));
        h.request(set_slot_rpc(slot), h.pc_ch);
        const actionbar::Bar& bar = h.s->action_bar();
        int copies = 0;
        for (const repl::ActionbarSlot& x : bar.slots()) copies += x.use.skill_rank_id == hymn_aoe_rank ? 1 : 0;
        CHECK(bar.at(1, 5) && bar.at(1, 5)->skill_rank_id == hymn_aoe_rank && copies == 1, "the client's own placement of the skill is stored, and the skill is on the bar once");
        purchased_before = h.s->talents()->purchased();
        bar_before = h.s->action_bar();
        known_before = h.s->known_abilities();
        h.s->finish("end");
        saved = h.sink.progress.back().second;
        record.level = saved.level;
        record.class_id = saved.class_id;
        record.experience = saved.experience;
        for (const svc::TreeRanks& t : saved.skill_ranks) record.skill_ranks.push_back(t);
        for (const svc::ActionbarSlot& a : saved.action_bar) record.action_bar.push_back(a);
    }
    // a relog: the talents, the abilities and the bar the client is sent at ServerRequestClientLoad
    Harness again(record);
    const int64_t bard = tree_guid(again, "Bard");
    CHECK(again.s->talents() && again.s->talents()->purchased() == purchased_before, "the second login has the same talents (the Fiddle, Menacing and the AOE Hymn), in order");
    std::vector<int64_t> a = known_before, b = again.s->known_abilities();
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    CHECK(a == b && again.mirror.known == again.s->known_abilities() && std::count(b.begin(), b.end(), 0) == 0, "...the same KnownAbilities as a set, and the client has them");
    CHECK(again.s->action_bar() == bar_before && again.s->action_bar().at(1, 5) && again.s->action_bar().at(1, 5)->skill_rank_id == hymn_aoe_rank, "...the same bar, with the Hymn where the client put it");
    const size_t payloads = again.mirror.bar_payloads.size();
    again.request(client_load_rpc(), again.pc_ch);
    bool in_payload = false;
    if (again.mirror.bar_payloads.size() == payloads + 1) {
        for (const repl::ActionbarSlot& x : again.mirror.bar_payloads.back().slots) in_payload = in_payload || (x.bank_index == 1 && x.slot_index == 5 && x.use.skill_rank_id == hymn_aoe_rank);
    }
    CHECK(in_payload && client_bar_is(again, again.s->action_bar()), "ServerRequestClientLoad sends a bar with the talent's skill in the slot the client chose, and the client holds exactly the stored bar");
    CHECK(client_list(again, bard) == again.s->talents()->list(*catalog_of(again).tree(bard)), "the client's Bard list at the join is the character's, talents included");
}

static void test_d1s2_regeneration() {
    std::printf("plan D1, stage 2: Health and Mana regenerate every second\n");
    constexpr int64_t kHealth = content::kGuidHealth, kMaxHealth = content::kGuidMaxHealth, kHealthRegen = content::kGuidHealthRegeneration;
    // the heavy chest raises MaxHealth and leaves Health where it was: the character is hurt
    std::vector<svc::InventoryItem> items = bard_items();
    Harness h(record_with(items));
    CHECK(h.s->character_stats()->find(kHealthRegen)->value > 0, "(the Bard's HealthRegeneration is positive)");
    h.request(item_used(3, 3, guid_n(203)), h.pawn_ch);   // the heavy chest piece: Constitution +100
    const float regen = h.s->character_stats()->find(kHealthRegen)->value;   // (it follows Constitution)
    const float max = h.s->character_stats()->find(kMaxHealth)->value;
    const float hp = h.s->character_stats()->find(kHealth)->value;
    CHECK(max > hp, "the chest raised MaxHealth above Health");
    const size_t before = h.mirror.stat_updates.size();
    const size_t ticks = h.s->regen_ticks();
    advance(h, 1100);
    const size_t made = h.s->regen_ticks() - ticks;
    CHECK(made >= 1 && h.mirror.stat_updates.size() > before, "a second later: a regeneration tick, sent as a stat delta");
    const float now = h.s->character_stats()->find(kHealth)->value;
    if (std::fabs(now - std::min(max, hp + regen * static_cast<float>(made))) >= 1e-2f) {
        std::printf("    Health %f -> %f, regeneration %f, %zu tick(s), maximum %f\n", hp, now, regen, made, max);
    }
    CHECK(std::fabs(now - std::min(max, hp + regen * static_cast<float>(made))) < 1e-2f, "Health gained one HealthRegeneration for each tick, clamped at the maximum");
    std::string why;
    CHECK(stats_match(h, &why), "the client's arrays are the session's stats");
    if (!why.empty()) std::printf("    %s\n", why.c_str());
    // it goes on until the maximum, and then it stops (the clock is stepped five seconds at a time: a tick makes up for at most five)
    for (int i = 0; i < 2000 && h.s->character_stats()->find(kHealth)->value < max; ++i) h.step(milliseconds(5000));
    CHECK(h.s->character_stats()->find(kHealth)->value == max && stats_match(h), "Health reaches its maximum, exactly, and the client has it");
    const size_t at_full = h.s->regen_ticks();
    for (int i = 0; i < 4; ++i) h.step(milliseconds(5000));
    CHECK(h.s->regen_ticks() == at_full && !h.s->failed(), "at the maximum nothing more is sent");
    // Stamina stays the ability runtime's
    CHECK(h.s->abilities() && h.s->abilities()->stamina() == h.s->abilities()->max_stamina(), "Stamina is the ability runtime's: untouched");
}
// (C.O.A : C.Y.B)

/// The reply shapes of the retail captures (research/stage2/evidence.md section 2, golden_picks.json), each by its tags in the order the server sends the pieces:
/// A (KnownAbilities and the records), E+ and E- (an effect item), S (stat items), L (the tree's list), U (ClientUpdateSkillOnActionbar), as the client's mirror reads them.
static void test_d1s2_shapes() {
    std::printf("plan D1, stage 2: the reply shapes of the retail captures\n");
    const auto seq = [](const Harness& h, size_t from) {
        std::vector<std::string> out;
        for (const std::string& t : sequence_since(h, from)) {
            if (t != "S") out.push_back(t);   // (a stat item an effect or a rank moves is not part of the shapes below)
        }
        return out;
    };
    using V = std::vector<std::string>;
    svc::Character level25 = bard_at(25);
    level25.experience.push_back({kScepterLine, kLineXpLevel2, 0});   // the weapon ranks bought below are bought at their line's level (weapon XP): the Scepter's line at level 2
    Harness h(level25);
    const int64_t bard = tree_guid(h, "Bard");
    const auto rank = [&](const char* name) { return rank_named(h, "Bard", name); };
    // S5: several ranks in one call: one abilities update, one list, a skill update for each
    size_t from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{rank("Bard_Music_Menacing"), bard, true}, {rank("Bard_Music_Leech"), bard, true}, {rank("Bard_Music_Hopeful"), bard, true}})), h.pawn_ch);
    CHECK(seq(h, from) == (V{"A", "L", "U", "U", "U"}), "S5 three ranks in one call: A L U U U (the abilities of all three in one update)");
    CHECK(h.mirror.skill_updates.size() >= 3 && h.mirror.skill_updates[h.mirror.skill_updates.size() - 3].skill_id == node_named(h, "Bard", "Bard_Music_Menacing")->skill &&
              h.mirror.skill_updates.back().skill_id == node_named(h, "Bard", "Bard_Music_Hopeful")->skill,
          "...the skill updates in the order of the request");
    // two more points of ranks that need none spent, then a class passive (4 points spent in the tree): S2 E+ L U with an infinite item
    h.step(milliseconds(150));
    h.request(purchase_rpc(build_of({{rank("Bard_Music_Pensive"), bard, true}})), h.pawn_ch);
    h.step(milliseconds(150));
    from = h.mirror.sequence.size();
    const int64_t passive = rank("Bard_Passive_QuickWit_Burning");
    h.request(purchase_rpc(build_of({{passive, bard, true}})), h.pawn_ch);
    CHECK(h.s->talent_requests_applied() == 3 && seq(h, from) == (V{"E+", "L", "U"}), "S2 a class passive: E+ L U");
    CHECK(h.mirror.effect_items.rbegin()->second.duration == 1.0f && h.s->effect_markers_pending() == 1, "...whose item lasts the record's own duration (this Bard passive's effect is a 1 s marker: the server ends it)");
    // S6b: a single refund of a passive: E- L
    h.step(milliseconds(150));
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{passive, bard, false}})), h.pawn_ch);
    CHECK(seq(h, from) == (V{"E-", "L"}) && h.mirror.effect_items.empty(), "S6b a refund of a passive: E- L, and its item is gone");
    // S8b: a respec of a tree with abilities and a passive: A, the removals, L
    h.step(milliseconds(150));
    h.request(purchase_rpc(build_of({{passive, bard, true}})), h.pawn_ch);
    h.step(milliseconds(150));
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{rank("Bard_Music_Menacing"), bard, false}, {rank("Bard_Music_Leech"), bard, false}, {rank("Bard_Music_Hopeful"), bard, false},
                                     {rank("Bard_Music_Pensive"), bard, false}, {passive, bard, false}})),
              h.pawn_ch);
    const std::map<int64_t, std::vector<int64_t>> only_flute = {{bard, {kInstrumentFlute}}};
    CHECK(seq(h, from) == (V{"A", "E-", "L"}) && h.s->talents()->purchased() == only_flute && h.s->known_abilities().size() == 57 + 2 && h.mirror.known == h.s->known_abilities(),
          "S8b a respec with a passive: A E- L, no skill update; KnownAbilities are the level's again (the captured 57, Flourish and Fortissimo)");
    // S3 and S3b: a Universal marker, then the same rank refunded and bought again inside its second: the new marker replaces the old
    const tl::Node* un = node_where(h, "Universal", [](const tl::Node& n) {
        return n.ranks.front().effect != 0 && !n.ranks.front().effect_infinite && n.ranks.front().costs.size() == 1 && n.ranks.front().costs[0].quantity == 2;
    });
    if (!un) {
        CHECK(false, "(a Universal marker rank to buy)");
        return;
    }
    const int64_t uni_rank = un->ranks.front().guid;
    h.step(milliseconds(150));
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{uni_rank, content::kGuidUniversalTree, true}})), h.pawn_ch);
    CHECK(seq(h, from).front() == "E+" && count_tag(sequence_since(h, from), "L") == 1, "S3 a Universal rank: E+ L (U with the flag)");
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{uni_rank, content::kGuidUniversalTree, false}, {uni_rank, content::kGuidUniversalTree, false}})), h.pawn_ch);   // twice: refused whole
    CHECK(h.s->talent_requests_refused() == 1 && h.s->effect_markers_pending() == 1, "(the same rank twice in a call is refused whole: the marker is still on)");
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{uni_rank, content::kGuidUniversalTree, false}})), h.pawn_ch);
    CHECK(seq(h, from) == (V{"E-", "L"}), "a refund inside the marker's second removes its item: E- L");
    // S8d: a respec of a Universal tree whose marker has ended: L alone
    h.step(milliseconds(150));
    h.request(purchase_rpc(build_of({{uni_rank, content::kGuidUniversalTree, true}})), h.pawn_ch);
    advance(h, 1200);
    from = h.mirror.sequence.size();
    h.request(purchase_rpc(build_of({{uni_rank, content::kGuidUniversalTree, false}})), h.pawn_ch);
    CHECK(seq(h, from) == V{"L"}, "S8d / S6c a refund in a Universal tree after its marker ended: L alone (no item to remove, no skill update)");
    // S7b: the swap of two weapon ranks of the line in hand: E+ E- L U
    const tl::Node* w1 = node_where(h, "Weapon_1H_Scepter", [](const tl::Node& n) { return n.ranks.front().effect != 0 && n.ranks.front().costs.size() == 1 && n.ranks.front().costs[0].quantity == 1; });
    if (w1) {
        h.step(milliseconds(150));
        h.request(purchase_rpc(build_of({{w1->ranks.front().guid, tree_guid(h, "Weapon_1H_Scepter"), true}})), h.pawn_ch);
        from = h.mirror.sequence.size();
        h.request(purchase_rpc(build_of({{w1->ranks.front().guid, tree_guid(h, "Weapon_1H_Scepter"), false}})), h.pawn_ch);   // inside the 0.1 s: its item is removed
        const V s = seq(h, from);
        CHECK(s == (V{"L"}) || s == (V{"E-", "L"}), "a weapon rank refunded: L, and E- first when its item is still on the pawn");
    }
}
// == CoA | C:Y:B ==

static void test_d1s2_stored_garbage() {
    std::printf("plan D1, stage 2: what the record stores is judged by the catalog at the join\n");
    Harness probe(bard_at(3));
    const int64_t bard = tree_guid(probe, "Bard");
    const int64_t menacing = rank_named(probe, "Bard", "Bard_Music_Menacing");
    const int64_t rhetoric = rank_named(probe, "Bard", "Bard_Rhetoric");
    svc::Character r = bard_at(3);
    r.skill_ranks.push_back({bard, {999, menacing, 999, rhetoric, menacing}});   // an unknown rank twice, an auto-granted rank, a rank twice
    r.skill_ranks.push_back({424242, {1, 2}});                                    // a tree that is none
    svc::ActionbarSlot ok;
    ok.bank = 0;
    ok.slot = 4;
    ok.use_type = 1;
    ok.ability_id = content::kGuidSprint;
    svc::ActionbarSlot far = ok;
    far.bank = 99;
    svc::ActionbarSlot empty = ok;
    empty.slot = 5;
    empty.use_type = 0;
    svc::ActionbarSlot guid = ok;
    guid.slot = 6;
    guid.use_type = 3;
    guid.item_guid = "not 32 digits";
    svc::ActionbarSlot rarity = ok;   // the character service's CHECK is 0-15; the narrowing cast to the wire's byte must not turn 256 into a valid 0
    rarity.slot = 7;
    rarity.use_type = 3;
    rarity.item_rarity = 200;
    svc::ActionbarSlot wrapped = rarity;
    wrapped.slot = 8;
    wrapped.item_rarity = 256;
    svc::ActionbarSlot combo = ok;
    combo.slot = 9;
    combo.combo_button = 16;
    r.action_bar = {ok, far, empty, guid, rarity, wrapped, combo};
    Harness h(r);
    CHECK(h.s->talents()->purchased(bard) == std::vector<int64_t>{menacing} && h.s->talents()->purchased().size() == 1, "the join keeps the ranks the catalog knows, once each, in order (Menacing alone)");
    bool noted = false;
    for (const std::string& n : h.s->setup_notes()) noted = noted || n.find("stored rank(s)") != std::string::npos;
    CHECK(noted, "...and says what it left out");
    CHECK(h.s->action_bar().at(0, 4) && h.s->action_bar().size() == 2 && h.s->action_bar().at(0, 6) && !h.s->action_bar().at(0, 5), "the bar keeps the slots that are slots: a bank out of range and an empty slot are left out, a bad item guid is a zero guid");
    CHECK(!h.s->action_bar().at(0, 7) && !h.s->action_bar().at(0, 8) && !h.s->action_bar().at(0, 9),
          "...a rarity of 200, a rarity of 256 (a byte's 0) and a combo button of 16 are left out too (the service would refuse the whole save)");
    CHECK(h.mirror.unreadable == 0 && !h.s->failed() && client_list(h, bard).size() == 3, "the session joins and the client's list of the tree is the granted ranks and Menacing");
}

void run_items_session_talents_tests() {
    test_d1s2_join();
    test_d1s2_purchase();
    test_d1s2_passives();
    test_d1s2_refusals();
    test_d1s2_bar();
    test_d1s2_join_bar_lists_the_weapon_bank_three_times();
    test_d1s2_purchase_reply_waits_84_ms();
    test_d1s2_purchase_sets_have_their_own_allowance();
    test_d1s2_level_grants();
    test_d1s2_class_change();
    test_d1s2_relog();
    test_d1s2_talent_slots();
    test_d1s2_weapon_swap();
    test_d1s2_weapon_swap_clears_the_swing_gap();
    test_weapon_ranks_follow_the_hand();
    test_d1s2_shapes();
    test_d1s2_stored_garbage();
    test_d1s2_regeneration();
}
