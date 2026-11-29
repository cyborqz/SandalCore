// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_camp_first_contact_tests.inc
//
//  Registered tests of test_worldd_combat: the first contact of a camp.  A creature the world has not looked at yet is no combatant until something reaches it, and a hit that begins a fight makes
//  the combatants of the creatures it pulls in on the spot (CombatWorld::combatant inserts into the world's list of creatures).
//
//    first contact   a hit on a raider whose neighbour the world has never looked at: the neighbour is made a combatant by the link and fights in the hit's own step
//    a flight        an arrow lands on the player in the flight loop, and what the player's side does in answer (a hit of his on a creature of a camp 120 m away, which begins that camp's fight and pulls
//                    its 30 members, all of them new combatants) is run inside that landing: the world goes on whole, and the creature that shot is found again by its id for each hit of the flight
//  (the CAMP_CHECK macros are the archers' and healers' file's)
// ============================================================================

namespace camp_first_contact {

/// The player's session as the creatures' code sees it, with one thing added: the first projectile that hurts him is answered at once by a hit of his on `target`, made from inside the arrow's landing
/// (what a reflection or a counter of his own does).  Everything else goes to the scene's own player.
class AnswersTheFirstArrow final : public combat::PlayerPort {
public:
    AnswersTheFirstArrow(combat_rig::FakePlayer& inner, combat::CombatWorld& world, uint64_t target) : inner_(inner), world_(world), target_(target) {}
    uint64_t actor_id() const override { return inner_.actor_id(); }
    combat::Fighter& fighter() override { return inner_.fighter(); }
    void receive_hit(const combat::IncomingHit& hit, double now) override {
        inner_.receive_hit(hit, now);
        if (answered || hit.source_type != content::kSourceTypeProjectile) return;
        answered = true;
        answered_at = now;
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -50.0});
        r.threat = 50.0;
        world_.apply_hit_to_npc(target_, inner_.actor_id(), r, now);
    }
    void set_in_combat(bool in_combat, double now) override { inner_.set_in_combat(in_combat, now); }
    std::array<uint32_t, 4> character_guid() const override { return inner_.character_guid(); }
    aoc::protocol::emit::FIntrepidNetworkGUID pawn_guid() const override { return inner_.pawn_guid(); }
    aoc::protocol::emit::FIntrepidNetworkGUID cylinder_guid() const override { return inner_.cylinder_guid(); }
    bool holds_effect(int64_t effect_guid) const override { return inner_.holds_effect(effect_guid); }
    combat::StealthState stealth() const override { return inner_.stealth(); }
    bool   answered = false;
    double answered_at = -1;

private:
    combat_rig::FakePlayer& inner_;
    combat::CombatWorld&    world_;
    uint64_t                target_;
};

}  // namespace camp_first_contact

// The review's Known Issue 2 (pack aggro): every test of the pack looked at its creatures for a second before the first hit, so every joiner was a combatant already.  At the first contact of a camp the
// world has looked at none of them: the hit makes the struck raider a combatant, and the link makes its neighbour one.
void test_a_hit_pulls_a_neighbour_the_world_has_not_looked_at_yet(Fixture& f) {
    std::printf("the first contact of a camp: a hit on a raider makes the raider beside it a combatant and brings it into the fight, though the world never looked at either before\n");
    using namespace camp_pack;
    PackScene s(f, 5000, 0);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const uint64_t a = s.raider(0, 0), b = s.raider(-400, 0);
    CAMP_CHECK(a != 0 && b != 0, "two raiders are put in the world");
    if (a == 0 || b == 0) return;
    CAMP_CHECK(!s.world.is_combatant(a) && !s.world.is_combatant(b), "neither is a combatant before the hit (no tick has run)");
    s.hit(a);
    CAMP_CHECKF(s.world.is_combatant(b) && s.fighting(b) && s.target_of(b) == kPlayer, "the hit made B a combatant and brought it into the fight in the same step, its CombatInfo naming the player (%s, target %llu)", s.state_name(b),
                static_cast<unsigned long long>(s.target_of(b)));
}

AOC_REGISTER_TEST(test_a_hit_pulls_a_neighbour_the_world_has_not_looked_at_yet);

// The review's Known Issue 4 (pack aggro): `advance_flights` and `holder_reacts` held an iterator of the world's list of creatures across hits that can begin a fight and pull a pack, which inserts new
// combatants into that list.  An archer shoots a player 30 m away; its first arrow's landing is answered, inside the landing, by a hit of the player's on a raider of a camp 120 m away that the world has not
// looked at, whose 30 neighbours (400 cm from it) the link makes combatants in that same step.  The flight's own creature is found again by its id for each hit it lands.
void test_a_flights_landing_that_pulls_a_whole_camp_leaves_the_world_whole(Fixture& f) {
    std::printf("an arrow lands and the player's answer pulls a camp of 31 raiders into the world's list of creatures from inside the landing: the world goes on whole\n");
    using namespace camp_pack;
    PackScene s(f, 0, 3000);
    CAMP_CHECKF(s.ready(), "the camp's world is made (%s)", s.ready() ? "yes" : "no");
    if (!s.ready()) return;
    const std::string archer_path = camp_fighters::path_of(f, "Bandit_Archer");
    const uint64_t archer = archer_path.empty() ? 0 : s.spawn(archer_path, 0, 0, 7);
    CAMP_CHECK(archer != 0, "an archer stands 30 m from the player");
    if (archer == 0) return;
    constexpr double kCampY = 15000.0;   // 120 m from the player, beyond the 90 m this world looks at creatures from
    const uint64_t b = s.raider(0, kCampY);
    std::vector<uint64_t> pack;
    for (int i = 0; i < 30; ++i) {
        const double angle = i * 6.283185307179586 / 30.0;
        pack.push_back(s.raider(400.0 * std::cos(angle), kCampY + 400.0 * std::sin(angle)));
    }
    bool all_made = b != 0;
    for (const uint64_t id : pack) all_made = all_made && id != 0;
    CAMP_CHECK(all_made, "a camp of 31 raiders stands 120 m from the player");
    if (!all_made) return;
    bool none_known = !s.world.is_combatant(b);
    for (const uint64_t id : pack) none_known = none_known && !s.world.is_combatant(id);
    CAMP_CHECK(none_known, "the world has made none of them a combatant");
    camp_first_contact::AnswersTheFirstArrow answer(s.player, s.world, b);
    s.world.remove_player(&s.player);
    s.world.add_player(&answer);
    const uint64_t joins_before = s.world.stats().pack_joins;
    for (double t = 0; t < 40.0 && !answer.answered; t += kDt) {
        s.world.add_threat(archer, kPlayer, 100.0, s.now + kDt);
        s.run(kDt);
    }
    CAMP_CHECKF(answer.answered, "an arrow of the archer landed on the player and was answered (at %.2f s)", answer.answered_at);
    if (!answer.answered) {
        s.world.remove_player(&answer);
        return;
    }
    size_t made = s.world.is_combatant(b) ? 1 : 0, fighting = s.fighting(b) ? 1 : 0;
    for (const uint64_t id : pack) {
        made += s.world.is_combatant(id) ? 1 : 0;
        fighting += s.fighting(id) ? 1 : 0;
    }
    CAMP_CHECKF(made == 31 && fighting == 31, "all 31 raiders of the camp are combatants now and fighting (%zu made, %zu fighting)", made, fighting);
    CAMP_CHECKF(s.world.stats().pack_joins - joins_before == 30, "the 30 around the creature the player hit joined through its link (%llu)", static_cast<unsigned long long>(s.world.stats().pack_joins - joins_before));
    const size_t hits_at_answer = s.player.hits.size();
    CAMP_CHECK(hits_at_answer >= 1 && s.fighting(archer), "the arrow's hit reached the player and the archer goes on fighting");
    // the world goes on: the archer keeps shooting and its next arrows land, the camp's fight runs
    s.run(5.0);
    CAMP_CHECKF(s.player.hits.size() > hits_at_answer && s.fighting(archer), "five seconds later the archer's next arrows have landed (%zu hits in all)", s.player.hits.size());
    CAMP_CHECK(s.world.is_combatant(b) && s.world.stats().pack_joins - joins_before == 30, "and the camp is still in the list, no one joined twice");
    s.world.remove_player(&answer);
}

AOC_REGISTER_TEST(test_a_flights_landing_that_pulls_a_whole_camp_leaves_the_world_whole);
