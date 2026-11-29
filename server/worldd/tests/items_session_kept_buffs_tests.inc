// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_kept_buffs_tests.inc: the buffs that stay through a logout (migration 0038), through a whole session
//
//  A character eats, drinks, uses an elixir and reads a scroll (and drinks a potion), its session ends, and a new session joins after some time away (in a world with another
//  clock: a server that was restarted).  The saved effects are what the sink got with the bags; the new session's first CurrentEffects update carries the buffs that stay, with the
//  time they had left less the time away, and the stats they raise at the numbers the first session worked out.
//  The test's wall clock is PlayerSession::wall_clock_for_test: the harness's own time on top of a base and the time spent away.
//  Registered with AOC_REGISTER_TEST; included from items_session_registered.inc.
// ============================================================================

namespace kb {

inline constexpr int64_t kConstitutionEffect = 6064630560632275141ll;   // Consumable_Scroll_Constitution_T1: Constitution +26, 10,800 s

/// The test's wall clock (Unix milliseconds): a base, the time spent away, and the running harness's own time.
struct Wall {
    int64_t                  base_ms = 1'800'000'000'000ll;
    int64_t                  away_ms = 0;
    const Clock::time_point* t = nullptr;
    int64_t now() const { return base_ms + away_ms + (t ? std::chrono::duration_cast<std::chrono::milliseconds>(*t - t0).count() : 0); }
};

/// Puts a Wall in PlayerSession::wall_clock_for_test for the length of a test.
struct WallScope {
    explicit WallScope(Wall& w) { PlayerSession::wall_clock_for_test = [&w] { return w.now(); }; }
    ~WallScope() { PlayerSession::wall_clock_for_test = nullptr; }
    WallScope(const WallScope&) = delete;
    WallScope& operator=(const WallScope&) = delete;
};

/// One use of the item in bag slot `slot`: the item, the trigger and the hit request in one datagram, the eating or drinking runs its course, the client ends the use.
static bool use(Harness& h, int slot, int64_t ability, int64_t hit, uint32_t guid, int32_t id) {
    const svc::InventoryItem* item = h.s->inventory().at(Bag, slot);
    if (!item) return false;
    const bs::PlayerSetup& setup = h.s->bootstrap().setup();
    std::vector<fake::Bunch> sent;
    sent.push_back(h.client.actor(h.pawn_ch, item_used(3, slot, guid_n(guid)), true));
    sent.push_back(h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, ability, id, slot, items::to_instance(*item), 3), true));
    if (hit != 0) sent.push_back(h.client.actor(h.pawn_ch, hit_request_for(setup, ability, kSelfTargetingGuid, hit), true));
    h.client_sends(std::move(sent));
    for (int i = 0; i < 110; ++i) h.step();   // 2.2 s: the eating or drinking runs its course
    const int64_t server = h.s->pipeline() ? h.s->pipeline()->instance_of(id) : -1;
    if (server >= 0) {
        h.client_sends({h.client.actor(h.pawn_ch, end_ability(setup, server), true)});   // the bar completes: the client ends its use
        for (int i = 0; i < 15; ++i) h.step();
    }
    return true;
}

/// The row of an effect in a save, or null.
static const svc::SavedEffect* row_of(const std::vector<svc::SavedEffect>& rows, int64_t effect) {
    for (const svc::SavedEffect& r : rows)
        if (r.effect_guid == effect) return &r;
    return nullptr;
}

/// The value of a stat in a row's mods, or -1 when it has none for that stat.
static double mod_of(const svc::SavedEffect& row, int64_t stat) {
    for (const svc::SavedEffectMod& m : row.mods)
        if (m.stat_guid == stat) return m.value;
    return -1;
}

/// A character of level 25 with the bag of `items` after its worn gear.
static svc::Character carrying(const std::vector<svc::InventoryItem>& bag) {
    svc::Character rec = cyb_record();
    rec.level = 25;
    std::vector<svc::InventoryItem> items;
    for (const auto& it : rec.items)
        if (it.container == Worn) items.push_back(it);
    for (const auto& it : bag) items.push_back(it);
    rec.items = items;
    return rec;
}

/// The seconds a buff has left as the client reads them at the end of the harness's last step: start + duration - the effects' clock now.
static double client_time_left(const Harness& h, const Mirror::EffectSeen& e) {
    const AbilityPipeline* p = h.s->pipeline();
    return e.start + static_cast<double>(e.duration) - bs::effect_clock(p->world_time_at_zero() + p->now());
}

static double seconds_since_start(const Harness& h) { return std::chrono::duration<double>(h.t - t0).count(); }

}  // namespace kb

void test_kept_buffs_come_back_after_a_logout_and_a_restart() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Kept buffs: a logout and a restart: skipped (no real content.db)\n");
        return;
    }
    std::printf("Kept buffs: a scroll, an elixir, a drink and a meal stay through a logout and a restart, a potion does not\n");
    kb::Wall wall;
    kb::WallScope scope(wall);
    svc::InventoryItem elixir = make_item(Bag, 5, gc::kHerbalismElixir, 811, 2);
    elixir.quality = 6;   // Uncommon: the elixir's numbers come from its stat block at this quality
    svc::InventoryItem salad = make_item(Bag, 7, gc::kFreshSalad, 813, 1);
    salad.quality = 71;   // Legendary
    const svc::Character rec = kb::carrying({make_item(Bag, 4, gc::kConstitutionScroll, 810, 1), elixir, make_item(Bag, 6, gc::kAlchemicalAmber, 812, 1), salad,
                                             make_item(Bag, 8, gc::kMightPotion, 814, 1)});
    auto first = std::make_unique<Harness>(rec, true, true, path);
    Harness& h1 = *first;
    wall.t = &h1.t;
    const sg::CharacterStats* cs1 = h1.s->character_stats();
    CHECK(cs1 && h1.mirror.unreadable == 0 && !h1.s->failed(), "(joined)");
    if (!cs1) return;
    const auto stat_of = [](const sg::CharacterStats* cs, int64_t stat) { return cs->find(stat) ? cs->find(stat)->value : -1.0f; };
    const float con0 = stat_of(cs1, gc::kConstitution), herb0 = stat_of(cs1, gc::kHerbalismQuantityRating), alch0 = stat_of(cs1, gc::kAlchemyRarityRating),
                crit0 = stat_of(cs1, gc::kMagicalCriticalPowerRating), phys0 = stat_of(cs1, gc::kPhysicalPowerRating);
    CHECK(kb::use(h1, 4, gc::kConstitutionAbility, gc::kConstitutionHit, 810, 91) && kb::use(h1, 5, gc::kHerbalismAbility, gc::kHerbalismHit, 811, 92) &&
              kb::use(h1, 6, gc::kAlchemicalAmberAbility, gc::kAlchemicalAmberHit, 812, 93) && kb::use(h1, 7, gc::kFreshSaladAbility, gc::kFreshSaladHit, 813, 94) &&
              kb::use(h1, 8, gc::kMightAbility, 0, 814, 95),
          "the scroll, the elixir, the drink, the meal and the potion are used");
    CHECK(effect_of(h1, kb::kConstitutionEffect) && effect_of(h1, gc::kHerbalismEffect) && effect_of(h1, gc::kAlchemicalAmberEffect) && effect_of(h1, gc::kFreshSaladEffect) &&
              effect_of(h1, gc::kMightEffect),
          "all five buffs are on the pawn");
    CHECK(stat_of(cs1, gc::kConstitution) == con0 + 26.0f && stat_of(cs1, gc::kHerbalismQuantityRating) == herb0 + 458.0f && stat_of(cs1, gc::kAlchemyRarityRating) == alch0 + 296.0f &&
              stat_of(cs1, gc::kMagicalCriticalPowerRating) == crit0 + 1184.0f && stat_of(cs1, gc::kPhysicalPowerRating) >= phys0 + 311.0f,
          "the stats are up: Constitution +26, Herbalism +458 (the Uncommon elixir's), Alchemy +296, MagicalCriticalPower +1,184, PhysicalPower +311 or more (the Legendary meal's, and the potion's)");
    const AbilityPipeline* pipe1 = h1.s->pipeline();
    CHECK(pipe1 != nullptr, "(the pipeline runs)");
    if (!pipe1) return;
    const auto kept = pipe1->kept_effects();
    std::printf("    the pipeline keeps %zu effects\n", kept.size());
    CHECK(kept.size() == 4, "the pipeline keeps four: the scroll's, the elixir's, the drink's and the meal's; the potion's is not among them");

    // the logout: one hand-over with the items, and the kept effects in it
    const size_t saves_before = h1.sink.inventories.size();
    const int64_t wall_at_logout = wall.now();
    const double left_scroll = pipe1->effect_end(kb::kConstitutionEffect).value_or(0) - pipe1->now();
    const double left_elixir = pipe1->effect_end(gc::kHerbalismEffect).value_or(0) - pipe1->now();
    const double left_amber = pipe1->effect_end(gc::kAlchemicalAmberEffect).value_or(0) - pipe1->now();
    const double left_salad = pipe1->effect_end(gc::kFreshSaladEffect).value_or(0) - pipe1->now();
    const uint64_t start_scroll_h1 = static_cast<uint64_t>(effect_of(h1, kb::kConstitutionEffect)->start);
    h1.s->finish("the player logged out");
    CHECK(h1.sink.inventories.size() == saves_before + 1 && h1.sink.effects_saved.size() == h1.sink.inventories.size(), "the end of the session hands the bags over once, and the kept effects went with them in the same call");
    const std::vector<svc::SavedEffect> saved = h1.sink.effects_saved.back();
    std::printf("    saved at the logout: %zu effects; time left: scroll %.2f s, elixir %.2f s, drink %.2f s, meal %.2f s\n", saved.size(), left_scroll, left_elixir, left_amber, left_salad);
    CHECK(saved.size() == 4 && !kb::row_of(saved, gc::kMightEffect), "four rows, and none is the potion's");
    const svc::SavedEffect* r_scroll = kb::row_of(saved, kb::kConstitutionEffect);
    const svc::SavedEffect* r_elixir = kb::row_of(saved, gc::kHerbalismEffect);
    const svc::SavedEffect* r_amber = kb::row_of(saved, gc::kAlchemicalAmberEffect);
    const svc::SavedEffect* r_salad = kb::row_of(saved, gc::kFreshSaladEffect);
    CHECK(r_scroll && r_elixir && r_amber && r_salad, "the scroll's, the elixir's, the drink's and the meal's rows are there");
    if (!(r_scroll && r_elixir && r_amber && r_salad)) return;
    CHECK(r_scroll->end_ms == wall_at_logout + std::llround(left_scroll * 1000.0) && r_scroll->duration_ms == 10'800'000 && r_scroll->stacks == 1,
          "the scroll: it ends at the wall time that is its time left from now, it lasts 10,800 s in all, one stack");
    CHECK(r_elixir->end_ms == wall_at_logout + std::llround(left_elixir * 1000.0) && r_elixir->duration_ms == 3'600'000 && r_salad->duration_ms == 3'600'000 && r_amber->duration_ms == 3'600'000,
          "the elixir, the drink and the meal last 3,600 s in all, and each ends at the wall time that is its time left");
    CHECK(kb::mod_of(*r_scroll, gc::kConstitution) == 26.0 && kb::mod_of(*r_elixir, gc::kHerbalismQuantityRating) == 458.0 && kb::mod_of(*r_amber, gc::kAlchemyRarityRating) == 296.0 &&
              kb::mod_of(*r_amber, gc::kMagicalCriticalPowerRating) == 1184.0,
          "the mods are the numbers the session worked out at the item's quality: +26, +458 (Uncommon), +296 and +1,184");
    CHECK(r_scroll->item_record_id == gc::kConstitutionScroll && r_scroll->item_quality == 1 && r_elixir->item_record_id == gc::kHerbalismElixir && r_elixir->item_quality == 6 &&
              r_salad->item_record_id == gc::kFreshSalad && r_salad->item_quality == 71,
          "each row names the item it came from and its quality (the elixir's Uncommon 6, the meal's Legendary 71)");
    CHECK(r_amber->next_tick_ms.has_value() && *r_amber->next_tick_ms >= 0 && *r_amber->next_tick_ms <= 1000 && !r_scroll->next_tick_ms.has_value(),
          "the drink ticks (its next tick is due within its second), the scroll does not");
    bool all_ahead = true;
    for (const svc::SavedEffect& e : saved) all_ahead = all_ahead && e.end_ms > wall_at_logout && e.end_ms < wall_at_logout + 11'000'000;
    CHECK(all_ahead, "every end is a wall time ahead of the logout (and not a number of the effects' clock)");

    // fifteen minutes away, and the world has another clock: the new session's first update carries them
    const int64_t away_ms = 900'000;
    wall.away_ms = (wall_at_logout - wall.base_ms) + away_ms;
    Clock::time_point frozen = t0;
    wall.t = &frozen;   // (the join and its first ticks read the wall clock before the harness exists: the start of the new session)
    svc::Character rec2 = kb::carrying({});
    rec2.items = h1.sink.inventories.back().items;
    rec2.effects = saved;
    auto second = std::make_unique<Harness>(rec2, true, true, path, /*prepare=*/nullptr, /*world_time_shift=*/86'400.0);
    Harness& h2 = *second;
    wall.t = &h2.t;
    const sg::CharacterStats* cs2 = h2.s->character_stats();
    CHECK(cs2 && h2.mirror.unreadable == 0 && !h2.s->failed() && h2.s->effects_restored() && h2.s->loaded_effects().empty(), "(the new session joined and put the buffs back)");
    if (!cs2) return;
    const Mirror::EffectSeen* e_scroll = effect_of(h2, kb::kConstitutionEffect);
    const Mirror::EffectSeen* e_elixir = effect_of(h2, gc::kHerbalismEffect);
    const Mirror::EffectSeen* e_amber = effect_of(h2, gc::kAlchemicalAmberEffect);
    const Mirror::EffectSeen* e_salad = effect_of(h2, gc::kFreshSaladEffect);
    CHECK(e_scroll && e_elixir && e_amber && e_salad && !effect_of(h2, gc::kMightEffect), "the first CurrentEffects update carries the four buffs, and not the potion's");
    if (!(e_scroll && e_elixir && e_amber && e_salad)) return;
    CHECK(e_scroll->duration == 10800.0f && e_elixir->duration == 3600.0f && e_amber->duration == 3600.0f && e_salad->duration == 3600.0f, "each bar is its full length");
    const double away_s = static_cast<double>(away_ms) / 1000.0, since = kb::seconds_since_start(h2);
    const auto near_left = [&](const Mirror::EffectSeen& e, double at_logout) {
        const double expected = at_logout - away_s - since, got = kb::client_time_left(h2, e);
        std::printf("    time left: %.3f s at the logout - %.0f s away - %.3f s of the new session = %.3f s expected, the client reads %.3f s\n", at_logout, away_s, since, expected, got);
        return std::fabs(got - expected) < 0.15;
    };
    CHECK(near_left(*e_scroll, left_scroll) && near_left(*e_elixir, left_elixir) && near_left(*e_amber, left_amber) && near_left(*e_salad, left_salad),
          "start + duration - now is the time the buff had left, less the 900 s away (the time ran while the player was offline)");
    CHECK(stat_of(cs2, gc::kConstitution) == con0 + 26.0f && stat_of(cs2, gc::kHerbalismQuantityRating) == herb0 + 458.0f && stat_of(cs2, gc::kAlchemyRarityRating) == alch0 + 296.0f &&
              stat_of(cs2, gc::kMagicalCriticalPowerRating) == crit0 + 1184.0f,
          "the stats are raised by the same numbers, with no item left to read them from (the Uncommon elixir comes back at its Uncommon 458)");
    CHECK(stat_of(cs2, gc::kPhysicalPowerRating) == phys0 + 311.0f && stats_match(h2),
          "the meal's 311 Physical Power is back, the potion's is not, and the client's stat arrays are the session's");
    CHECK(static_cast<uint64_t>(e_scroll->start) != start_scroll_h1, "the item's StartTime is on the new world's clock (a server restart): it is not the old session's number");
    bool together = false;   // the update that adds the effect items also moves the stats they raise
    for (const size_t chain : h2.mirror.effect_chains) {
        for (const Mirror::StatUpdate& u : h2.mirror.stat_updates) {
            if (u.chain != chain) continue;
            for (const auto& [array, stats] : u.changed) together = together || stats.count(gc::kConstitution) != 0;
        }
    }
    CHECK(together, "the buff's stats arrive in the update that adds its effect items: they count from the first frame");
    CHECK(h2.sink.effects_saved.empty(), "(the new session has saved nothing yet: the character service still holds the rows of the first one)");

    // a relog does not move an end: after a change of the bags the second session's end gives the same rows (to the milliseconds a test's clock steps by)
    h2.request(item_used(4, 2, guid_n(102)), h2.pawn_ch);   // the chest comes off: the bags changed
    const int64_t wall_at_second_end = wall.now();
    h2.s->finish("the player logged out again");
    CHECK(!h2.sink.effects_saved.empty() && h2.sink.effects_saved.back().size() == 4, "the second session's end carries the four kept buffs");
    if (!h2.sink.effects_saved.empty()) {
        const std::vector<svc::SavedEffect>& again = h2.sink.effects_saved.back();
        bool same_ends = again.size() == 4;
        for (const svc::SavedEffect& a : again) {
            const svc::SavedEffect* before = kb::row_of(saved, a.effect_guid);
            same_ends = same_ends && before && std::llabs(a.end_ms - before->end_ms) < 150 && a.duration_ms == before->duration_ms && a.mods == before->mods && a.item_record_id == before->item_record_id &&
                        a.item_quality == before->item_quality;
        }
        CHECK(same_ends && wall_at_second_end > wall_at_logout + away_ms, "the ends, the durations, the mods and the items are the first session's: a relog moves no end by more than 150 ms");
    }
}
AOC_REGISTER_TEST(test_kept_buffs_come_back_after_a_logout_and_a_restart);

void test_a_buff_that_ended_while_away_is_gone_and_a_potion_is_not_kept() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Kept buffs: one that ended while away: skipped (no real content.db)\n");
        return;
    }
    std::printf("Kept buffs: a 300 s scroll that ended while the player was away is dropped at the login without a message\n");
    kb::Wall wall;
    kb::WallScope scope(wall);
    const svc::Character rec = kb::carrying({make_item(Bag, 4, gc::kProcessingXpScroll, 820, 1), make_item(Bag, 5, gc::kMightPotion, 821, 1)});
    auto first = std::make_unique<Harness>(rec, true, true, path);
    Harness& h1 = *first;
    wall.t = &h1.t;
    const sg::CharacterStats* cs1 = h1.s->character_stats();
    CHECK(cs1 != nullptr, "(joined)");
    if (!cs1) return;
    const float xp0 = cs1->find(gc::kProcessingXpRating)->value;
    CHECK(kb::use(h1, 4, gc::kProcessingXpAbility, gc::kProcessingXpHit, 820, 96) && kb::use(h1, 5, gc::kMightAbility, 0, 821, 97), "the 300 s scroll and the potion are used");
    CHECK(effect_of(h1, gc::kProcessingXpEffect) && effect_of(h1, gc::kMightEffect) && cs1->find(gc::kProcessingXpRating)->value == xp0 + 370.0f, "both buffs are on and the XP rating is up by 370");
    const int64_t wall_at_logout = wall.now();
    h1.s->finish("the player logged out");
    const std::vector<svc::SavedEffect> saved = h1.sink.effects_saved.empty() ? std::vector<svc::SavedEffect>{} : h1.sink.effects_saved.back();
    CHECK(saved.size() == 1 && saved[0].effect_guid == gc::kProcessingXpEffect, "only the scroll's buff is saved: no row for the potion's");
    if (saved.size() != 1) return;
    CHECK(saved[0].end_ms > wall_at_logout && saved[0].end_ms < wall_at_logout + 300'000, "it has less than its 300 s left");

    // away for 400 s: it ended while the player was offline
    wall.away_ms = (wall_at_logout - wall.base_ms) + 400'000;
    Clock::time_point frozen = t0;
    wall.t = &frozen;
    svc::Character rec2 = kb::carrying({});
    rec2.items = h1.sink.inventories.back().items;
    rec2.effects = saved;
    auto second = std::make_unique<Harness>(rec2, true, true, path, /*prepare=*/nullptr, 5000.0);
    Harness& h2 = *second;
    wall.t = &h2.t;
    svc::Character plain = kb::carrying({});
    plain.items = h1.sink.inventories.back().items;
    Harness control(plain, true, true, path, /*prepare=*/nullptr, 5000.0);   // the same character with no kept effect
    const sg::CharacterStats* cs2 = h2.s->character_stats();
    CHECK(cs2 && h2.mirror.unreadable == 0 && !h2.s->failed() && h2.s->effects_restored(), "(the new session joined)");
    if (!cs2) return;
    CHECK(effect_of(h2, gc::kProcessingXpEffect) == nullptr && h2.mirror.effect_items.size() == control.mirror.effect_items.size(), "the scroll's buff is not on the pawn: it ended while the player was away");
    CHECK(cs2->find(gc::kProcessingXpRating)->value == xp0 && stats_match(h2), "the XP rating is the plain one");
    CHECK(h2.mirror.pc_calls == control.mirror.pc_calls && h2.mirror.effects_added == control.mirror.effects_added, "no message and no effect item for it: the join is the one of a character with nothing kept");
    h2.s->finish("the player logged out");
    CHECK(h2.sink.effects_saved.empty() || h2.sink.effects_saved.back().empty(), "its row is never written back: a save after the login carries no effect");
}
AOC_REGISTER_TEST(test_a_buff_that_ended_while_away_is_gone_and_a_potion_is_not_kept);

void test_kept_buffs_are_saved_when_the_kept_set_changes() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Kept buffs: the periodic save: skipped (no real content.db)\n");
        return;
    }
    std::printf("Kept buffs: the periodic save carries them, and writes again when one ends, though no item changed\n");
    kb::Wall wall;
    kb::WallScope scope(wall);
    const svc::Character rec = kb::carrying({make_item(Bag, 4, gc::kProcessingXpScroll, 830, 1)});
    Harness h(rec, true, true, path);
    wall.t = &h.t;
    CHECK(kb::use(h, 4, gc::kProcessingXpAbility, gc::kProcessingXpHit, 830, 98) && effect_of(h, gc::kProcessingXpEffect), "the 300 s scroll is used");
    CHECK(h.sink.effects_saved.empty(), "(a change does not save at once: the interval's save does)");
    h.step(seconds(61));
    CHECK(h.sink.effects_saved.size() == 1 && h.sink.effects_saved[0].size() == 1 && h.sink.effects_saved[0][0].effect_guid == gc::kProcessingXpEffect, "after 60 s the save carries the buff");
    h.step(seconds(61));
    CHECK(h.sink.effects_saved.size() == 1, "60 s later, with nothing changed (the buff only ran down): no new save");
    h.step(seconds(61));
    h.step(seconds(61));
    CHECK(h.sink.effects_saved.size() == 1, "(still nothing, 245 s in)");
    h.step(seconds(61));   // 306 s: the scroll ended at about 302 s
    CHECK(effect_of(h, gc::kProcessingXpEffect) == nullptr, "(the buff ended)");
    CHECK(h.sink.effects_saved.size() == 2 && h.sink.effects_saved[1].empty(), "its end is a change of the kept set: the next periodic save carries none, though no item changed");
    h.s->finish("the player logged out");
    CHECK(h.sink.effects_saved.size() == 3 && h.sink.effects_saved[2].empty(), "and the end of the session saves the bags once more, with none");
}
AOC_REGISTER_TEST(test_kept_buffs_are_saved_when_the_kept_set_changes);

void test_a_session_that_ends_before_its_first_tick_keeps_what_the_login_loaded() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Kept buffs: a session that ends at once: skipped (no real content.db)\n");
        return;
    }
    std::printf("Kept buffs: a session that ends before its first tick does not erase what the character kept\n");
    kb::Wall wall;
    kb::WallScope scope(wall);
    Clock::time_point frozen = t0;
    wall.t = &frozen;
    svc::Character rec = kb::carrying({});
    svc::SavedEffect row;
    row.effect_guid = gc::kProcessingXpEffect;
    row.stacks = 1;
    row.end_ms = wall.now() + 200'000;
    row.duration_ms = 300'000;
    row.mods = {{gc::kProcessingXpRating, 370.0}};
    svc::SavedEffect old = row;   // (a row that ended while the player was away is not written back)
    old.effect_guid = kb::kConstitutionEffect;
    old.end_ms = wall.now() - 1000;
    rec.effects = {row, old};
    Harness h(rec, true, true, path, /*prepare=*/nullptr, 0.0, /*settle_now=*/false);
    CHECK(!h.s->effects_restored() && h.s->loaded_effects().size() == 2, "(joined, no tick yet: the login's two rows wait for the pipeline)");
    h.s->finish("the player quit at once");
    CHECK(h.sink.inventories.empty() && h.sink.effects_saved.empty(), "nothing changed, so nothing is saved: the character service still holds its rows");
    // the same, with the bags changed so that the end does save them: the rows go back as they were, the ended one not
    Harness g(rec, true, true, path, /*prepare=*/nullptr, 0.0, /*settle_now=*/false);
    CHECK(g.s->gm_give_item(g.conn, gc::kConstitutionScroll, 1, g.t, "the test").ok && g.s->inventory_changed(), "(a game master gives the character a scroll before the first tick: the bags changed)");
    g.s->finish("the player quit at once");
    CHECK(g.sink.effects_saved.size() == 1 && g.sink.effects_saved[0].size() == 1 && g.sink.effects_saved[0][0] == row, "a save made before the first tick carries the loaded row as it was, and leaves out the one that ended");
}
AOC_REGISTER_TEST(test_a_session_that_ends_before_its_first_tick_keeps_what_the_login_loaded);

// ---- a second login over a session that is still in the world (the endpoint's take-over) ----------------------------------------------------------------------------------------
//
//  The record a second login reads was read when the login began: it can be as old as the old session's last periodic save.  The endpoint builds the new session from what the old session
//  holds (its items, its position, its lists), and the buffs that stay through a logout are part of that: a scroll used after the read is gone from the carried bags, so the record's rows
//  (none) would be the last word on it.  Through the endpoint, with a real CharacterSaver on a fake character service that keeps the rows each SaveInventory named.

namespace kb {

/// The endpoint's clock goes on in steps of 20 ms, the client sending empty datagrams: the join's replies, an eating or a drinking and a session in the world.
static void run_endpoint(Endpoints& e, Joined& j, const Address& addr, Clock::time_point& now, int steps) {
    for (int i = 0; i < steps; ++i) {
        now += milliseconds(20);
        exchange(*e.rig, j, addr, {}, now);
    }
}

/// kb::use through the endpoint: the item, the trigger and the hit request in one datagram, the use runs its course (2.2 s), the client ends it.
static bool use_in_world(Endpoints& e, Joined& j, const Address& addr, Clock::time_point& now, int slot, int64_t ability, int64_t hit, uint32_t guid, int32_t id) {
    const PlayerSession* p = e.rig->ep.player_at(addr);
    const svc::InventoryItem* item = p ? p->inventory().at(Bag, slot) : nullptr;
    if (!item) return false;
    const bs::PlayerSetup& setup = p->bootstrap().setup();
    const uint32_t ch = p->channel_of(bs::Role::Pawn);
    std::vector<fake::Bunch> sent;
    sent.push_back(j.client->actor(ch, item_used(3, slot, guid_n(guid)), true));
    sent.push_back(j.client->actor(ch, trigger_with_item(setup.guids.ability, ability, id, slot, items::to_instance(*item), 3), true));
    if (hit != 0) sent.push_back(j.client->actor(ch, hit_request_for(setup, ability, kSelfTargetingGuid, hit), true));
    now += milliseconds(20);
    exchange(*e.rig, j, addr, std::move(sent), now);
    run_endpoint(e, j, addr, now, 110);
    const int64_t server = p->pipeline() ? p->pipeline()->instance_of(id) : -1;
    if (server >= 0) {
        now += milliseconds(20);
        exchange(*e.rig, j, addr, {j.client->actor(ch, end_ability(setup, server), true)}, now);
        run_endpoint(e, j, addr, now, 15);
    }
    return true;
}

/// The Constitution scroll's buff as the character service holds it, `left_ms` from now on the test's wall clock.
static svc::SavedEffect scroll_row(const Wall& wall, int64_t left_ms) {
    svc::SavedEffect row;
    row.effect_guid = kConstitutionEffect;
    row.stacks = 1;
    row.end_ms = wall.now() + left_ms;
    row.duration_ms = 10'800'000;
    row.mods = {{gc::kConstitution, 26.0}};
    return row;
}

/// The client of `j` closes its connection and the endpoint finishes the session; the saver's queue is flushed.
static void quit_and_flush(Endpoints& e, Joined& j, const Address& addr, Clock::time_point& now) {
    now += milliseconds(20);   // (the session's end reads the time its buffs have left from its last step: it is one step behind, as in the game)
    exchange(*e.rig, j, addr, {j.client->close_channel()}, now);
    now += seconds(1);
    e.rig->ep.tick(now);
    e.saver->flush(seconds(3));
}

}  // namespace kb

void test_a_second_login_carries_a_buff_used_since_the_record_was_read() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Kept buffs: a second login over a playing session: skipped (no real content.db)\n");
        return;
    }
    std::printf("Kept buffs: a second login takes over a scroll's buff used after the login's read, and the new session's end writes it with the bags\n");
    kb::Wall wall;
    kb::WallScope scope(wall);
    Clock::time_point now = t0;
    wall.t = &now;
    Endpoints e(true, path);
    Rig& rig = *e.rig;
    const svc::Character rec = kb::carrying({make_item(Bag, 4, gc::kConstitutionScroll, 840, 1)});   // (the record every login reads: the scroll in the bag, no buff)
    Joined a = handshake(rig, kA, now);
    join_world(rig, a, kA, rec, now);
    now += milliseconds(100);
    kb::run_endpoint(e, a, kA, now, 150);
    const PlayerSession* pa = rig.ep.player_at(kA);
    CHECK(pa && pa->pipeline() && pa->effects_restored() && pa->pipeline()->kept_effects().empty() && pa->inventory().at(Bag, 4), "(session A is in the world with the scroll in its bag and no buff)");
    if (!pa || !pa->pipeline()) return;
    CHECK(kb::use_in_world(e, a, kA, now, 4, gc::kConstitutionAbility, gc::kConstitutionHit, 840, 99), "A uses the scroll");
    const std::vector<AbilityPipeline::KeptEffect> held = pa->pipeline()->kept_effects();
    CHECK(held.size() == 1 && held[0].effect == kb::kConstitutionEffect && !pa->inventory().at(Bag, 4), "A holds the scroll's buff and the scroll is gone from its bag: the record holds neither change");
    if (held.size() != 1) return;
    const double left_a = held[0].remaining;
    const Clock::time_point at_a = now;
    const int64_t wall_at_a = wall.now();

    // a second login of the character (the record it read is the one above) takes over from A
    now += milliseconds(40);
    Joined b = handshake(rig, kB, now);
    join_world(rig, b, kB, rec, now);
    now += milliseconds(100);
    kb::run_endpoint(e, b, kB, now, 100);
    const PlayerSession* pb = rig.ep.player_at(kB);
    CHECK(pb && !pb->inventory().at(Bag, 4), "(B took over A's bags: the scroll is gone)");
    const std::vector<AbilityPipeline::KeptEffect> carried = pb && pb->pipeline() ? pb->pipeline()->kept_effects() : std::vector<AbilityPipeline::KeptEffect>{};
    CHECK(pb && pb->effects_restored() && carried.size() == 1 && carried[0].effect == kb::kConstitutionEffect, "B holds the scroll's buff, which the record it was built from did not have");
    if (carried.size() != 1) return;
    const double elapsed = std::chrono::duration<double>(now - at_a).count();
    std::printf("    the buff's time left: %.3f s on A when the scroll was used; %.3f s later it is %.3f s on B\n", left_a, elapsed, carried[0].remaining);
    CHECK(std::fabs(carried[0].remaining - (left_a - elapsed)) < 0.25, "...with its true time left: A's, less the time since");

    // B quits having touched nothing: the service's last write names the buff's row, with the bags the character ends with
    kb::quit_and_flush(e, b, kB, now);
    CHECK(rig.ep.player_at(kB) == nullptr, "(B quit)");
    const std::vector<FakeCharacters::EffectWrite> writes = e.api.effect_writes_copy();
    const std::vector<FakeCharacters::Inv> bags = e.api.saved_inventories();
    CHECK(!writes.empty() && !bags.empty() && writes.back().inventory_no == bags.size() - 1, "the service's last write for the character names the kept buffs, with the bags");
    if (writes.empty() || bags.empty()) return;
    const FakeCharacters::EffectWrite& last = writes.back();
    CHECK(last.rows.size() == 1 && last.rows[0].effect_guid == kb::kConstitutionEffect && last.rows[0].duration_ms == 10'800'000 && kb::mod_of(last.rows[0], gc::kConstitution) == 26.0,
          "it names the scroll's buff: one row, the Constitution +26 of the 10,800 s buff");
    const int64_t end_off_ms = last.rows[0].end_ms - (wall_at_a + std::llround(left_a * 1000.0));
    std::printf("    the row ends %lld ms after the end A's buff had when the scroll was used (A's last step was 40 ms before the second login)\n", static_cast<long long>(end_off_ms));
    CHECK(std::llabs(end_off_ms) < 400, "...ending when A's buff ends (the time it had left was not reset)");
    bool scroll_in_bags = false;
    for (const svc::InventoryItem& it : bags[last.inventory_no].items) scroll_in_bags = scroll_in_bags || it.item_record_id == gc::kConstitutionScroll;
    CHECK(!scroll_in_bags && bags[last.inventory_no].items.size() == rec.items.size() - 1, "...and the bags of that write have the scroll used up: the item and its buff are stored together");
    CHECK(e.api.effect_rows_of(kCyb).size() == 1, "the service holds the one row");
}
AOC_REGISTER_TEST(test_a_second_login_carries_a_buff_used_since_the_record_was_read);

void test_a_second_login_does_not_bring_back_a_buff_the_old_session_ended() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Kept buffs: a second login after a buff ended: skipped (no real content.db)\n");
        return;
    }
    std::printf("Kept buffs: a second login does not bring back a buff the old session ended, and the new session's end writes none\n");
    kb::Wall wall;
    kb::WallScope scope(wall);
    Clock::time_point now = t0;
    wall.t = &now;
    Endpoints e(true, path);
    Rig& rig = *e.rig;
    svc::Character rec = kb::carrying({});
    const svc::SavedEffect row = kb::scroll_row(wall, 10'000'000);   // (the character's buff, with 10,000 s left: the record every login reads holds it)
    rec.effects = {row};
    e.api.effect_rows[kCyb] = {row};   // (the service holds the row too)
    Joined a = handshake(rig, kA, now);
    join_world(rig, a, kA, rec, now);
    now += milliseconds(100);
    kb::run_endpoint(e, a, kA, now, 150);
    const PlayerSession* pa = rig.ep.player_at(kA);
    CHECK(pa && pa->pipeline() && pa->effects_restored() && pa->pipeline()->kept_effects().size() == 1, "(session A is in the world and holds the buff its login loaded)");
    if (!pa || !pa->pipeline()) return;
    CHECK(const_cast<AbilityPipeline*>(pa->pipeline())->remove_effect(kb::kConstitutionEffect, pa->pipeline()->now()) && pa->pipeline()->kept_effects().empty(),
          "the buff is taken off A (a dispel): A holds none, and the record still does");

    now += milliseconds(200);
    Joined b = handshake(rig, kB, now);
    join_world(rig, b, kB, rec, now);   // (the record B's login read: it holds the row)
    now += milliseconds(100);
    kb::run_endpoint(e, b, kB, now, 100);
    const PlayerSession* pb = rig.ep.player_at(kB);
    CHECK(pb && pb->pipeline() && pb->effects_restored(), "(B took over and its pipeline runs)");
    if (!pb || !pb->pipeline()) return;
    CHECK(pb->pipeline()->kept_effects().empty() && pb->loaded_effects().empty(), "B holds no buff: the one the record still named ended on A, and is not brought back");
    kb::quit_and_flush(e, b, kB, now);
    CHECK(rig.ep.player_at(kB) == nullptr, "(B quit)");
    const std::vector<FakeCharacters::EffectWrite> writes = e.api.effect_writes_copy();
    CHECK(!writes.empty() && writes.back().rows.empty() && e.api.effect_rows_of(kCyb).empty(), "the service's last write for the character names no buff: its row is gone, and the next login has none");
}
AOC_REGISTER_TEST(test_a_second_login_does_not_bring_back_a_buff_the_old_session_ended);

void test_a_second_login_writes_the_carried_buff_when_the_old_sessions_final_save_was_lost() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Kept buffs: a second login after a lost final save: skipped (no real content.db)\n");
        return;
    }
    std::printf("Kept buffs: the buff is all that differs from the record, the old session's final save is lost, and the new session writes it when it ends though nothing changed\n");
    kb::Wall wall;
    kb::WallScope scope(wall);
    Clock::time_point now = t0;
    wall.t = &now;
    Endpoints e(true, path);
    Rig& rig = *e.rig;
    const svc::Character plain = kb::carrying({});   // (the record B's login read: the bags are the ones A holds, and no buff)
    svc::Character with_buff = plain;                // (A's login loaded the buff)
    with_buff.effects = {kb::scroll_row(wall, 10'000'000)};
    Joined a = handshake(rig, kA, now);
    join_world(rig, a, kA, with_buff, now);
    now += milliseconds(100);
    kb::run_endpoint(e, a, kA, now, 150);
    const PlayerSession* pa = rig.ep.player_at(kA);
    CHECK(pa && pa->pipeline() && pa->effects_restored() && pa->pipeline()->kept_effects().size() == 1, "(session A is in the world and holds the buff)");
    if (!pa || !pa->pipeline()) return;

    e.api.inventory_script = {svc::CallStatus::Unavailable, svc::CallStatus::Unavailable, svc::CallStatus::Unavailable};
    now += milliseconds(200);
    Joined b = handshake(rig, kB, now);
    join_world(rig, b, kB, plain, now);
    now += milliseconds(100);
    e.saver->flush(seconds(3));
    CHECK(e.api.inventory_call_count() == 3 && e.api.inventory_count() == 0 && e.saver->failed() == 1 && e.api.effect_rows_of(kCyb).empty(),
          "(A's final save: three Unavailable answers, given up on; the service holds no row of the buff)");
    kb::run_endpoint(e, b, kB, now, 100);
    const PlayerSession* pb = rig.ep.player_at(kB);
    CHECK(pb && pb->pipeline() && pb->effects_restored() && pb->pipeline()->kept_effects().size() == 1 && pb->pipeline()->kept_effects()[0].effect == kb::kConstitutionEffect && !pb->inventory_dirty(),
          "B holds A's buff, and no bag changed: the buff is all that differs from the record");
    kb::quit_and_flush(e, b, kB, now);
    CHECK(rig.ep.player_at(kB) == nullptr, "(B quit)");
    const std::vector<svc::SavedEffect> held = e.api.effect_rows_of(kCyb);
    CHECK(held.size() == 1 && held[0].effect_guid == kb::kConstitutionEffect && e.api.effect_writes_copy().size() == 1,
          "B quits having touched nothing: its end writes the carried buff (the only write the service answered), and the service has the row");
}
AOC_REGISTER_TEST(test_a_second_login_writes_the_carried_buff_when_the_old_sessions_final_save_was_lost);
