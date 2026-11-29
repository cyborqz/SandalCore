// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_goblin_shamans_tests.inc
//
//  Registered tests of test_worldd_combat: the goblin shamans, assassins and flayers, fought on the combat rig with the real creature tables (the fights of combat_arsonist_moves_tests.inc).
//
//    fire bomb     a Flame Shaman throws its bomb from 15 m (and from melee), the bomb lands on the player, its fire is one actor on the ground at the place it fell and burns him each second
//    fire shield   the Flame Shaman's Fire Shield Aura comes 40 s into the fight and lands on the shaman by its hit's own mask (Self and Ally); the plain shaman's Frenetic Aura (Ally only) does not
//    the flee      a shaman's Flee carries it back by the montage's own root motion and no farther; the Flame Shaman's Flee waits for a distance its tree never sets, so it never flees
//    ooze          the plain shaman's Oozing Bomb leaves its ooze where it fell; the 1.6 x hit lands once, when the ooze opens, on the ones inside, never on one who comes in later; its debuff is on the player
//    backstab      an assassin's Backstab lands half as much again on a player whose back is to it, and as it is on one who faces it
//    sneer         the assassins' and the flayers' Manic Sneer plays on the tree's clock, and the flayer spins right after it
// ============================================================================

namespace goblin_shamans {

// The program's CHECK prints only a failure; these checks print the pass too, so the green run's log holds the line of the same check that failed red.
#define GOB(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); \
} while (0)

// The data (dist/content/content.db and the creature tables).
constexpr int64_t kFireBomb = 6064631113649553408ll;
constexpr int64_t kFireBombCarrier = 6064631113653616642ll;
constexpr int64_t kFireBombChild = 6064631113687171079ll;
constexpr int64_t kFireBombZone = 6064631113682059270ll;
constexpr int64_t kFireBombZoneHit = 6064631113693659145ll;
constexpr int64_t kFireBombBurn = 6064632143989637120ll;
constexpr int64_t kFireShield = 6064631997786095616ll;
constexpr int64_t kFireShieldEffect = 6064631997801758721ll;
constexpr int64_t kFireMitigation = 109343399237369ll;   // the stat the Fire Shield's effect moves (its one mod, 1.5)
constexpr int64_t kRally = 6064629982192795650ll;   // GoblinShaman_Rally
constexpr int64_t kFreneticAura = 6064629982195220483ll;
constexpr int64_t kFreneticEffect = 6064629982243717126ll;
constexpr int64_t kFlee = 6064630214532464913ll;
constexpr int64_t kOozingBomb = 6064629976325095562ll;
constexpr int64_t kOozeCarrier = 6064629976717263177ll;
constexpr int64_t kOozeChild = 6064630207886786561ll;
constexpr int64_t kOozeInitial = 6064632104850424044ll;
constexpr int64_t kOozeTick = 6064629981206675457ll;
constexpr int64_t kOozeZone = 6064629976727486795ll;
constexpr int64_t kOozeEffect = 6064629999251357696ll;
constexpr int64_t kBackstab = 6064632263950925871ll;
constexpr int64_t kBackstabHit = 6064632263966654512ll;
constexpr int64_t kManicSneer = 6064630078102634497ll;
constexpr int64_t kSeveringSpin = 6064630078406983933ll;

const char* const kFlameShaman = "/Goblin_FlameShaman.Default__Goblin_FlameShaman_C";
const char* const kGravehideFlame = "/Goblin_FlameShaman_Gravehide.Default__Goblin_FlameShaman_Gravehide_C";
const char* const kShaman = "/Goblin_Shaman.Default__Goblin_Shaman_C";
const char* const kAssassin = "/Goblin_Assassin.Default__Goblin_Assassin_C";
const char* const kFlayer = "/Goblin_Flayer.Default__Goblin_Flayer_C";

/// The task of an ability in a Blueprint's tree, the first row with the given state (any when `state` is -1: 0 playable, 1 held).
const combat::CreatureAbility* row_of(const combat::NpcAbilityData& tables, const std::string& path, int64_t ability, int held = -1) {
    const std::vector<combat::CreatureAbility>* tasks = tables.abilities_of(path);
    if (!tasks) return nullptr;
    for (const combat::CreatureAbility& t : *tasks) {
        if (t.ability == ability && (held < 0 || (t.unknown ? 1 : 0) == held)) return &t;
    }
    return nullptr;
}

/// Whether the actor's CurrentEffects (what a client is shown of a creature) holds the effect now.
bool shows(const world::ActorRegistry& registry, uint64_t actor, int64_t effect) {
    const world::WorldActor* a = registry.find(actor);
    if (!a) return false;
    for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) {
        if (it.item.effect_guid == effect) return true;
    }
    return false;
}

}  // namespace goblin_shamans

// The 20 s floor between two bombs: the helpers of its tests, further down.
namespace goblin_shamans {

constexpr double kBombFloor = 20.0;   // the owner's floor, seconds between two throws of one bomb by one creature

/// The times the creature began a cast of `ability`, in order.
std::vector<double> throws_of(const self_effects::CastLog& log, int64_t ability) {
    std::vector<double> t;
    for (const self_effects::Cast& c : log.casts) {
        if (c.ability == ability) t.push_back(c.t);
    }
    return t;
}

/// The smallest gap between two neighbours of `times` (1e9 when there are fewer than two).
double smallest_gap(const std::vector<double>& times) {
    double gap = 1e9;
    for (size_t i = 1; i < times.size(); ++i) gap = std::min(gap, times[i] - times[i - 1]);
    return gap;
}

/// The first few times of a list as text.
std::string times_text(const std::vector<double>& times, size_t most = 8) {
    std::string line;
    for (size_t i = 0; i < times.size() && i < most; ++i) {
        char piece[32];
        std::snprintf(piece, sizeof piece, "%s%.1f", i == 0 ? "" : ", ", times[i]);
        line += piece;
    }
    if (times.size() > most) line += ", ...";
    return line;
}

/// The zone actors in the registry now that are the ability's ground effect (`zone` is the zone's record guid).
std::set<uint64_t> zone_actors_of(const world::ActorRegistry& registry, int64_t zone) {
    std::set<uint64_t> out;
    for (const uint64_t id : zone_actors::effect_ids(registry)) {
        const world::WorldActor* a = registry.find(id);
        if (a && zone_actors::i64_value(*a, "LingeringEffectId") == zone) out.insert(id);
    }
    return out;
}

/// The real creature table written to a temp file with some rows' columns replaced (see sequences::table_with_next), loaded into `tables`.  The columns by number: 3 cooldown, 9 gates, 12 conds, 14 starts.
bool load_edited_tables(combat::NpcAbilityData& tables, const std::string& archetype, const std::vector<sequences::RowEdit>& edits, const char* what) {
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::string error;
    const std::string table = sequences::table_with_next(dir, archetype, edits, error, sequences::NextColumn::Keep);
    GOB(!table.empty(), "the table with %s is written (%s)", what, error.c_str());
    if (table.empty()) return false;
    const bool loaded = tables.load(table, dir + "npc_montages.tsv", dir + "npc_targeting.tsv", error);
    GOB(loaded, "... and it loads (%s)", error.c_str());
    return loaded;
}

}  // namespace goblin_shamans

// The Fire Bomb, end to end on the real rows: a Flame Shaman 15 m from a player who stands still throws it from the start and again every 20 s or more (the owner's floor; the fight runs 110 s so five
// bombs fit); each bomb flies for about 3 s and lands on the player (the carrier and its ground-trace child), and the fire it opens is one actor of the ground at the place the bomb fell, for 6 s, that
// burns the player in it each second.  The first bomb is thrown where the shaman stands: 15 m is inside its reach (between two bombs it walks up to melee for its Bludgeon: the world walks a creature up to
// the nearest-reaching attack that is ready, and its tree's own follow-up stops at 16 m).
void test_a_flame_shaman_throws_its_fire_bomb_and_leaves_fire_where_it_falls(Fixture& f) {
    std::printf("a Flame Shaman 15 m from a standing player throws its Fire Bomb, the bomb lands and its fire stands on the ground at the player's place and burns him\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    const std::string path = creature_path(f, kGravehideFlame);
    const combat::CreatureAbility* ranged = row_of(tables, path, kFireBomb);
    const combat::CreatureAbility* melee = nullptr;
    size_t bomb_rows = 0;
    for (const combat::CreatureAbility& t : tables.abilities_of(path) ? *tables.abilities_of(path) : std::vector<combat::CreatureAbility>{}) {
        if (t.ability != kFireBomb) continue;
        ++bomb_rows;
        if (t.min_distance < 0) melee = &t;
        else ranged = &t;
    }
    GOB(bomb_rows == 2 && ranged && melee && !ranged->unknown && !melee->unknown && ranged->min_distance == 240 && ranged->max_distance == 2400 && melee->max_distance == 240 && ranged->arrival_cm == 1600,
        "the tree has the two Fire Bomb rows as the data has them, both playable: 0 to 2.4 m and 2.4 to 24 m, arriving at 16 m (%zu rows)", bomb_rows);
    {
        Fight fight(f, tables, kGravehideFlame, 1500, 0, false);
        GOB(fight.ready, "the world makes the Gravehide Flame Shaman with a player 15 m from it");
        if (!fight.ready) return;
        std::set<uint64_t> seen;
        size_t zones_opened = 0, actors_at_the_place = 0;
        double first_open = -1, nearest_gap = 1e9, first_throw_x = 1e9, first_throw_y = 1e9, nearest_to_player = 1e9;
        bool instigator_ok = true;
        fight.run(110.0, [&](double now) {
            if (const world::WorldActor* shaman = fight.field.w.registry.find(fight.caster)) {
                if (first_throw_x > 1e8 && fight.field.casts1.count(kFireBomb) >= 1) {
                    first_throw_x = shaman->x;
                    first_throw_y = shaman->y;
                }
                nearest_to_player = std::min(nearest_to_player, std::hypot(shaman->x - 1500, shaman->y));
            }
            for (const uint64_t id : zone_actors::effect_ids(fight.field.w.registry)) {
                if (!seen.insert(id).second) continue;
                const world::WorldActor* a = fight.field.w.registry.find(id);
                const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
                if (!a || !c) continue;
                ++zones_opened;
                if (first_open < 0) first_open = now;
                nearest_gap = std::min(nearest_gap, std::hypot(a->x - 1500, a->y));
                if (std::hypot(a->x - 1500, a->y) < 30.0) ++actors_at_the_place;
                instigator_ok = instigator_ok && zone_actors::guid_value(*a, "Instigator") == c->actor.guid && zone_actors::i64_value(*a, "LingeringEffectId") == kFireBombZone;
            }
            return false;
        });
        const size_t casts = fight.field.casts1.count(kFireBomb);
        const double first_cast = fight.field.casts1.first(kFireBomb);
        GOB(casts >= 5 && first_cast > 0 && first_cast < 1.0, "it throws the bomb from the start of the fight and again every 20 s or more (%zu casts in 110 s, the first at %.2f s: %s)", casts, first_cast,
            times_text(throws_of(fight.field.casts1, kFireBomb)).c_str());
        const size_t landed = fight.hits_of(fight.field.player, kFireBombCarrier);
        const size_t children = fight.hits_of(fight.field.player, kFireBombChild);
        GOB(landed >= 5 && landed + 1 >= casts && children == landed, "every bomb that left lands on the player: the carrier %zu times and its ground-trace child %zu times (%zu casts, the last may still be in the air)", landed, children, casts);
        bool child_hurts = children > 0, flight_ok = true;
        for (const combat::IncomingHit& h : fight.field.player.hits) {
            if (h.hit_guid == kFireBombChild) child_hurts = child_hurts && mob_children::health_of(h) < 0;
        }
        const double flight = first_open - first_cast;
        flight_ok = flight > 2.0 && flight < 5.0;
        GOB(child_hurts && flight_ok, "the child hurts him, about %.2f s after the cast began (the montage's fire notify at 2.49 s and the flight of 15 m)", flight);
        GOB(zones_opened >= 5 && actors_at_the_place == zones_opened && nearest_gap < 30.0, "each bomb leaves one actor on the ground within 30 cm of the player, where it fell, not at the shaman (%zu actors, %zu at the place)", zones_opened,
            actors_at_the_place);
        GOB(instigator_ok, "each is the Fire Bomb's patch with the shaman as its Instigator");
        const size_t ticks = fight.zone_hits_of(fight.field.player, kFireBombZoneHit, kFireBombZone);
        GOB(ticks >= 5 * (zones_opened - 1) && ticks <= 6 * zones_opened, "the fire burns him each second of its 6 s (%zu ticks from %zu fires)", ticks, zones_opened);
        GOB(fight.field.stacks(kFireBombBurn) > 0 || [&]() {
                for (const combat::IncomingHit& h : fight.field.player.hits) {
                    if (h.hit_guid == kFireBombZoneHit && !h.effects.empty()) return true;
                }
                return false;
            }(),
            "the fire's tick puts the patch's own burn on him");
        const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
        GOB(std::hypot(first_throw_x, first_throw_y) < 1.0, "the first bomb is thrown where the shaman stands: 15 m is inside its reach (between two bombs it walks up to melee: nearest %.1f m from the player)", nearest_to_player / 100.0);
        GOB(c != nullptr, "the shaman is still in the world at the end");
    }
    {
        // in melee the near row throws it too: the bomb falls at the player's feet
        Fight fight(f, tables, kGravehideFlame, 150, 0, false);
        GOB(fight.ready, "(again) the world makes the shaman with a player 1.5 m from it");
        if (!fight.ready) return;
        fight.run(14.0, [&](double) { return false; });
        const size_t casts = fight.field.casts1.count(kFireBomb);
        GOB(casts >= 1 && fight.field.casts1.first(kFireBomb) < 1.0 && fight.hits_of(fight.field.player, kFireBombChild) >= 1, "in melee it throws the bomb at once and it lands (%zu casts, %zu children)", casts,
            fight.hits_of(fight.field.player, kFireBombChild));
    }
}
AOC_REGISTER_TEST(test_a_flame_shaman_throws_its_fire_bomb_and_leaves_fire_where_it_falls);

// The Fire Shield Aura: 40 s into a fight the Flame Shaman rallies (its 0 s row) and then plays the Aura, whose hit names Self and Ally (mask 5): the shaman carries the effect, which the client is shown
// as an item of its CurrentEffects, for the 20 s the data gives.  The plain shaman's Frenetic Aura names Ally alone (mask 4), so a shaman alone carries none of it.
void test_a_flame_shaman_puts_its_fire_shield_on_itself_by_its_hits_own_mask(Fixture& f) {
    std::printf("a Flame Shaman's Fire Shield Aura (a hit for Self and Ally) lands on the shaman 40 s into the fight and shows in its effects for 20 s; the plain shaman's Frenetic Aura (Ally only) does not land on it\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    const abilities::HitDef* shield_hit = f.catalog->hit(6064631997802283010ll);
    const abilities::HitDef* frenetic_hit = f.catalog->hit(6064629982236180484ll);
    GOB(shield_hit && frenetic_hit && shield_hit->row.applicable_targets == 5 && frenetic_hit->row.applicable_targets == 4, "the data: the Fire Shield's hit names Self and Ally (5), the Frenetic Aura's Ally alone (4)");
    {
        Fight fight(f, tables, kFlameShaman, 1500, 0, false);
        GOB(fight.ready, "the world makes the Flame Shaman with a player 15 m from it");
        if (!fight.ready) return;
        double shown_at = -1, hidden_at = -1;
        double base = -1e9, during = -1e9, after = -1e9;
        bool early = false;
        const auto mitigation = [&]() {
            combat::Fighter* c = fight.field.world.fighter_of(fight.caster);
            const stats::StatValue* v = c ? c->stats().find(kFireMitigation) : nullptr;
            return v ? v->value : -1e9;
        };
        fight.run(75.0, [&](double now) {
            const bool shown = goblin_shamans::shows(fight.field.w.registry, fight.caster, kFireShieldEffect);
            const bool held = fight.field.world.holds_effect(fight.caster, kFireShieldEffect, now);
            if (now > 1.0 && base < -1e8) base = mitigation();
            if (shown_at >= 0 && now > shown_at + 1.0 && during < -1e8) during = mitigation();
            if (hidden_at >= 0 && now > hidden_at + 1.0 && after < -1e8) after = mitigation();
            if (now < 40.0 && (shown || held)) early = true;
            if (shown && held && shown_at < 0) shown_at = now;
            if (shown_at >= 0 && hidden_at < 0 && !shown && !held) hidden_at = now;
            return false;
        });
        const double rally_at = fight.field.casts1.first(kRally), shield_at = fight.field.casts1.first(kFireShield);
        GOB(rally_at >= 40.0 && rally_at < 41.5, "its Rally row comes when its fight is 40 s old (%.2f s)", rally_at);
        GOB(shield_at > rally_at && shield_at < rally_at + 7.0, "the Fire Shield Aura follows it (%.2f s)", shield_at);
        GOB(!early && shown_at > shield_at && shown_at < shield_at + 3.5, "the shaman carries the Fire Shield effect once the aura's hit falls due (%.2f s), and not before 40 s", shown_at);
        GOB(hidden_at > shown_at + 19.0 && hidden_at < shown_at + 21.0, "... it is shown to the clients as one of its CurrentEffects until its 20 s are up (%.2f s to %.2f s)", shown_at, hidden_at);
        GOB(base > -1e8 && during > -1e8 && std::fabs(during - base) > 0.5 && std::fabs(after - base) < 1e-9, "the shield works on the shaman's own stats: its FireMitigation (the share of fire it takes) is %.2f before, %.2f while the shield is up and %.2f after", base, during, after);
        const size_t items = [&]() {
            size_t n = 0;
            const world::WorldActor* a = fight.field.w.registry.find(fight.caster);
            if (a) {
                for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) n += it.item.effect_guid == kFireShieldEffect ? 1 : 0;
            }
            return n;
        }();
        GOB(items <= 1, "(never more than one item of it at the end of the run: %zu)", items);
    }
    {
        Fight fight(f, tables, kShaman, 1500, 0, false);
        GOB(fight.ready, "the world makes the plain Shaman with a player 15 m from it");
        if (!fight.ready) return;
        bool ever = false;
        fight.run(60.0, [&](double now) {
            ever = ever || goblin_shamans::shows(fight.field.w.registry, fight.caster, kFreneticEffect) || fight.field.world.holds_effect(fight.caster, kFreneticEffect, now);
            return false;
        });
        GOB(fight.field.casts1.count(kFreneticAura) >= 1 && !ever, "its Frenetic Aura plays (%zu casts) and puts nothing on it: the hit is for its allies, and it has none beside it", fight.field.casts1.count(kFreneticAura));
    }
}
AOC_REGISTER_TEST(test_a_flame_shaman_puts_its_fire_shield_on_itself_by_its_hits_own_mask);

// The Flee.  The plain Shaman's has a distance of 4 m (its tree's "within 4 m, one time in 2.5, every 12 s"); the montage carries it backwards by its root motion, about 8 m in 2.2 s, and the world holds
// it to exactly that: it ends where the montage's root ends (the actor's scale counted) and never beyond.  The Flame Shaman's Flee asks a distance its tree never sets (the check has no number of
// its own), which the world holds, so the Flame Shaman never flees.
void test_a_shaman_flees_by_the_montages_root_motion_and_a_flame_shaman_never_does(Fixture& f) {
    std::printf("a Shaman 3 m from a player flees by its Flee montage's root motion and no farther; a Flame Shaman never flees\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    const std::string shaman = creature_path(f, kShaman), flame = creature_path(f, kFlameShaman);
    const combat::CreatureAbility* row = row_of(tables, shaman, kFlee);
    const combat::CreatureAbility* flame_row = row_of(tables, flame, kFlee);
    GOB(row && !row->unknown && row->max_distance == 400 && row->cooldown == 12, "the plain Shaman's Flee row: playable within 4 m, a 12 s cooldown");
    GOB(flame_row && (flame_row->unknown || flame_row->max_distance == 0), "the Flame Shaman's Flee row waits for a distance the tree never sets (%s)", flame_row ? (flame_row->unknown ? flame_row->why.c_str() : "within 0 cm") : "no row");
    const abilities::AbilityDef* def = f.catalog->ability(kFlee);
    const combat::MontageData* montage = def && !def->montages.empty() ? tables.montage(def->montages.front().soft_path) : nullptr;
    GOB(montage && montage->length > 2.4 && !montage->root_motion.empty() && montage->root_motion.back().x < -800.0 && !montage->root_unreadable, "the Flee montage carries the creature %.0f cm backwards in its %.2f s", montage ? -montage->root_motion.back().x : 0.0,
        montage ? montage->length : 0.0);
    if (!montage) return;
    {
        Fight fight(f, tables, kShaman, 300, 500, false, 0, 500);   // (a player 3 m to the east of it)
        GOB(fight.ready, "the world makes the plain Shaman with a player 3 m from it");
        if (!fight.ready) return;
        const world::WorldActor* c0 = fight.field.w.registry.find(fight.caster);
        const double scale = c0 ? npc::actor_scale_z(*c0) : 1.0;
        double x_start = 0, y_start = 0, x_end = 0, y_end = 0, furthest = 0, flee_at = -1;
        fight.run(8.0, [&](double now) {
            const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
            if (!c) return true;
            if (flee_at < 0 && fight.field.casts1.count(kFlee) >= 1) {
                flee_at = fight.field.casts1.first(kFlee);
                x_start = c->x;
                y_start = c->y;
            }
            if (flee_at >= 0 && now <= flee_at + 2.4) {   // (while the montage carries it: it carries until its blend out, 2.2 s)
                furthest = std::max(furthest, std::hypot(c->x - x_start, c->y - y_start));
                x_end = c->x;
                y_end = c->y;
            }
            return false;
        });
        GOB(flee_at >= 0 && flee_at < 1.0, "it flees at once, a player being within 4 m (%.2f s)", flee_at);
        // the montage carries until its blend out (the last 0.25 s of its length)
        const combat::MontageData::Step end = montage->root_at(montage->length - 0.25);
        const double expected = std::fabs(end.x) * scale;
        GOB(std::fabs(std::hypot(x_end - x_start, y_end - y_start) - expected) < 3.0 && x_end < x_start - 600.0, "it ends %.0f cm from where it stood, backwards, away from the player: the montage's root travel is %.0f cm (scale %.2f)", std::hypot(x_end - x_start, y_end - y_start), expected, scale);
        GOB(furthest <= expected + 1.0 && std::fabs(y_end - y_start) < 2.0, "it never goes farther than that nor sideways (at most %.0f cm from the start, %.1f cm sideways)", furthest, std::fabs(y_end - y_start));
    }
    {
        // a wall 5 m behind it (the fixture's, 6 m high, from x = -31 m to -29 m) stops the flee where the ground ends: the creature never goes through it
        Fight fight(f, tables, kShaman, -2100, 0, false, -2400, 0);
        GOB(fight.ready, "the world makes the plain Shaman 5 m east of a wall, with a player 3 m east of it");
        if (!fight.ready) return;
        double x_start = 0, x_end = 0, flee_at = -1;
        fight.run(8.0, [&](double now) {
            const world::WorldActor* c = fight.field.w.registry.find(fight.caster);
            if (!c) return true;
            if (flee_at < 0 && fight.field.casts1.count(kFlee) >= 1) {
                flee_at = fight.field.casts1.first(kFlee);
                x_start = c->x;
            }
            if (flee_at >= 0 && now <= flee_at + 2.4) x_end = c->x;
            return false;
        });
        const double travel = x_start - x_end, root = std::fabs(montage->root_at(montage->length - 0.25).x) * 1.25;
        GOB(flee_at >= 0 && travel > 300.0 && x_end > -2900.0 && travel < root - 100.0, "it flees %.0f cm and stops at the wall (at x = %.0f cm, the wall's face is at -2900), short of the montage's %.0f cm", travel, x_end, root);
    }
    {
        Fight fight(f, tables, kFlameShaman, 300, 500, false, 0, 500);
        GOB(fight.ready, "the world makes the Flame Shaman with a player 3 m from it");
        if (!fight.ready) return;
        fight.run(130.0, [&](double) { return false; });
        GOB(fight.field.casts1.count(kFlee) == 0 && fight.field.casts1.count(kFireBomb) >= 5, "it never flees in 130 s, with a player 3 m from it, though it plays its other moves (%zu bombs: %s)", fight.field.casts1.count(kFireBomb),
            fight.field.casts1.text(*f.catalog).substr(0, 120).c_str());
    }
}
AOC_REGISTER_TEST(test_a_shaman_flees_by_the_montages_root_motion_and_a_flame_shaman_never_does);

// The Oozing Bomb: the plain Shaman throws it from 15 m; where it falls the ooze opens (one actor of the ground), and its 1.6 x hit (the zone's InitialHitsIds, which the ability lists as a hit of its own
// too) lands ONCE on whoever is inside at that moment, never on one who comes in later and never a second time; the ooze's own ticks hurt the one inside each second and its debuff is on him.
void test_a_shamans_ooze_lands_its_big_hit_once_when_it_opens(Fixture& f) {
    std::printf("a Shaman's Oozing Bomb leaves its ooze where it falls: the 1.6 x hit lands once on the player inside when it opens, never on a player who comes in later, and its debuff is on him\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    const content::ZoneRow* zone = f.catalog->zone(kOozeZone);
    GOB(zone && zone->placeable() && zone->life_time == 6.0 && zone->tick_rate == 1.0 && zone->hits.count("InitialHitsIds") != 0 && zone->hits.at("InitialHitsIds").front() == kOozeInitial,
        "the data's ooze: 6 s, a tick each second, a sphere the world places, and the 1.6 x hit as its Initial hit");
    if (!zone) return;
    Fight fight(f, tables, kShaman, 1500, 0, true);
    GOB(fight.ready, "the world makes the plain Shaman, a player 15 m from it and a second one far away");
    if (!fight.ready) return;
    std::set<uint64_t> seen;
    std::vector<double> opens;
    double second_in = -1, second_out = -1;
    bool at_place = true;
    fight.run(150.0, [&](double now) {   // (150 s: the owner's 20 s floor between two Oozing Bombs, so six oozes take 100 s and more, with room to spare)
        for (const uint64_t id : zone_actors::effect_ids(fight.field.w.registry)) {
            if (!seen.insert(id).second) continue;
            const world::WorldActor* a = fight.field.w.registry.find(id);
            if (a) at_place = at_place && std::hypot(a->x - 1500, a->y) < 30.0;
            opens.push_back(now);
            // the second player walks into the first ooze 0.8 s after it opens and out again 1.6 s later (long before the next bomb's ooze, 20 s or more after, can open on him)
            if (opens.size() == 1) second_in = now + 0.8;
        }
        if (second_in >= 0 && now >= second_in && second_out < 0) {
            fight.field.place_second(1500, 120);
            if (now >= second_in + 1.6) {
                fight.field.place_second(-20000, 0);
                second_out = now;
            }
        }
        return false;
    });
    const size_t casts = fight.field.casts1.count(kOozingBomb);
    const size_t initial = fight.hits_of(fight.field.player, kOozeInitial);
    GOB(casts >= 6 && opens.size() >= 6 && at_place, "it throws the bomb again and again from the start and each leaves one ooze on the ground at the player's place (%zu casts, %zu oozes)", casts, opens.size());
    GOB(initial == opens.size(), "the 1.6 x hit lands once for each ooze that opened, no more (%zu hits, %zu oozes)", initial, opens.size());
    bool at_the_open = true;
    for (const combat::IncomingHit& h : fight.field.player.hits) {
        if (h.hit_guid != kOozeInitial) continue;
        bool near_open = false;
        for (const double t : opens) near_open = near_open || std::fabs(h.at - t) <= kDt + 1e-6;
        at_the_open = at_the_open && near_open && mob_children::health_of(h) < 0 && h.source_type == content::kSourceTypeZone && h.source_guid == kOozeZone;
    }
    GOB(at_the_open, "every one of them falls on the moment its ooze opens, as a hit of the zone that takes Health");
    GOB(second_in > 0 && second_out > second_in && fight.hits_of(fight.field.player2, kOozeInitial) == 0, "the second player who stood in the first ooze from 0.8 s after it opened took no 1.6 x hit");
    GOB(fight.hits_of(fight.field.player2, kOozeTick) >= 1, "... but its tick hurt him each second he stayed (%zu)", fight.hits_of(fight.field.player2, kOozeTick));
    const size_t ticks = fight.hits_of(fight.field.player, kOozeTick);
    GOB(ticks >= 5 * (opens.size() - 1), "the first player is hurt each second the ooze lasts (%zu ticks from %zu oozes)", ticks, opens.size());
    int debuff = 0;
    {
        // the debuff: the ooze's own effect is on him while he stands in it, and its record says what it does (PhysicalMitigation, 1.1 s)
        Fight again(f, tables, kShaman, 1500, 0, false);
        if (again.ready) {
            again.run(8.0, [&](double) {
                debuff = std::max(debuff, again.field.stacks(kOozeEffect));
                return false;
            });
        }
    }
    const abilities::EffectDef* effect = f.catalog->effect(kOozeEffect);
    GOB(debuff >= 1 && effect && effect->mods.size() == 1 && f.catalog->effect(kOozeEffect)->row.category.find("Debuff") != std::string::npos, "the player carries the ooze's debuff (a Debuff effect with one stat mod) while he stands in it (%d stack)", debuff);
}
AOC_REGISTER_TEST(test_a_shamans_ooze_lands_its_big_hit_once_when_it_opens);

// The Backstab: the data's formula takes half as much again of a target whose back is to the caster (GetAngleBetween(GetTarget(), GetSource()) > 90 degrees, the angle between the way the target faces
// and the direction to the caster).  The assassin stands behind a player who faces away from it (the player's facing is the rig's 0, along +X, and the assassin comes from the west), and in front of
// one who faces it; the same plain hit takes 1.5 times as much from behind.
void test_an_assassins_backstab_lands_half_as_much_again_from_behind(Fixture& f) {
    std::printf("an assassin's Backstab takes half as much again of a player whose back is to it as of one who faces it\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    const abilities::HitDef* hit = f.catalog->hit(kBackstabHit);
    const content::ExprRow* expr = hit && !hit->mods.empty() ? f.catalog->expr(hit->mods.front().value_expr) : nullptr;
    GOB(expr && expr->text.find("GetAngleBetween(GetTarget(), GetSource()) > 90.0") != std::string::npos && expr->text.find("+ 0.5), 1.0") != std::string::npos,
        "the data: the hit's formula multiplies by Max(Float(angle > 90 degrees) + 0.5, 1.0), 1.5 from behind and 1 otherwise");
    double behind = 0, in_front = 0;
    size_t behind_casts = 0, front_casts = 0;
    for (const bool faces_it : {false, true}) {
        Fight fight(f, tables, kAssassin, 150, 0, false);
        GOB(fight.ready, "the world makes the Assassin with a player 1.5 m from it who %s", faces_it ? "faces it" : "has his back to it");
        if (!fight.ready) return;
        if (faces_it) fight.field.player.rig_fighter().face(180.0);
        fight.run(40.0, [&](double) { return false; });
        const combat::IncomingHit* clean = mob_children::clean_hit(fight.field.player, kBackstabHit, content::kSourceTypeAbility, kBackstab);
        (faces_it ? front_casts : behind_casts) = fight.field.casts1.count(kBackstab);
        (faces_it ? in_front : behind) = clean ? -mob_children::health_of(*clean) : 0.0;
    }
    GOB(behind_casts >= 3 && front_casts >= 3, "the assassin backstabs again and again in both fights (%zu and %zu casts in 40 s)", behind_casts, front_casts);
    GOB(behind > 0 && in_front > 0 && std::fabs(behind / in_front - 1.5) < 1e-6, "a clean Backstab takes %.2f from the player with his back to it and %.2f from the one who faces it: %.3f times", behind, in_front, in_front > 0 ? behind / in_front : 0.0);
}
AOC_REGISTER_TEST(test_an_assassins_backstab_lands_half_as_much_again_from_behind);

// The Manic Sneer.  The assassins' tree plays it once its fight is 20 to 30 s old (the number its tree draws) and then again 40 s later (the Pummel timer it starts), and the flayers' plays it as the first step
// of the Severing Spin: the spin begins as soon as the sneer's montage is over.
void test_the_goblins_sneer_on_the_trees_clock_and_the_flayer_spins_after_it(Fixture& f) {
    std::printf("an assassin sneers once its fight is 20 to 30 s old and 40 s apart after; a flayer's sneer is followed by its Severing Spin\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    const abilities::AbilityDef* sneer = f.catalog->ability(kManicSneer);
    const combat::MontageData* sneer_montage = sneer && !sneer->montages.empty() ? tables.montage(sneer->montages.front().soft_path) : nullptr;
    GOB(sneer && sneer_montage && sneer_montage->length > 3.1 && sneer_montage->length < 3.2, "the data: the Manic Sneer is a 3.17 s montage with no hit of its own");
    if (!sneer_montage) return;
    {
        Fight fight(f, tables, kAssassin, 150, 0, false);
        GOB(fight.ready, "the world makes the Assassin with a player 1.5 m from it");
        if (!fight.ready) return;
        fight.run(110.0, [&](double) { return false; });
        const size_t n = fight.field.casts1.count(kManicSneer);
        const double first = fight.field.casts1.first(kManicSneer);
        const double second = fight.field.casts1.first_after(kManicSneer, first + 1.0);
        GOB(n >= 2 && first >= 20.0 && first < 31.0, "it sneers first %.2f s into the fight (the tree draws 20 to 30 s) and %zu times in 110 s: %s", first, n, fight.field.casts1.text(*f.catalog).substr(0, 0).c_str());
        GOB(second > first + 39.0 && second < first + 45.0, "... and again about 40 s after the first (%.2f s)", second - first);
    }
    {
        Fight fight(f, tables, kFlayer, 150, 0, false);
        GOB(fight.ready, "the world makes the Flayer with a player 1.5 m from it");
        if (!fight.ready) return;
        fight.run(70.0, [&](double) { return false; });
        const size_t sneers = fight.field.casts1.count(kManicSneer), spins = fight.field.casts1.count(kSeveringSpin);
        GOB(sneers >= 1 && spins >= 1, "the Flayer sneers (%zu) and spins (%zu) in 70 s", sneers, spins);
        bool each_followed = sneers > 0;
        for (const self_effects::Cast& c : fight.field.casts1.casts) {
            if (c.ability != kManicSneer) continue;
            const double spin = fight.field.casts1.first_after(kSeveringSpin, c.t);
            each_followed = each_followed && spin > c.t + sneer_montage->length - 0.3 && spin < c.t + sneer_montage->length + 0.6;
        }
        GOB(each_followed, "every sneer is followed by the spin as its montage ends, %.2f s later", sneer_montage->length);
    }
}
AOC_REGISTER_TEST(test_the_goblins_sneer_on_the_trees_clock_and_the_flayer_spins_after_it);

// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
//  The 20 s floor between two bombs.  The data holds no such cooldown (the Fire Bomb's ranged row starts 3 s, the Oozing Bomb's rows 2 s and 4 s; neither ability has one of its own), so the floor is
//  the project owner's pick, not the data's: a creature that threw GoblinShaman_FireBomb or GoblinShaman_OozingBomb throws the same ability again no sooner than 20 s after, from any row.
// ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------

// The floor on the real rows: a Flame Shaman (Fire Bomb) and a plain Shaman (Oozing Bomb), each 15 m from a player and 1.5 m from one, fought for 130 s.  No two throws of a bomb by one creature are closer
// than 20 s, from the ranged row or the melee row, each still throws at least 5 in the 130 s and each bomb still leaves its fire or its ooze on the ground.
void test_the_goblin_shamans_throw_a_bomb_no_sooner_than_20_seconds_after_the_last(Fixture& f) {
    std::printf("a Flame Shaman's Fire Bomb and a Shaman's Oozing Bomb are thrown at least 20 s apart, at 15 m and at 1.5 m, from either row; each still throws 5 or more in 130 s and leaves its fire or ooze\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    struct Case {
        const char* leaf;
        const char* name;
        int64_t     bomb;
        int64_t     zone;
        double      px;
        const char* where;
    };
    const Case cases[] = {{kFlameShaman, "Flame Shaman's Fire Bomb", kFireBomb, kFireBombZone, 1500, "15 m"},
                          {kFlameShaman, "Flame Shaman's Fire Bomb", kFireBomb, kFireBombZone, 150, "1.5 m"},
                          {kShaman, "Shaman's Oozing Bomb", kOozingBomb, kOozeZone, 1500, "15 m"},
                          {kShaman, "Shaman's Oozing Bomb", kOozingBomb, kOozeZone, 150, "1.5 m"}};
    for (const Case& c : cases) {
        Fight fight(f, tables, c.leaf, c.px, 0, false);
        GOB(fight.ready, "the world makes the %s's creature with a player %s from it", c.name, c.where);
        if (!fight.ready) return;
        std::set<uint64_t> opened;
        double nearest = 1e9;   // how near the creature came to the player (cm): between two bombs it walks up to melee for its own swing, as its tree says
        fight.run(130.0, [&](double) {
            for (const uint64_t id : zone_actors_of(fight.field.w.registry, c.zone)) opened.insert(id);
            if (const world::WorldActor* shaman = fight.field.w.registry.find(fight.caster)) nearest = std::min(nearest, std::hypot(shaman->x - c.px, shaman->y));
            return false;
        });
        const std::vector<double> t = throws_of(fight.field.casts1, c.bomb);
        const double gap = smallest_gap(t);
        GOB(t.size() >= 5 && gap >= kBombFloor - 1e-6, "%s, player %s: %zu throws in 130 s, the smallest gap between two is %.2f s (the owner's floor is %.0f s) [%s]; nearest it came to the player: %.1f m", c.name, c.where, t.size(),
            gap, kBombFloor, times_text(t).c_str(), nearest / 100.0);
        GOB(opened.size() + 1 >= t.size() && opened.size() >= 5, "... and each leaves its ground effect where it falls (%zu opened for %zu throws, the last may still be in the air)", opened.size(), t.size());
    }
}
AOC_REGISTER_TEST(test_the_goblin_shamans_throw_a_bomb_no_sooner_than_20_seconds_after_the_last);

// The floor alone: the bomb rows of the table are given no cooldown of their own (no timer, no gate, no `starts`), so nothing in the tree holds the bomb back but the floor.  The plain pick (the
// fight's look at its target) throws no sooner than 20 s after the last; the preview pick (the move the creature stands ready with, asked with no target as each cast begins) does not offer the bomb
// again while the floor runs (with no cooldown and no floor it offers the bomb after every throw).
void test_the_floor_alone_holds_the_plain_pick_and_the_preview_pick(Fixture& f) {
    std::printf("with no cooldown of their own on the bomb rows, the floor alone keeps the plain pick and the preview pick from choosing a bomb again for 20 s\n");
    combat::NpcAbilityData unused;
    if (!load_creature_tables(unused)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    struct Case {
        const char* leaf;
        const char* name;
        const char* ability_name;
        int64_t     bomb;
    };
    const Case cases[] = {{kFlameShaman, "Flame Shaman", "GoblinShaman_FireBomb", kFireBomb}, {kShaman, "Shaman", "GoblinShaman_OozingBomb", kOozingBomb}};
    for (const Case& c : cases) {
        const std::string path = creature_path(f, c.leaf);
        GOB(!path.empty(), "the Blueprint table has the %s", c.name);
        if (path.empty()) return;
        // (every row of the bomb: its own timer 0, no gate, no cooldown it starts)
        combat::NpcAbilityData tables;
        if (!load_edited_tables(tables, path, {{c.bomb, "", {{3, "0"}, {9, ""}, {14, ""}}}}, "the bomb rows stripped of their cooldowns")) return;
        size_t bomb_rows = 0, with_timer = 0;
        for (const combat::CreatureAbility& t : tables.abilities_of(path) ? *tables.abilities_of(path) : std::vector<combat::CreatureAbility>{}) {
            if (t.ability != c.bomb) continue;
            ++bomb_rows;
            with_timer += (t.cooldown > 0 || !t.gates.empty() || !t.starts.empty()) ? 1 : 0;
        }
        GOB(bomb_rows == 2 && with_timer == 0, "the %s's tree has its two %s rows with no timer, gate or started cooldown (%zu rows, %zu with one)", c.name, c.ability_name, bomb_rows, with_timer);
        Fight fight(f, tables, c.leaf, 1500, 0, false);
        GOB(fight.ready, "the world makes the %s with a player 15 m from it", c.name);
        if (!fight.ready) return;
        size_t seen = 0;
        std::string after_cast;
        size_t previews = 0, preview_bombs = 0;   // the casts seen, and after how many of them the preview offered the bomb again
        fight.run(60.0, [&](double) {
            const size_t now_throws = throws_of(fight.field.casts1, c.bomb).size();
            if (now_throws > seen) {
                seen = now_throws;
                ++previews;
                after_cast = fight.field.world.next_attack_name(fight.caster);
                preview_bombs += after_cast == c.ability_name ? 1 : 0;
            }
            return false;
        });
        const std::vector<double> t = throws_of(fight.field.casts1, c.bomb);
        const double gap = smallest_gap(t);
        GOB(t.size() >= 3 && gap >= kBombFloor - 1e-6, "the plain pick: %zu throws in 60 s, the smallest gap %.2f s [%s]", t.size(), gap, times_text(t).c_str());
        GOB(previews >= 3 && preview_bombs == 0, "the preview pick: after each of the %zu throws it offers something else (the last: \"%s\"), never the bomb (%zu times it did)", previews, after_cast.c_str(), preview_bombs);
    }
}
AOC_REGISTER_TEST(test_the_floor_alone_holds_the_plain_pick_and_the_preview_pick);

// The chain step.  The Flame Shaman's Rally is given the Fire Bomb as its chain step (a move the tree plays when the Rally's cast ends), the bomb rows have no cooldown of their own and ask only that
// the Rally's cooldown be over (a cooldown the chain lets through, as the tree's own pairs are), so the plain pick cannot throw a bomb in the 40 s after the Rally and only the chain can.  The Rally comes
// once the fight is 10 s old (the tree's fight clock is set to 10 s here) and again when its 40 s are over; the first chain step finds the bomb thrown at the start only about 12 s old and does not play it;
// the second finds it over 50 s old and does.
void test_the_floor_holds_a_bomb_chained_after_another_move(Fixture& f) {
    std::printf("a Fire Bomb chained after the Rally is not thrown while the floor runs, and is thrown when it is over\n");
    combat::NpcAbilityData unused;
    if (!load_creature_tables(unused)) return;
    using namespace goblin_shamans;
    using namespace arsonist_moves;
    const std::string path = creature_path(f, kFlameShaman);
    GOB(!path.empty(), "the Blueprint table has the Flame Shaman");
    if (path.empty()) return;
    combat::NpcAbilityData tables;
    if (!load_edited_tables(tables, path, {{kRally, std::to_string(kFireBomb), {{12, "c0:F o0:cd(Rally) a0:fc(ge,10)"}}}, {kFireBomb, "", {{3, "0"}, {9, ""}, {12, "c0:cd(Rally)"}, {14, ""}}}},
                            "the Rally chained to the Fire Bomb and the bomb rows without cooldowns of their own"))
        return;
    const combat::CreatureAbility* rally = row_of(tables, path, kRally);
    GOB(rally && rally->next.size() == 1 && rally->next.front() == kFireBomb, "the Rally row's chain is the Fire Bomb alone");
    Fight fight(f, tables, kFlameShaman, 1500, 0, false);
    GOB(fight.ready, "the world makes the Flame Shaman with a player 15 m from it");
    if (!fight.ready) return;
    fight.run(100.0, [&](double) { return false; });
    const std::vector<double> bombs = throws_of(fight.field.casts1, kFireBomb);
    const std::vector<double> rallies = throws_of(fight.field.casts1, kRally);
    GOB(rallies.size() >= 2 && rallies[0] >= 10.0 && rallies[0] < 14.0 && rallies[1] > rallies[0] + 39.0, "the Rally comes once the fight is 10 s old (the creature is in its cast until then) and again after its 40 s (%s)", times_text(rallies).c_str());
    if (rallies.size() < 2) return;
    const size_t between = fight.field.casts1.between(kFireBomb, rallies[0], rallies[1] - 0.01);
    GOB(!bombs.empty() && bombs.front() < 1.0 && between == 0, "the bomb thrown at the start is followed by none between the two Rallies: the chain step at the first Rally's end finds the floor running (%zu bombs between %.1f s and %.1f s) [%s]", between,
        rallies[0], rallies[1], times_text(bombs).c_str());
    const size_t chained = fight.field.casts1.between(kFireBomb, rallies[1], rallies[1] + 8.0);
    GOB(chained >= 1, "after the second Rally the chain throws the bomb once the floor is over (%zu bombs within 8 s of it)", chained);
    GOB(smallest_gap(bombs) >= kBombFloor - 1e-6, "no two bombs are closer than 20 s (the smallest gap %.2f s)", smallest_gap(bombs));
}
AOC_REGISTER_TEST(test_the_floor_holds_a_bomb_chained_after_another_move);

// The table of floors is small and owner-made: the two bombs have 20 s and no other ability of any creature has a floor (so no other move of a goblin's tree, and no other creature's, waits for one).
void test_the_owners_cooldown_floors_are_the_two_bombs_and_nothing_else(Fixture& f) {
    std::printf("the owner's cooldown floors: the Fire Bomb and the Oozing Bomb 20 s each, every other ability of every creature none\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace goblin_shamans;
    GOB(combat::owner_cooldown_floor(kFireBomb) == kBombFloor && combat::owner_cooldown_floor(kOozingBomb) == kBombFloor, "the Fire Bomb and the Oozing Bomb have a floor of 20 s");
    const abilities::AbilityDef* fire = f.catalog->ability(kFireBomb);
    const abilities::AbilityDef* ooze = f.catalog->ability(kOozingBomb);
    GOB(fire && ooze && fire->row.name == "GoblinShaman_FireBomb" && ooze->row.name == "GoblinShaman_OozingBomb", "... and those guids are GoblinShaman_FireBomb and GoblinShaman_OozingBomb in the data");
    size_t rows = 0, with_floor = 0, other_with_floor = 0, bomb_rows = 0, creatures_with_floor = 0;
    for (const auto& [archetype, tasks] : tables.by_kind()) {
        bool any = false;
        for (const combat::CreatureAbility& t : tasks) {
            ++rows;
            const bool floored = combat::owner_cooldown_floor(t.ability) > 0;
            with_floor += floored ? 1 : 0;
            any = any || floored;
            if (t.ability == kFireBomb || t.ability == kOozingBomb) ++bomb_rows;
            else other_with_floor += floored ? 1 : 0;
        }
        creatures_with_floor += any ? 1 : 0;
    }
    GOB(rows > 1000 && with_floor == bomb_rows && other_with_floor == 0, "no row of any creature's tree but a bomb's has a floor (%zu rows, %zu with a floor, all %zu of them bomb rows, %zu other)", rows, with_floor, bomb_rows, other_with_floor);
    GOB(creatures_with_floor == 19, "19 Blueprints carry a bomb: 9 with the Fire Bomb and 10 with the Oozing Bomb (%zu)", creatures_with_floor);
    // the other moves of the shamans' trees and the other abilities the brief names are untouched
    const int64_t others[] = {kRally, kFireShield, kFreneticAura, kFlee, kBackstab, kManicSneer, kSeveringSpin, 6064630916490396065ll /* GoblinShaman_BombBarrage */, 6064630134799532106ll /* Melee */};
    bool none = true;
    for (const int64_t id : others) none = none && combat::owner_cooldown_floor(id) == 0.0;
    GOB(none, "Rally, the Fire Shield, the Frenetic Aura, the Flee, the Backstab, the Sneer, the Spin, the Bomb Barrage and the melee swing have none");
}
AOC_REGISTER_TEST(test_the_owners_cooldown_floors_are_the_two_bombs_and_nothing_else);
