// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/ability_pipeline_kept_effects_tests.inc: the buffs that stay through a logout, in the pipeline (migration 0038)
//
//  Which effects the pipeline keeps (the data's persists_relog, finite, the character's own), what it keeps of each, and how it puts them back: the end counts from now, the
//  start is the end minus the full duration, the stacks and the mods are as saved, the ticks go on from the saved offset, and nothing that ended, is unknown or is not marked
//  persists_relog comes back.
//  Registered with AOC_REGISTER_TEST; included from ability_pipeline_registered.inc.
// ============================================================================

namespace kept_fx {

using Kept = AbilityPipeline::KeptEffect;

const Kept* of(const std::vector<Kept>& list, int64_t effect) {
    for (const Kept& k : list)
        if (k.effect == effect) return &k;
    return nullptr;
}

/// The seconds a buff has left as the client reads them: its start plus its duration, minus the effect clock now (an effect put on this very moment starts at it).
double time_left(const bootstrap::EffectItem& item, double now_on_the_effect_clock) { return item.start_time + static_cast<double>(item.duration) - now_on_the_effect_clock; }

}  // namespace kept_fx

void test_kept_effects_are_the_buffs_the_data_marks() {
    std::printf("the pipeline keeps the finite buffs the data marks persists_relog, and no potion, no infinite passive\n");
    Rig r(2, 25);
    CHECKF(r.ok(), "the Bard rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    const int64_t elixir = r.effect("Consumable_Elixir_Herbalism"), amber = r.effect("Consumable_Drink_AlchemicalAmber"), potion = r.effect("Consumable_Potion_ArcaneSurge"),
                  passive = r.effect("Rogue_Passive_Ambusher");
    CHECK(elixir && amber && potion && passive, "(the four records are in the tables)");
    if (!(elixir && amber && potion && passive)) return;
    CHECK(r.pipe->kept_effects().empty(), "a character with nothing on keeps nothing");
    r.run_to(10.0);
    CHECK(r.pipe->grant_effect(elixir, 1, 10.0) && r.pipe->grant_effect(amber, 1, 10.0) && r.pipe->grant_effect(potion, 1, 10.0) && r.pipe->grant_effect(passive, 1, 10.0),
          "an elixir, a drink, a potion's buff and an infinite passive are put on at 10 s");
    r.take();
    CHECK(r.pawn.effect(elixir) && r.pawn.effect(amber) && r.pawn.effect(potion) && r.pawn.effect(passive), "(the client has all four)");
    const auto early = r.pipe->kept_effects();
    CHECK(early.size() == 2 && kept_fx::of(early, elixir) && kept_fx::of(early, amber) && !kept_fx::of(early, potion) && !kept_fx::of(early, passive),
          "with all four on, two are kept: the elixir and the drink; the potion's buff (persists_relog = 0) and the infinite passive are not");
    r.run_to(70.0);
    CHECK(r.pawn.effect(elixir) && r.pawn.effect(amber) && r.pawn.effect(passive), "(a minute on, the elixir, the drink and the passive are still on: the potion's buff is a short one)");
    const auto kept = r.pipe->kept_effects();
    CHECKF(kept.size() == 2 && kept_fx::of(kept, elixir) && kept_fx::of(kept, amber), "two are kept: the elixir and the drink (%zu)", kept.size());
    CHECK(!kept_fx::of(kept, potion), "the potion's buff is not kept: the data marks every potion effect persists_relog = 0");
    CHECK(!kept_fx::of(kept, passive), "the infinite passive is not kept: it is rebuilt at the login, never saved");
    const kept_fx::Kept* e = kept_fx::of(kept, elixir);
    if (e) {
        CHECKF(near(e->duration, 3600.0, 1e-9) && near(e->remaining, 3600.0 - 60.0, 1e-9), "the elixir has 3,540 s left of its 3,600 (%.3f of %.3f)", e->remaining, e->duration);
        CHECK(e->stacks == 1 && !e->next_tick.has_value(), "one stack, and it does not tick");
    }
    const kept_fx::Kept* d = kept_fx::of(kept, amber);
    if (d) {
        CHECKF(d->next_tick.has_value() && *d->next_tick >= 0 && *d->next_tick <= 1.0 + 1e-9, "the drink ticks: its next tick is due within its 1 s period (%.3f)", d->next_tick.value_or(-1));
    }
    // the effect that ended is not kept (and the one that did not is)
    r.run_to(10.0 + 3600.0 + 1.0);
    CHECK(r.pipe->kept_effects().empty() && r.pawn.effect(elixir) == nullptr, "after its 3,600 s the elixir is gone and nothing is kept");
    CHECK(r.pawn.broken.empty(), "(the pawn took every change)");
}
AOC_REGISTER_TEST(test_kept_effects_are_the_buffs_the_data_marks);

void test_restore_puts_the_buffs_back_as_they_were() {
    std::printf("restoring: the end counts from now, the start is the end minus the full duration, the stacks and the mods are the saved ones\n");
    Rig r(2, 25);
    CHECKF(r.ok(), "the Bard rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    const int64_t elixir = r.effect("Consumable_Elixir_Herbalism"), scroll = r.effect("Consumable_Scroll_Constitution_T1"), potion = r.effect("Consumable_Potion_ArcaneSurge"),
                  amber = r.effect("Consumable_Drink_AlchemicalAmber");
    CHECK(elixir && scroll && potion && amber, "(the records are in the tables)");
    if (!(elixir && scroll && potion && amber)) return;
    r.run_to(5.0);
    const double max_before = r.pawn.stat(content::kGuidMaxHealth);
    kept_fx::Kept a;
    a.effect = elixir;
    a.stacks = 3;
    a.remaining = 1000.0;
    a.duration = 3600.0;
    a.mods = {{content::kGuidMaxHealth, 100.0}};
    kept_fx::Kept capped;   // a clock that went backwards: its end is far past its own length
    capped.effect = scroll;
    capped.remaining = 99999.0;
    capped.duration = 10800.0;
    kept_fx::Kept a_potion = a;
    a_potion.effect = potion;
    kept_fx::Kept unknown = a;
    unknown.effect = 4242424242ll;
    kept_fx::Kept ended = a;
    ended.effect = amber;
    ended.remaining = 0.0;
    const size_t put_back = r.pipe->restore_effects({a, capped, a_potion, unknown, ended});
    CHECKF(put_back == 2, "two of the five are put back: the elixir and the scroll (%zu); the potion's, the unknown record and the one with no time left are not", put_back);
    r.take();
    CHECK(r.pawn.effect(potion) == nullptr && r.pawn.effect(amber) == nullptr, "(the client has neither the potion's buff nor the ended drink)");
    const bootstrap::EffectItem* item = r.pawn.effect(elixir);
    const bootstrap::EffectItem* scroll_item = r.pawn.effect(scroll);
    CHECK(item && scroll_item, "the client is told of both in the same change");
    if (!item || !scroll_item) return;
    const double now_on_the_clock = bootstrap::effect_clock(Rig::kWorldTime + 5.0);
    CHECKF(near(kept_fx::time_left(*item, now_on_the_clock), 1000.0, 1e-3) && item->duration == 3600.0f && item->stacks == 3,
           "the elixir: start + duration - now is its 1,000 s, its bar is the full 3,600 s, three stacks (%.4f)", kept_fx::time_left(*item, now_on_the_clock));
    CHECKF(near(kept_fx::time_left(*scroll_item, now_on_the_clock), 10800.0, 1e-3) && scroll_item->duration == 10800.0f,
           "the scroll with an end past its own length gets its own 10,800 s, not the 99,999 (%.4f)", kept_fx::time_left(*scroll_item, now_on_the_clock));
    const auto end = r.pipe->effect_end(elixir);
    CHECK(end && near(*end, 5.0 + 1000.0, 1e-9), "the pipeline's end is now plus the time left");
    CHECKF(near(r.pawn.stat(content::kGuidMaxHealth), max_before + 300.0, 1e-3), "the saved mods are the ones that count, once per stack: MaxHealth rose by 3 x 100 (%.1f -> %.1f)", max_before,
           static_cast<double>(r.pawn.stat(content::kGuidMaxHealth)));
    CHECK(r.pawn.confirmations.empty(), "nothing is confirmed: the effects' Apply hits did not run again");
    const auto kept = r.pipe->kept_effects();
    const kept_fx::Kept* back = kept_fx::of(kept, elixir);
    CHECK(back && back->stacks == 3 && back->mods.size() == 1 && back->mods[0].stat == content::kGuidMaxHealth && back->mods[0].value == 100.0, "kept again, the stacks and the mods are exactly the saved ones");
    // the buff runs down and goes at its end, with its numbers
    r.run_to(5.0 + 1000.0 + 1.0);
    CHECK(r.pawn.effect(elixir) == nullptr && near(r.pawn.stat(content::kGuidMaxHealth), max_before, 1e-3), "at its end the elixir goes and MaxHealth is back");
    CHECK(r.pawn.broken.empty(), "(the pawn took every change)");
}
AOC_REGISTER_TEST(test_restore_puts_the_buffs_back_as_they_were);

void test_restore_keeps_the_ticks() {
    std::printf("restoring a ticking drink: the next tick is due at the saved offset, and the ticks go on every period\n");
    Rig r(2, 25);
    CHECKF(r.ok(), "the Bard rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    const int64_t amber = r.effect("Consumable_Drink_AlchemicalAmber");
    CHECK(amber != 0, "(the record is in the tables)");
    if (!amber) return;
    r.run_to(5.0);
    kept_fx::Kept d;
    d.effect = amber;
    d.remaining = 100.0;
    d.duration = 3600.0;
    d.next_tick = 0.4;
    CHECK(r.pipe->restore_effects({d}) == 1, "the drink is put back");
    r.take();
    CHECKF(near(r.pipe->next_due(), 5.4, 1e-9), "its next tick is due 0.4 s on, not a full period (%.4f)", r.pipe->next_due());
    r.run_to(5.5);
    auto kept = r.pipe->kept_effects();
    const kept_fx::Kept* again = kept_fx::of(kept, amber);
    CHECKF(again && again->next_tick && near(*again->next_tick, 0.9, 1e-9), "after that tick the next one is a full 1 s period on (0.9 s from 5.5 s: %.4f)", again && again->next_tick ? *again->next_tick : -1.0);
    // an offset larger than the period is taken as the period, and a drink saved with no offset waits one period
    Rig q(2, 25);
    if (!q.ok()) return;
    q.run_to(5.0);
    kept_fx::Kept far = d;
    far.next_tick = 50.0;
    kept_fx::Kept never = d;
    never.next_tick.reset();
    CHECK(q.pipe->restore_effects({far}) == 1, "(a drink with an offset of 50 s)");
    CHECKF(near(q.pipe->next_due(), 6.0, 1e-9), "its next tick is no later than one period on (%.4f)", q.pipe->next_due());
    Rig w(2, 25);
    if (!w.ok()) return;
    w.run_to(5.0);
    CHECK(w.pipe->restore_effects({never}) == 1, "(a drink saved with no offset)");
    CHECKF(near(w.pipe->next_due(), 6.0, 1e-9), "it ticks one period on (%.4f)", w.pipe->next_due());
}
AOC_REGISTER_TEST(test_restore_keeps_the_ticks);

void test_kept_signature_follows_the_kept_set_only() {
    std::printf("the kept set's signature changes when a buff goes on, comes off, is refreshed or ends, and not when time runs or a tick lands\n");
    Rig r(2, 25);
    CHECKF(r.ok(), "the Bard rig: %s", r.problem.c_str());
    if (!r.ok()) return;
    const int64_t elixir = r.effect("Consumable_Elixir_Herbalism"), amber = r.effect("Consumable_Drink_AlchemicalAmber"), potion = r.effect("Consumable_Potion_ArcaneSurge");
    if (!(elixir && amber && potion)) return;
    r.run_to(10.0);
    const uint64_t empty = r.pipe->kept_signature();
    CHECK(r.pipe->grant_effect(potion, 1, 10.0), "a potion's buff goes on");
    r.take();
    CHECK(r.pipe->kept_signature() == empty, "...which is not kept: the signature is the empty one");
    CHECK(r.pipe->grant_effect(amber, 1, 10.0), "a drink goes on");
    r.take();
    const uint64_t with_drink = r.pipe->kept_signature();
    CHECK(with_drink != empty, "the signature changed");
    r.run_to(40.0);
    CHECK(r.pipe->kept_signature() == with_drink, "30 s and thirty ticks later it is the same");
    CHECK(r.pipe->grant_effect(amber, 1, 40.0), "the same drink again refreshes it");
    r.take();
    const uint64_t refreshed = r.pipe->kept_signature();
    CHECK(refreshed != with_drink, "a refresh (a new end) changes it");
    CHECK(r.pipe->remove_effect(amber, 41.0), "the drink is taken off");
    r.take();
    CHECK(r.pipe->kept_signature() == empty, "and the signature is the empty one again");
}
AOC_REGISTER_TEST(test_kept_signature_follows_the_kept_set_only);
