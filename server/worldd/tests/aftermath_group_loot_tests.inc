// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/aftermath_group_loot_tests.inc: who shares a kill's loot (included by test_worldd_aftermath.cpp, after the gear cap tests whose made tables it uses)
//
//  The module knows no groups: it asks one hook, once, before it rolls, who gets the corpse (the side with the most damage, the group's members who share it) and, once the stacks are
//  known, whose each stack is.  The checks run on a made hook: with no hook, and with a hook that answers nothing, every fighter has a right and nobody holds a stack, as before; with a side
//  only its winners and takers have a right and are offered the corpse (the first it names first), the other fighters keep their experience, the loot is rolled for the highest level of
//  the WINNING fighters, the claims are kept on the stacks through a take and a put-back, a game master's kill and a huntable's never ask the hook, and a kill that rolls nothing never uses
//  the allotment.
// ============================================================================

namespace {

constexpr int64_t kGlLootGlint2 = 8100000090ll;   // the next kind of the made Glint tier

struct GroupLootHook {
    int                                 calls = 0, allot_calls = 0;
    std::optional<combat::LootSide>     answer;
    combat::LootDeath                   seen;
    std::vector<combat::LootStackFacts> stacks_seen;
    combat::LootSideFn fn() {
        return [this](const combat::LootDeath& d) -> std::optional<combat::LootSide> {
            ++calls;
            seen = d;
            if (!answer) return std::nullopt;
            combat::LootSide side = *answer;
            const auto inner = side.allot;
            side.allot = [this, inner](const std::vector<combat::LootStackFacts>& stacks) {
                ++allot_calls;
                stacks_seen = stacks;
                return inner ? inner(stacks) : combat::LootAllotment{};
            };
            return side;
        };
    }
};

/// The guids a corpse is offered to, in the order its interaction lists them (the first word of each).
std::vector<int64_t> gl_offered(const world::WorldActor* a) { return state_guids_of(a); }

}  // namespace

void test_group_loot_side_hook(Fixture& f) {
    std::printf("who shares a kill's loot: the hook, the winners and takers, the claims on the stacks, the level the loot is rolled for\n");
    Scene s(f, 12);
    CHECKF(s.ok(), "the scene: %s %s", s.rig.problem.c_str(), s.w.problem.c_str());
    if (!s.ok()) return;
    Rig rig88(4, 5, {}), rig99(4, 30, {});   // a fighter of level 5 and a bystander of level 30
    combat_rig::FakePlayer p88(rig88, 88, combat::Vec3{600, 0, 1098});
    combat_rig::FakePlayer p99(rig99, 99, combat::Vec3{900, 0, 1098});
    p88.guid = {0x22220001u, 0x22220002u, 0x22220003u, 0x22220004u};
    p99.guid = {0x33330001u, 0x33330002u, 0x33330003u, 0x33330004u};
    s.world->add_player(&p88);
    s.world->add_player(&p99);

    CapTables t;
    const int64_t three = t.table_of({kCapGearA, kCapGlint, kCapRecipe});
    const int64_t nothing = t.table_of({});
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

    GroupLootHook hook;
    static int spot = 0;
    const auto kill = [&](const std::vector<int64_t>& tables, bool gm = false, bool both_hit = true) {
        const uint64_t id = s.wolf(10, 7000.0 + 400.0 * (++spot));
        if (!id) return uint64_t{0};
        s.w.registry.modify(id, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = tables; });
        if (gm) {
            const world::WorldActor* actor = s.w.registry.find(id);
            npc::MotionStats body = s.f.motion.get(s.f.wolf_path);
            body.rewards.clear();
            combat::DeathEvent d;
            d.npc = id;
            d.at = s.now;
            d.level = 10;
            d.position = {0, 0, 1000};
            d.blueprint = "Wolf";
            d.archetype = s.f.wolf_path;
            d.info = actor ? &actor->npc : nullptr;
            d.motion = &body;
            d.gm = true;
            after.on_death(d);
            return id;
        }
        if (both_hit) {
            combat::Resolved r;
            r.mods.push_back({1, content::kGuidHealth, -10.0});
            s.world->apply_hit_to_npc(id, 88, r, s.now);
            combat::Resolved r2;
            r2.mods.push_back({1, content::kGuidHealth, -5.0});
            s.world->apply_hit_to_npc(id, 77, r2, s.now);
        }
        s.kill(id, 77);
        return id;
    };
    const auto rights_of = [&](uint64_t id) {
        const combat::Corpse* c = after.corpse_of(id);
        return c ? c->rights : std::set<uint64_t>{};
    };
    const auto word = [](const combat_rig::FakePlayer& p) { return static_cast<int64_t>(static_cast<int32_t>(p.character_guid()[0])); };

    // no hook: as before
    {
        const uint64_t id = kill({three});
        const combat::Corpse* c = after.corpse_of(id);
        CHECK(c && c->parts && c->loot.size() == 3 && rights_of(id) == std::set<uint64_t>({77, 88}), "no hook: both fighters have a right to the corpse");
        bool all_free = c != nullptr;
        for (const combat::LootStack& st : c->loot) all_free = all_free && st.claim.free();
        CHECK(all_free && gl_offered(s.w.registry.find(id)).size() == 2, "... nobody holds a stack, and the corpse is offered to both");
        CHECK(hook.calls == 0, "(the hook was not called: it is not set)");
    }
    after.set_loot_side(hook.fn());
    // a hook that answers nothing: as before
    {
        const uint64_t id = kill({three});
        CHECK(hook.calls == 1 && hook.allot_calls == 0 && rights_of(id) == std::set<uint64_t>({77, 88}) && gl_offered(s.w.registry.find(id)).size() == 2, "a hook that answers nothing: the same as no hook, and it was asked once");
    }
    // what the hook is told
    {
        const combat::LootDeath& d = hook.seen;
        const world::WorldActor* a = s.w.registry.find(d.npc);
        CHECK(d.npc != 0 && a && std::fabs(d.x - a->x) < 1e-6 && std::fabs(d.y - a->y) < 1e-6 && d.at == s.now, "the death says which creature, where it died and when");
        CHECK(d.fighters.size() == 2 && d.fighters[0].pawn == 88 && d.fighters[1].pawn == 77, "the fighters are in the order of the first hit that did damage: 88, then 77");
        if (d.fighters.size() == 2) {
            CHECK(near(d.fighters[0].damage, 10.0, 1e-3) && d.fighters[1].damage > 5.0 && !d.fighters[0].killing_blow && d.fighters[1].killing_blow, "with each one's damage (10 and 5 plus the killing blow's Health) and who struck the blow");
            CHECK(d.fighters[0].guid == p88.character_guid() && d.fighters[1].guid == s.player->character_guid() && d.fighters[0].group == p88.group_key() && d.fighters[1].group == s.player->group_key(),
                  "their character GUIDs and the key their ports give for their group");
        }
    }
    // a side: 88 alone wins, 77 keeps his experience
    {
        hook.answer = combat::LootSide{};
        hook.answer->winners = {88};
        hook.answer->note = ", sides: a made one";
        const size_t kills77 = s.player->kills.size(), kills88 = p88.kills.size();
        std::string line;
        uint64_t id = 0;
        line = cap_log([&] { id = kill({three}); });
        const combat::Corpse* c = after.corpse_of(id);
        CHECK(c && c->parts && rights_of(id) == std::set<uint64_t>({88}), "a side whose only winner is 88: only he has a right");
        const std::vector<int64_t> offered = gl_offered(s.w.registry.find(id));
        CHECK(offered.size() == 1 && offered[0] == word(p88), "the corpse is offered to him alone: the loser has no prompt");
        CHECK(s.player->kills.size() == kills77 + 1 && p88.kills.size() == kills88 + 1, "both fighters were given the kill's experience");
        CHECKF(line.find("looter level 5") != std::string::npos && line.find("looter level 12") == std::string::npos, "the loot is rolled for the winner's level 5, not the loser's 12: %s", line.substr(0, std::min<size_t>(line.size(), 260)).c_str());
        CHECK(line.find(", sides: a made one") != std::string::npos, "the death line carries the hook's note");
        CHECK(hook.allot_calls == 1 && hook.stacks_seen.size() == 3, "the allotment was asked once, with the three stacks");
        if (hook.stacks_seen.size() == 3) {
            CHECK(hook.stacks_seen[0].rarity == 4 && !hook.stacks_seen[0].glint && hook.stacks_seen[1].glint && hook.stacks_seen[2].rarity == 1 && !hook.stacks_seen[2].glint,
                  "each stack's rarity and whether it is Glint (a kind of the Glint tier) are told: gear 4, Glint, recipe 1");
        }
        bool all_free = c != nullptr;
        for (const combat::LootStack& st : c->loot) all_free = all_free && st.claim.free();
        CHECK(all_free, "a side with no allotment gives free stacks");
        // the hook that names nobody who fought: as before
        hook.answer->winners = {555};
        const uint64_t again = kill({three});
        CHECK(rights_of(again) == std::set<uint64_t>({77, 88}), "a side whose winners are nobody who fought is not believed: every fighter has a right, as before");
    }
    // takers, an allotment and the first to be offered the corpse
    {
        hook.answer = combat::LootSide{};
        hook.answer->winners = {77, 88};
        hook.answer->takers = {{99, p99.character_guid()}};
        hook.answer->allot = [&](const std::vector<combat::LootStackFacts>& stacks) {
            combat::LootAllotment a;
            for (size_t i = 0; i < stacks.size(); ++i) {
                loot::Claim c;
                if (i != 1) {
                    c.holder = p88.character_guid();
                    c.free_at = 160.0;
                    c.kept = i == 2;
                }
                a.claims.push_back(c);
            }
            a.first = p88.character_guid();
            return a;
        };
        const int allots = hook.allot_calls;
        const uint64_t id = kill({three});
        const combat::Corpse* c = after.corpse_of(id);
        CHECK(c && c->parts && rights_of(id) == std::set<uint64_t>({77, 88, 99}), "winners and takers have a right: a member who did not fight may open it");
        const std::vector<int64_t> offered = gl_offered(s.w.registry.find(id));
        CHECK(offered.size() == 3 && offered[0] == word(p88) && std::find(offered.begin(), offered.end(), word(p99)) != offered.end() && std::find(offered.begin(), offered.end(), word(*s.player)) != offered.end(),
              "it is offered to the three, the one the allotment names first first");
        CHECK(hook.allot_calls == allots + 1 && c && c->loot.size() == 3 && c->loot[0].claim.holder == p88.character_guid() && c->loot[0].claim.free_at == 160.0 && !c->loot[0].claim.kept &&
                  c->loot[1].claim.free() && c->loot[2].claim.kept,
              "each stack keeps the claim the allotment gave it");
        // a take and a put-back leave the claim where it was
        const combat::Corpse* held = after.corpse_of(id);
        const loot::Claim before = held->loot[0].claim;
        const combat::LootStack* taken = after.take(id, 0);
        CHECK(taken != nullptr && taken->claim == before && held->loot[0].taken, "a take marks the stack and keeps its claim");
        after.put_back(id, 0);
        CHECK(!held->loot[0].taken && held->loot[0].claim == before, "a put-back gives it back whose it was");
        // a claim list shorter than the stacks: the rest are free
        hook.answer->allot = [&](const std::vector<combat::LootStackFacts>&) {
            combat::LootAllotment a;
            loot::Claim c;
            c.holder = p99.character_guid();
            c.free_at = 70.0;
            a.claims.push_back(c);
            return a;
        };
        const uint64_t shorter = kill({three});
        const combat::Corpse* sc = after.corpse_of(shorter);
        CHECK(sc && sc->loot.size() == 3 && sc->loot[0].claim.holder == p99.character_guid() && sc->loot[1].claim.free() && sc->loot[2].claim.free(), "claims for fewer stacks than there are leave the rest free");
        // a taker who is also a fighter is not offered twice
        hook.answer->takers = {{99, p99.character_guid()}, {88, p88.character_guid()}};
        hook.answer->allot = nullptr;
        const uint64_t dup = kill({three});
        CHECK(rights_of(dup) == std::set<uint64_t>({77, 88, 99}) && gl_offered(s.w.registry.find(dup)).size() == 3, "a taker who fought too is one right and one prompt");
    }
    // the hook is not asked for a game master's kill or a huntable's, and a kill that rolls nothing never uses the allotment
    {
        hook.answer = combat::LootSide{};
        hook.answer->winners = {88};
        const int calls = hook.calls;
        const uint64_t gm = kill({three}, /*gm=*/true);
        const combat::Corpse* c = after.corpse_of(gm);
        CHECK(hook.calls == calls && c && c->parts && c->rights.size() >= 3, "a game master's kill does not ask the hook: every player in the world has a right, as before");
        after.set_huntable([](const world::NpcInfo&) { return true; });
        const uint64_t hunt = kill({three});
        after.set_huntable(nullptr);
        const combat::Corpse* h = after.corpse_of(hunt);
        CHECK(hook.calls == calls && h && h->huntable && !h->parts, "a huntable creature's kill does not ask it either");
        const int allots = hook.allot_calls;
        const uint64_t empty = kill({nothing});
        const combat::Corpse* e = after.corpse_of(empty);
        CHECK(hook.calls == calls + 1 && hook.allot_calls == allots && e && !e->parts && e->loot.empty(), "a kill that rolls nothing asks who gets it (the level matters to the roll) and never uses the allotment");
        // a kill with one fighter and a hook that answers: asked all the same (a group of one fighting alone shares with the others)
        const int solo_calls = hook.calls;
        const uint64_t solo = kill({three}, false, /*both_hit=*/false);
        CHECK(hook.calls == solo_calls + 1 && hook.seen.fighters.size() == 1 && hook.seen.fighters[0].pawn == 77, "a kill by one fighter asks the hook with one fighter in the list");
        (void)solo;
    }
    // no fighter, no question
    {
        const int calls = hook.calls;
        const uint64_t id = s.wolf(10, 90000);
        s.w.registry.modify(id, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = {three}; });
        s.kill(id, 4242);   // (nobody of that id is in the world: the creature dies with no fighter)
        const combat::Corpse* c = after.corpse_of(id);
        CHECK(hook.calls == calls && c && !c->parts, "a creature killed by nobody in the world has no fighter: the hook is not asked, and it has no loot");
    }
}
