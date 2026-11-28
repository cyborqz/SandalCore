// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/npc_ai_pack_tests.inc: what the creatures' pack link rests on in the AI (included by test_worldd_npc_ai.cpp)
//
//  The combat world links a pack where it takes `began_fight` from the AI (combat/combat_pack_aggro.cpp): the creatures beside one that starts a fight are told of its target through
//  `notice` with the small threat a first notice adds, and they start their own fights at their next look.  The AI is not changed by the link; these tests hold the three things the link
//  leans on: a creature that is told of a target by `notice` alone starts a fight with it, one that already has a larger threat on its table keeps its lead, and `began_fight` is said once for
//  a fight (the combat world links on it), not again while the creature keeps fighting and not for a hit it takes in the fight, but again for a new fight after a reset.
// ============================================================================

namespace {

void test_pack_join() {
    std::printf("the pack link's footing: a creature told of a target starts a fight with it, keeps a larger lead, and says it began once per fight\n");
    Params p;
    p.aggro_radius_cm = 800;
    const Vec3 home{0, 0, 0};
    // told of a target by the link alone (the player is far outside its aggro radius): it fights him at its next look
    NpcAi told(p);
    Orders o = told.think(make_sense(0.0, home, home, {player(1, 4000, 0)}));
    CHECK(told.state() == State::Idle && !o.began_fight && told.threat().empty(), "a player 40 m away that it does not notice: it stands idle with an empty table");
    told.notice(1, p.proximity_threat, 0.1);
    CHECK(told.state() == State::Idle && told.threat().has(1), "the notice puts him on the table and the creature is idle until its next look");
    o = told.think(make_sense(0.2, home, home, {player(1, 4000, 0)}));
    CHECK(told.state() == State::Chase && o.began_fight && o.target == 1 && o.in_combat && !o.began_reset, "its next look starts a fight with the player it was told of, 40 m away: a chase, began_fight said once");
    CHECK(told.threat().of(1) == p.proximity_threat, "his threat on its table is the first-notice threat, no more");
    // a larger lead that was there first is kept
    NpcAi lead(p);
    lead.notice(2, 50.0, 0.0);
    lead.notice(1, p.proximity_threat, 0.1);
    o = lead.think(make_sense(0.2, home, home, {player(1, 4000, 0), player(2, 3000, 0)}));
    CHECK(o.began_fight && o.target == 2 && lead.target() == 2, "told of a second player after another had 50 on its table: it fights the one it was fighting, not the one it was told of");
    CHECK(lead.threat().has(1) && lead.threat().of(2) == 50.0, "...and the one it was told of is on its table all the same");
    // began_fight is said once for a fight
    int began = o.began_fight ? 1 : 0;
    for (double now = 0.4; now < 3.0; now += 0.2) {
        lead.notice(2, 10.0, now);   // hit again while it fights
        lead.notice(1, p.proximity_threat, now);   // told again
        began += lead.think(make_sense(now, home, home, {player(1, 4000, 0), player(2, 3000, 0)})).began_fight ? 1 : 0;
    }
    CHECK(began == 1 && lead.in_combat(), "hit and told again for three seconds while it fights: began_fight was said once for the fight");
    // a reset ends the fight; the next one says it again
    lead.reset_now();
    CHECK(lead.state() == State::Reset && lead.threat().empty(), "a reset clears the table");
    o = lead.think(make_sense(3.2, {0, 0, 0}, home, {player(1, 4000, 0)}));
    CHECK(lead.state() == State::Idle && o.reset_done && !o.began_fight, "it is home: idle again, with no fight to say");
    lead.notice(1, 20.0, 3.4);
    o = lead.think(make_sense(3.6, home, home, {player(1, 4000, 0)}));
    CHECK(o.began_fight && lead.in_combat(), "hit again after the reset: a new fight, began_fight said again");
    // a creature that is dead or resetting takes no notice at all, so the link tells it nothing
    NpcAi dead(p);
    dead.kill();
    dead.notice(1, p.proximity_threat, 0.0);
    CHECK(dead.threat().empty() && dead.state() == State::Dead, "a dead creature told of a target keeps an empty table");
    NpcAi reset(p);
    reset.notice(1, 20.0, 0.0);
    reset.think(make_sense(0.2, home, home, {player(1, 300, 0)}));
    reset.reset_now();
    reset.notice(1, p.proximity_threat, 0.5);
    CHECK(reset.threat().empty() && reset.state() == State::Reset, "a resetting creature told of a target keeps an empty table");
}

}  // namespace
