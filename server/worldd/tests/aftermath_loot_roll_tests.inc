// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_loot_roll_tests.inc: the corpse's side of a group's loot rolls (included by test_worldd_aftermath.cpp, after aftermath_group_loot_tests.inc whose hook it uses)
//
//  The module knows no groups and no sessions: the hook's allotment says which stacks the group rolls for, with the rules of the death and the members who share the corpse, and the corpse
//  keeps them.  A roll is begun on a stack (it is then marked as being rolled), and ends by the stack going to its winner (taken), staying in the corpse as the winner's alone, or being free
//  again.  The corpse is not closed while a roll is open on it, stays 60 s after a roll that left a stack in it, and a roll that nobody ended is taken away by the tick, with its stack free.
// ============================================================================

void test_group_loot_rolls_on_a_corpse(Fixture& f) {
    std::printf("the corpse's side of the group's rolls: what it keeps, when a stack is rolled for, a roll's begin and end, the corpse waiting for it\n");
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    Rig rig88(4, 5, {});
    combat_rig::FakePlayer p88(rig88, 88, combat::Vec3{600, 0, 1098});
    p88.guid = {0x22220001u, 0x22220002u, 0x22220003u, 0x22220004u};
    s.world->add_player(&p88);

    CapTables t;
    const int64_t three = t.table_of({kCapGearA, kCapGlint, kCapRecipe});
    combat::RewardBook book(*f.catalog, std::move(t.tables), 0);
    combat::AftermathConfig cfg;
    cfg.seed = 5;
    combat::Aftermath after(s.w.registry, *s.world, &book, [&s] { return s.guids.next(); }, cfg);
    after.set_quality_of([](int64_t) { return 1; });
    after.set_equipment_of(cap_fake_gear);
    after.set_name_of([](int64_t item) { return std::to_string(item); });
    after.set_rarity_of([](int64_t item, int) { return item == kCapGearA ? 4 : item == kCapRecipe ? 1 : 0; });
    content::CurrencyData glint;
    glint.tiers.push_back({5000, "TestGlint", 1000000});
    glint.defs.push_back({6001, "TestGlint0", 5000, 0, kCapGlint, 10});
    glint.defs.push_back({6002, "TestGlint1", 5000, 1, kGlLootGlint2, 0});
    std::string why;
    const auto currencies = items::CurrencyTable::from(glint, why);
    CHECKF(currencies.has_value(), "(the made Glint tier: %s)", why.c_str());
    if (!currencies) return;
    after.set_currencies(&*currencies);
    after.install();

    // the hook: both fighters share the corpse; the gear is rolled by Need or Greed (2), the recipe by Roll or Pass (1), the Glint is not rolled
    GroupLootHook hook;
    hook.answer = combat::LootSide{};
    hook.answer->winners = {77, 88};
    hook.answer->allot = [&](const std::vector<combat::LootStackFacts>& stacks) {
        combat::LootAllotment a;
        for (size_t i = 0; i < stacks.size(); ++i) a.rolls.push_back(stacks[i].glint ? 0 : stacks[i].rarity == 4 ? 2 : 1);
        a.rules = {0, 2, 2, 2, 2, 2, 2, 2};
        a.sharers = {p88.character_guid(), s.player->character_guid()};
        return a;
    };
    after.set_loot_side(hook.fn());
    static int spot = 0;
    const auto kill = [&](const std::vector<int64_t>& tables) {
        const uint64_t id = s.wolf(10, 9000.0 + 400.0 * (++spot));
        if (!id) return uint64_t{0};
        s.w.registry.modify(id, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = tables; });
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -10.0});
        s.world->apply_hit_to_npc(id, 88, r, s.now);
        s.kill(id, 77);
        return id;
    };
    const std::array<uint32_t, 4> nobody{};
    using End = combat::Aftermath::RollEnd;
    const auto roll_for = [&](uint64_t id, size_t slot, double at, loot::RollMethod method = loot::RollMethod::NeedOrGreed) {
        const combat::Corpse* c = after.corpse_of(id);
        loot::RollStack stack;
        stack.corpse = id;
        stack.slot = slot;
        stack.item_guid = loot::Guid{static_cast<uint32_t>(id), static_cast<uint32_t>(slot), 5u, 6u};
        stack.item = c && slot < c->loot.size() ? c->loot[slot].item : 0;
        stack.quantity = c && slot < c->loot.size() ? c->loot[slot].quantity : 0;
        return loot::Roll(stack, method, after.rolls().next_transaction(), {{p88.character_guid(), "a"}, {s.player->character_guid(), "b"}}, at, loot::kRollSeconds);
    };

    // what the corpse keeps
    const uint64_t first = kill({three});
    const combat::Corpse* c = after.corpse_of(first);
    CHECK(c && c->parts && c->loot.size() == 3, "a kill by two fighters of a group: a corpse with the gear, the Glint and the recipe");
    if (!c || c->loot.size() != 3) return;
    const double died = c->died_at;
    CHECK(c->loot[0].roll == 2 && c->loot[1].roll == 0 && c->loot[2].roll == 1, "each stack keeps the method the group rolls for it by (0: not rolled)");
    CHECK(!c->loot[0].rolling && !c->loot[0].claim.holder[0] && c->share.members.size() == 2 && c->share.members[0] == p88.character_guid() && c->share.rules[0] == 0 && c->share.rules[1] == 2 && c->share.rules[7] == 2,
          "the corpse keeps the members who share it and the rules of the death");
    CHECK(c->to_roll(0, died) && !c->to_roll(1, died) && c->to_roll(2, died + 59.9) && !c->to_roll(0, died + 60.0) && !c->to_roll(2, died + 60.0) && !c->to_roll(9, died),
          "a stack is rolled for until 60 s after the death (59.9 s yes, 60 s no), a Glint stack and a slot that is none never");
    CHECK(c->has_roll(died) && c->has_roll(died + 59.9) && !c->has_roll(died + 60.0), "the corpse has a stack to roll for until then, and the window carries the rules only then");
    // a corpse nobody's group shares: nothing is rolled and nothing is kept
    hook.answer->allot = nullptr;
    const uint64_t plain = kill({three});
    const combat::Corpse* pc = after.corpse_of(plain);
    CHECK(pc && pc->loot.size() == 3 && !pc->share.shared() && !pc->has_roll(died) && pc->loot[0].roll == 0, "a corpse whose side gave no allotment: nothing is rolled, no share is kept");
    // a hook that makes fewer marks than there are stacks: the rest are not rolled
    hook.answer->allot = [&](const std::vector<combat::LootStackFacts>&) {
        combat::LootAllotment a;
        a.rolls = {2};
        return a;
    };
    const uint64_t shorter = kill({three});
    const combat::Corpse* sc = after.corpse_of(shorter);
    CHECK(sc && sc->loot.size() == 3 && sc->loot[0].roll == 2 && sc->loot[1].roll == 0 && sc->loot[2].roll == 0, "marks for fewer stacks than there are leave the rest unrolled");

    // beginning a roll
    CHECK(!after.begin_roll(roll_for(first, 1, s.now), s.now), "the Glint stack is not rolled for: no roll begins on it");
    CHECK(!after.begin_roll(roll_for(first, 7, s.now), s.now) && !after.begin_roll(roll_for(9999, 0, s.now), s.now), "nor on a slot that is none, nor on a corpse that is none");
    CHECK(!after.begin_roll(roll_for(first, 0, died + 60.0), died + 60.0), "60 s after the death no roll begins: the stack is free");
    CHECK(after.rolls().empty(), "(none of those left a roll in the book)");
    CHECK(after.begin_roll(roll_for(first, 0, died + 10.0), died + 10.0), "a roll begins on the gear stack");
    CHECK(c->loot[0].rolling && after.rolls().open_on(first) && after.rolls().find(first, 0) != nullptr && c->to_roll(0, died + 100.0), "it is marked as being rolled, the book holds it, and a stack being rolled stays rolled for after the 60 s");
    CHECK(!after.begin_roll(roll_for(first, 0, died + 11.0), died + 11.0) && after.rolls().size() == 1, "a second roll for the same stack does not begin: two starts make one roll");
    CHECK(after.begin_roll(roll_for(first, 2, died + 12.0, loot::RollMethod::RollOrPass), died + 12.0) && after.rolls().size() == 2, "the recipe stack has a roll of its own at the same time");
    // a stack that was taken is not rolled for
    const uint64_t taken = kill({three});
    const combat::LootStack* gone = after.take(taken, 0);
    CHECK(gone != nullptr && !after.begin_roll(roll_for(taken, 0, died + 1.0), died + 1.0), "a stack that was taken is not rolled for");
    after.put_back(taken, 0);

    // the corpse waits for its rolls: a roll that began at 55 s ends at 120 s and the corpse closes at 120 s
    const uint64_t late = kill({three});
    const combat::Corpse* lc = after.corpse_of(late);
    CHECK(lc != nullptr, "the kill with the late roll leaves a corpse");
    if (!lc) return;
    const double late_died = lc->died_at;
    CHECK(after.begin_roll(roll_for(late, 0, late_died + 55.0), late_died + 55.0), "a roll begins at 55 s");
    after.tick(late_died + 121.0);   // (the corpse's own time is 120 s: the roll's last moment is 120 s and its stale time 130 s)
    CHECK(after.corpse_of(late) != nullptr && after.rolls().open_on(late), "the corpse is not closed at its time while the roll is open");
    lc = after.corpse_of(late);   // (read again after the tick: a corpse that closed must fail a check, not be read)
    CHECK(lc != nullptr, "the corpse is there after the tick");
    if (!lc) return;
    after.end_roll(late, 0, End::Free, nobody, late_died + 121.0);
    CHECK(!after.rolls().open_on(late) && !lc->loot[0].rolling && lc->loot[0].roll == 0 && lc->loot[0].claim.free(), "everyone passed: the roll leaves the book and the stack is free (and never rolled for again)");
    CHECK(lc->close_at >= late_died + 121.0 + loot::kHolderSeconds, "the stack that stays keeps the corpse 60 s more");
    after.tick(late_died + 150.0);
    CHECK(after.corpse_of(late) != nullptr, "so the corpse is still there 29 s after the roll");
    after.tick(late_died + 181.5);
    CHECK(after.corpse_of(late) == nullptr, "and gone after its 60 s");

    // a stack kept for the winner: his alone for as long as the corpse lies
    const uint64_t kept = kill({three});
    const combat::Corpse* kc = after.corpse_of(kept);
    CHECK(kc != nullptr, "the kill with the kept stack leaves a corpse");
    if (!kc) return;
    const double kept_died = kc->died_at;
    CHECK(after.begin_roll(roll_for(kept, 0, kept_died + 5.0), kept_died + 5.0), "a roll begins on the corpse's gear");
    after.end_roll(kept, 0, End::Kept, p88.character_guid(), kept_died + 70.0);
    const loot::Claim claim = kc->loot[0].claim;
    CHECK(claim.holder == p88.character_guid() && claim.kept && claim.free_at == loot::kNever && !kc->loot[0].taken && !kc->loot[0].rolling && kc->loot[0].roll == 0,
          "the stack stays in the corpse as the winner's: kept, never free, taken by nobody");
    const auto here = [](const loot::Guid&) { return true; };
    CHECK(loot::may_take(claim, p88.character_guid(), kept_died + 1.0e6, here) && !loot::may_take(claim, s.player->character_guid(), kept_died + 1.0e6, here) &&
              !loot::may_take(claim, s.player->character_guid(), kept_died + 1.0e6),
          "he may take it at any time, and the other member may not, however long the corpse lies, whether or not the winner is known to be in the world");
    CHECK(kc->close_at >= kept_died + 70.0 + loot::kHolderSeconds && !kc->to_roll(0, kept_died + 1.0), "it keeps the corpse 60 s, and a kept stack is not rolled for again");

    // a roll whose winner's stack was taken: nothing is held and the corpse's time is not touched
    const uint64_t won = kill({three});
    const combat::Corpse* wc = after.corpse_of(won);
    CHECK(wc != nullptr, "the kill with the won stack leaves a corpse");
    if (!wc) return;
    const double won_died = wc->died_at, close_before = wc->close_at;
    CHECK(after.begin_roll(roll_for(won, 0, won_died + 5.0), won_died + 5.0), "a roll begins on another corpse's gear");
    const combat::LootStack* given = after.take(won, 0);
    after.end_roll(won, 0, End::Won, nobody, won_died + 30.0);
    CHECK(given != nullptr && wc->loot[0].taken && !wc->loot[0].rolling && wc->loot[0].roll == 0 && after.rolls().find(won, 0) == nullptr && wc->close_at == close_before,
          "a stack that went to the winner (taken) leaves the book and the corpse's time is as it was");

    // a roll nobody ended is taken away: its stack is free, and the corpse is not held for it
    const uint64_t stale = kill({three});
    const combat::Corpse* tc = after.corpse_of(stale);
    CHECK(tc != nullptr, "the kill with the stale roll leaves a corpse");
    if (!tc) return;
    const double stale_died = tc->died_at;
    CHECK(after.begin_roll(roll_for(stale, 0, stale_died + 5.0), stale_died + 5.0), "a roll begins");
    const double last = stale_died + 5.0 + loot::kRollSeconds + loot::kRollAirSeconds + loot::kRollStaleSeconds;
    after.tick(last - 0.1);
    tc = after.corpse_of(stale);   // (read again after each tick)
    CHECK(tc && tc->loot[0].rolling && after.rolls().open_on(stale), "0.1 s before the roll's time, its air and the stale time are over, it is still there");
    after.tick(last);
    tc = after.corpse_of(stale);
    CHECK(tc && !tc->loot[0].rolling && !after.rolls().open_on(stale) && tc->loot[0].roll == 0 && tc->loot[0].claim.free() && tc->close_at >= last + loot::kHolderSeconds,
          "no player ended it: the tick takes it away, the stack is free and the corpse stays 60 s");
    // a corpse with no roll closes by its own time as ever
    const uint64_t closing = kill({three});
    const combat::Corpse* cc = after.corpse_of(closing);
    CHECK(cc != nullptr, "the last kill leaves a corpse");
    if (!cc) return;
    after.tick(cc->died_at + cfg.loot_corpse_seconds + 0.5);
    CHECK(after.corpse_of(closing) == nullptr, "a corpse with no roll on it closes at its own time");
}
