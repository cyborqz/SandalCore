// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_mob_rear_tests.inc
//
//  Registered tests of test_worldd_combat: the moves a mob plays at a player who stands behind it (more than 90 degrees off its front): the Skeletons' Whirling Axe, the Giants' Flank Swipe and
//  the Alligators' and Crocodiles' Tail Swipe.  Before, the creature tables held them back: the tree's check "the target is more than so many degrees off my front" was not one the tables could
//  say.  Opening the rows was not enough: a move that stops the creature and does not turn it was only begun once the creature faced its target within 2 degrees, which is the opposite of what
//  these moves ask for.  All of it on the real creature tables, montages and ability data (the checks print their passing line too):
//
//    the condition   89, 90, 91 and 180 degrees, no target, a target that is gone; which group holds only because of it
//    the tables      which rows are open, which kinds, and that the Ocular's blink is still held and why
//    the Ocular      its close blink: a player far off, or one who has his back to it, before and after
//    a Skeleton      the player gets behind it during one of its swings: it spins its axe all round, 6 s apart; in front of it never; a second player in front is hit by the same spin; with a shield as without
//    in front        a player who stands still in front sees no difference to the tick, for every kind that has such a row
//    circling        a player who runs round a Skeleton at 3 m for 60 s: its casts by name, before and after
// ============================================================================

namespace mob_rear {

// The program's CHECK prints only a failure; these print the pass too.
#define REAR(cond, ...) do { \
    if (cond) { std::printf("  [ok ] "); ++g_pass; } \
    else { std::printf("  [FAIL] "); ++g_fail; } \
    std::printf(__VA_ARGS__); std::printf("\n"); std::fflush(stdout); \
} while (0)

// A [measure] line is a number the checks do not decide (it is not counted).  A test also prints it as a passing check where it decides something.
#define REAR_MEASURE(...) do { \
    std::printf("  [measure] "); \
    std::printf(__VA_ARGS__); std::fflush(stdout); \
} while (0)

constexpr int64_t kWhirlingAxe = 6064629286622658580ll, kWhirlingHit = 6064629298560827725ll;
constexpr int64_t kBlink = 6064631370196451529ll, kFlankSwipe = 6064632512767983624ll, kTailSwipe = 6064632949339717632ll;
constexpr int64_t kShieldMarker = 6064629337196200799ll;   // Skeleton_ShieldEquipped
constexpr double  kPi = 3.14159265358979323846;

inline double rad(double degrees) { return degrees * kPi / 180.0; }

/// What a walking player is told every tick: the creature's place and facing, and whether a cast of it is under way.
struct Look {
    double  now = 0, cx = 0, cy = 0, yaw = 0, px = 0, py = 0;   // (px, py: where the player who is asked stands)
    bool    casting = false, began = false;   // a montage is playing / one began on the tick before
    int64_t ability = 0;                       // the ability of that cast
};
using Walk = std::function<void(const Look&, double& x, double& y)>;
/// Which way a player faces (degrees, the world's yaw), asked every tick.
using Face = std::function<double(const Look&)>;

/// A player who looks at the creature.
inline Face looks_at_it() {
    return [](const Look& l) { return std::atan2(l.cy - l.py, l.cx - l.px) * 180.0 / kPi; };
}
/// A player who has his back to the creature.
inline Face turns_his_back() {
    return [](const Look& l) { return std::atan2(l.cy - l.py, l.cx - l.px) * 180.0 / kPi + 180.0; };
}

/// A player who stays `metres` from the creature, `off` degrees from its front, wherever the creature turns.
inline Walk stays_at(double off, double centimetres) {
    return [off, centimetres](const Look& l, double& x, double& y) {
        x = l.cx + centimetres * std::cos(rad(l.yaw + off));
        y = l.cy + centimetres * std::sin(rad(l.yaw + off));
    };
}

/// A player who stands in front of the creature until its first cast is over, and in that moment steps to where he is behind it (`centimetres` from it, as it faces then) and stays there:
/// the creature turns towards its target during most of its swings, so the look after a swing is the one where a player who got behind it meets its front turned the other way.
inline Walk gets_behind_when_the_first_swing_ends(double centimetres, double front_centimetres = -1, double off_degrees = 180.0) {
    struct Step {
        bool   swung = false, jumped = false;
        double x = 0, y = 0;
    };
    auto state = std::make_shared<Step>();
    return [state, centimetres, front_centimetres, off_degrees](const Look& l, double& x, double& y) {
        if (!state->jumped) {
            state->swung = state->swung || l.casting;
            if (state->swung && !l.casting) {
                state->jumped = true;
                state->x = l.cx + centimetres * std::cos(rad(l.yaw + off_degrees));
                state->y = l.cy + centimetres * std::sin(rad(l.yaw + off_degrees));
            }
        }
        if (state->jumped) {
            x = state->x;
            y = state->y;
        } else {
            const double d = front_centimetres > 0 ? front_centimetres : centimetres;
            x = l.cx + d * std::cos(rad(l.yaw));
            y = l.cy + d * std::sin(rad(l.yaw));
        }
    };
}

/// A player who stands still where he is in front of the creature the first time he is asked, `centimetres` from it.
inline Walk stands_still_in_front(double centimetres) {
    struct Spot {
        bool   set = false;
        double x = 0, y = 0;
    };
    auto spot = std::make_shared<Spot>();
    return [spot, centimetres](const Look& l, double& x, double& y) {
        if (!spot->set) {
            spot->set = true;
            spot->x = l.cx + centimetres * std::cos(rad(l.yaw));
            spot->y = l.cy + centimetres * std::sin(rad(l.yaw));
        }
        x = spot->x;
        y = spot->y;
    };
}

/// A player who runs round the creature on a circle of `radius` cm at `speed` cm a second.
inline Walk circles(double radius, double speed) {
    return [radius, speed](const Look& l, double& x, double& y) {
        const double a = speed / radius * l.now;
        x = l.cx + radius * std::cos(a);
        y = l.cy + radius * std::sin(a);
    };
}

struct Cast {
    double      t = 0;
    int64_t     ability = 0;
    std::string name, montage;   // (the montage's own path)
};
struct Tick {
    double  t = 0, x = 0, y = 0, yaw = 0, px = 0, py = 0;   // (px, py: the first player)
    int64_t ability = 0;
    bool    began = false;
};
struct Run {
    bool                                           ran = false;
    std::vector<Cast>                              casts;
    std::vector<Tick>                              ticks;
    std::vector<std::vector<combat::IncomingHit>>  hits;   // for each player
    size_t count(int64_t ability) const {
        size_t n = 0;
        for (const Cast& c : casts) n += c.ability == ability ? 1 : 0;
        return n;
    }
    double first(int64_t ability) const {
        for (const Cast& c : casts) {
            if (c.ability == ability) return c.t;
        }
        return -1;
    }
    double shortest_gap(int64_t ability) const {
        double last = -1, best = 1e9;
        for (const Cast& c : casts) {
            if (c.ability != ability) continue;
            if (last >= 0) best = std::min(best, c.t - last);
            last = c.t;
        }
        return best;
    }
    size_t hits_of(size_t player, int64_t hit_guid) const {
        size_t n = 0;
        if (player < hits.size()) {
            for (const combat::IncomingHit& h : hits[player]) n += h.hit_guid == hit_guid ? 1 : 0;
        }
        return n;
    }
    std::string text() const {
        std::map<std::string, size_t> by_name;
        for (const Cast& c : casts) ++by_name[c.name];
        std::string out;
        for (const auto& [name, n] : by_name) out += (out.empty() ? "" : ", ") + name + " " + std::to_string(n);
        return out;
    }
};

/// A fight of `seconds` of one creature at (0, 0) against the players `walks` move (the first one hits it every second from 0.5 s: the threat that makes it fight him).
inline Run rear_fight(Fixture& f, const combat::NpcAbilityData& tables, const std::string& path, const std::vector<Walk>& walks, double seconds, bool shield_marker = false, const std::vector<Face>& faces = {}) {
    Run run;
    const auto bp = path.empty() ? std::nullopt : f.motion.find(path);
    if (!bp || !tables.abilities_of(path) || walks.empty()) return run;
    BanditOpen made;
    if (!make_bandit_open(f, tables, path, made)) return run;
    Rig rig(4, 20, {});
    if (!rig.ok()) return run;
    combat_rig::World w;
    if (!w.problem.empty()) return run;
    combat::NpcStatBook book(*f.ctx->bundle, *f.ctx->gear);
    combat::CombatWorldConfig cfg;
    cfg.seed = 5;
    combat::CombatWorld world(w.registry, w.npcs.get(), &navfix::shared_nav(), *f.data, *f.catalog, book, f.motion, cfg);
    world.set_ability_data(&tables);
    const uint64_t creature = w.spawn(path, 0, 0, 7, 900, bp->half_height, made.open, &*bp);
    if (creature == 0) return run;
    world.fighter_of(creature);   // (makes the combatant: its starting effects are worked out)
    if (shield_marker) world.seed_own_effect(creature, kShieldMarker);
    const world::WorldActor* actor = w.registry.find(creature);
    std::vector<std::unique_ptr<combat_rig::FakePlayer>> players;
    std::vector<double> px(walks.size()), py(walks.size());
    Look look;
    look.cx = actor->x;
    look.cy = actor->y;
    look.yaw = actor->yaw_degrees;
    for (size_t i = 0; i < walks.size(); ++i) {
        look.px = px[i];
        look.py = py[i];
        walks[i](look, px[i], py[i]);
        players.push_back(std::make_unique<combat_rig::FakePlayer>(rig, 77 + i, combat::Vec3{px[i], py[i], 1098}));
        if (i < faces.size() && faces[i]) {
            look.px = px[i];
            look.py = py[i];
            players.back()->rig_fighter().face(faces[i](look));
        }
        world.add_player(players.back().get());
    }
    const double dt = 1.0 / 15.0;
    GremCastView last;
    double now = 0, next_hit = 0.5;
    while (now < seconds) {
        now += dt;
        look.now = now;
        look.cx = actor->x;
        look.cy = actor->y;
        look.yaw = actor->yaw_degrees;
        look.casting = last.montage != 0;
        look.ability = last.ability;
        for (size_t i = 0; i < walks.size(); ++i) {
            look.px = px[i];
            look.py = py[i];
            walks[i](look, px[i], py[i]);
            players[i]->rig_fighter().move_to({px[i], py[i], 1098});
            look.px = px[i];
            look.py = py[i];
            if (i < faces.size() && faces[i]) players[i]->rig_fighter().face(faces[i](look));
        }
        if (now >= next_hit) {
            next_hit = now + 1.0;
            world.add_threat(creature, 77, 100.0, now);
        }
        if (const stats::StatValue* max_hp = rig.cs->find(content::kGuidMaxHealth)) rig.cs->set_current(content::kGuidHealth, max_hp->value);   // (the fight is about the creature, not the players' life)
        for (size_t i = 0; i < walks.size(); ++i) w.npcs->note_player(77 + i, px[i], py[i], now);
        w.npcs->tick(now);
        world.tick(now);
        const GremCastView view = grem_cast_view(w.registry, creature);
        const bool began = view.montage != 0 && (view.element != last.element || last.montage == 0);
        Tick t;
        t.t = now;
        t.x = actor->x;
        t.y = actor->y;
        t.yaw = actor->yaw_degrees;
        t.px = px[0];
        t.py = py[0];
        t.ability = view.montage != 0 ? view.ability : 0;
        t.began = began;
        run.ticks.push_back(t);
        look.began = began;
        if (began) {
            const abilities::AbilityDef* def = f.catalog->ability(view.ability);
            const combat::MontageData* md = montage_of_cast(f, tables, view.ability, view.montage);
            run.casts.push_back({now, view.ability, def ? def->row.name : std::to_string(view.ability), md ? md->path : std::string()});
        }
        last = view;
    }
    for (auto& p : players) run.hits.push_back(p->hits);
    run.ran = true;
    return run;
}

/// The creature tables with every row that holds `needle` in its conditions held back again (as they were before the rows were opened), and, with `walks` false, without the trees' walks (npc_moves.tsv).
/// `name` is the folder under the temporary folder the copy is written to.
inline bool load_tables_with_held(combat::NpcAbilityData& out, std::string& error, const char* needle, bool walks, const char* name) {
    std::string dir = NPC_MOTION_PATH;
    dir.erase(dir.find_last_of("/\\") + 1);
    std::ifstream in(dir + "npc_abilities.tsv", std::ios::binary);
    if (!in) {
        error = "npc_abilities.tsv cannot be opened";
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::string made;
    size_t from = 0;
    while (from < text.size()) {
        size_t end = text.find('\n', from);
        const bool last_line = end == std::string::npos;
        if (last_line) end = text.size();
        std::string line = text.substr(from, end - from);
        from = end + 1;
        if (needle[0] != 0 && line.find(needle) != std::string::npos) {
            std::vector<std::string> cols;
            size_t at = 0;
            for (;;) {
                const size_t tab = line.find('\t', at);
                if (tab == std::string::npos) {
                    cols.push_back(line.substr(at));
                    break;
                }
                cols.push_back(line.substr(at, tab - at));
                at = tab + 1;
            }
            if (cols.size() > 13) {
                cols[10] = "1";
                cols[13] = "AoCSTC_AngleCheck(inverse)";
                line.clear();
                for (size_t i = 0; i < cols.size(); ++i) line += (i ? "\t" : "") + cols[i];
            }
        }
        made += line;
        if (!last_line) made += '\n';
    }
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / name;
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    const std::string held = (folder / "npc_abilities.tsv").string();
    {
        std::ofstream o(held, std::ios::binary | std::ios::trunc);
        o << made;
    }
    std::filesystem::remove(folder / "npc_moves.tsv", ec);
    if (walks) std::filesystem::copy_file(dir + "npc_moves.tsv", (folder / "npc_moves.tsv").string(), std::filesystem::copy_options::overwrite_existing, ec);   // (the walks of the trees are read from the folder of the abilities)
    return out.load(held, dir + "npc_montages.tsv", dir + "npc_targeting.tsv", error);
}

/// The tables as they were before the rows of the moves for a target behind were opened: every row with a `nang` condition held back again.
inline bool load_held_tables(combat::NpcAbilityData& out, std::string& error) { return load_tables_with_held(out, error, ":nang(", true, "aoc_mob_rear_tables"); }

/// A condition of the kind `nang(degrees)` alone.
inline combat::CondGroup nang_group(double degrees) {
    combat::CondToken t;
    t.operand = 'c';
    t.atom.kind = combat::CondAtom::Kind::AngleOver;
    t.atom.value = degrees;
    return {t};
}

constexpr const char* kSkeleton = "/Monster/Undead/Skeleton/Skeleton.Default__Skeleton_C";
constexpr const char* kKnight = "/Monster/Undead/Skeleton/Skeleton_Knight.Default__Skeleton_Knight_C";

}  // namespace mob_rear

// A1: the condition.  There is a target and it stands MORE than the angle off the creature's front; without a target it is false, where the plain angle check is true.
void test_mob_rear_the_condition_is_over_the_angle_and_false_without_a_target(Fixture&) {
    std::printf("nang(90): a target more than 90 degrees off the front, false without a target; the plain ang(90) holds without one\n");
    using namespace mob_rear;
    combat::CondAtom over, plain;
    over.kind = combat::CondAtom::Kind::AngleOver;
    over.value = 90;
    plain.kind = combat::CondAtom::Kind::Angle;
    plain.value = 90;
    for (const double degrees : {0.0, 89.0, 90.0, 91.0, 180.0}) {
        combat::CondContext c;
        c.has_target = true;
        c.angle = degrees;
        const bool want = degrees > 90.0;
        REAR(combat::eval_atom(over, c) == want, "a target %.0f degrees off the front: nang(90) is %s", degrees, want ? "true" : "false");
        REAR(combat::eval_atom(plain, c) == (degrees <= 90.0), "a target %.0f degrees off the front: ang(90) is %s", degrees, (degrees <= 90.0) ? "true" : "false");
    }
    // the same pair the other way round: the creature stands more than the angle off the TARGET's front
    combat::CondAtom from_target;
    from_target.kind = combat::CondAtom::Kind::TargetAngleOver;
    from_target.value = 90;
    for (const double degrees : {0.0, 89.0, 90.0, 91.0, 180.0}) {
        combat::CondContext c;
        c.has_target = true;
        c.angle = 0;   // (the target's own angle off the creature's front does not matter)
        c.target_angle = degrees;
        REAR(combat::eval_atom(from_target, c) == (degrees > 90.0), "the creature %.0f degrees off its target's front: tnang(90) is %s", degrees, degrees > 90.0 ? "true" : "false");
    }
    combat::CondContext no_one;
    no_one.has_target = false;
    no_one.target_angle = 180;
    REAR(!combat::eval_atom(from_target, no_one), "no target, 180 degrees left in the context: tnang(90) is false");
    combat::CondContext nang_only;
    nang_only.has_target = true;
    nang_only.angle = 180;
    nang_only.target_angle = 0;
    REAR(!combat::eval_atom(from_target, nang_only) && combat::eval_atom(over, nang_only), "the two are not the same: a target behind the creature (nang) is not the creature behind its target (tnang)");
    combat::CondContext none;   // no target (or one that is gone): the angle of the context is what it was
    none.has_target = false;
    none.angle = 180;
    REAR(!combat::eval_atom(over, none), "no target, 180 degrees left in the context: nang(90) is false");
    REAR(combat::eval_atom(plain, none), "no target: ang(90) holds, as it always did");
    combat::CondContext standing_ready;   // the creature only stands ready: nothing behind it
    standing_ready.preview = true;
    REAR(!combat::eval_atom(over, standing_ready), "a creature that only stands ready has no target behind it");
    combat::CondContext timers = none;
    timers.has_target = true;
    timers.angle = 0;
    timers.timers_only = true;
    REAR(combat::eval_atom(over, timers), "asked only about clocks, it counts as holding like every other target condition");
    // a group holds "because of" nang only when it would not hold without it
    combat::CondContext behind;
    behind.has_target = true;
    behind.angle = 120;
    bool by = false;
    REAR(combat::eval_group(nang_group(90), behind, &by) && by, "a group that is the nang alone holds because of it");
    behind.angle = 60;
    REAR(!combat::eval_group(nang_group(90), behind, &by) && !by, "the same group does not hold 60 degrees off");
    combat::CondGroup either = nang_group(90);   // nang(90) or ang(180): holds with or without the first
    combat::CondToken other;
    other.operand = 'o';
    other.atom.kind = combat::CondAtom::Kind::Angle;
    other.atom.value = 180;
    either.push_back(other);
    behind.angle = 120;
    REAR(combat::eval_group(either, behind, &by) && !by, "a group that holds without its nang as well does not hold because of it");
}
AOC_REGISTER_TEST(test_mob_rear_the_condition_is_over_the_angle_and_false_without_a_target);

// A2: the rows.  26 rows of 4 moves were held back by the check; the Skeletons', Giants' and Alligators' (20) and the Ocular's close blink (6) are open now.
void test_mob_rear_the_rows_of_the_moves_for_a_player_behind_are_open(Fixture&) {
    std::printf("the rows of the Whirling Axe, the Flank Swipe, the Tail Swipe and the Ocular's close blink are open\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_rear;
    struct Tally {
        size_t open = 0, held = 0, with_nang = 0;
        std::string kinds, why;
    };
    std::map<int64_t, Tally> by_ability;
    size_t with_nang_total = 0;
    for (const auto& [archetype, tasks] : tables.by_kind()) {
        for (const combat::CreatureAbility& t : tasks) {
            if (t.asks_angle_over()) ++with_nang_total;
            if (t.ability != kWhirlingAxe && t.ability != kBlink && t.ability != kFlankSwipe && t.ability != kTailSwipe) continue;
            Tally& y = by_ability[t.ability];
            (t.unknown ? y.held : y.open) += 1;
            y.with_nang += t.asks_angle_over() ? 1 : 0;
            y.kinds += (y.kinds.empty() ? "" : ", ") + spawns::blueprint_leaf(archetype);
            if (t.unknown) y.why = t.why;
        }
    }
    const struct {
        int64_t     ability;
        const char* name;
        size_t      rows;
        bool        open;
    } want[] = {{kWhirlingAxe, "Whirling Axe", 11, true}, {kFlankSwipe, "Flank Swipe", 3, true}, {kTailSwipe, "Tail Swipe", 6, true}};
    size_t rows = 0;
    for (const auto& w : want) {
        const Tally& y = by_ability[w.ability];
        rows += y.open + y.held;
        REAR_MEASURE("%s: %zu open, %zu held, %zu with a nang; kinds: %s%s%s\n", w.name, y.open, y.held, y.with_nang, y.kinds.c_str(), y.why.empty() ? "" : "; held for: ", y.why.c_str());
        if (w.open) REAR(y.open == w.rows && y.held == 0 && y.with_nang == w.rows, "%s: %zu rows, all open and asking for a target behind (%zu open, %zu held)", w.name, w.rows, y.open, y.held);
        else REAR(y.held == w.rows && y.open == 0 && y.with_nang == 0, "%s: its %zu rows are still held back (%zu held, %zu open)", w.name, w.rows, y.held, y.open);
    }
    REAR(rows == 20, "the three moves have 20 rows in all (%zu)", rows);
    REAR(with_nang_total == 20, "no other row of any creature asks for a target behind it: %zu rows do, 20 are the three open moves'", with_nang_total);
    // the Ocular's close blink: 6 rows, all open, asking where the Ocular stands in its target's view (tnang), and no other row asks that
    size_t blink_rows = 0, blink_open = 0, with_tnang = 0, with_tnang_total = 0;
    std::string blink_kinds;
    for (const auto& [archetype, tasks] : tables.by_kind()) {
        for (const combat::CreatureAbility& t : tasks) {
            bool tn = false;
            for (const combat::CondGroup& g : t.groups) {
                for (const combat::CondToken& k : g) tn = tn || k.atom.kind == combat::CondAtom::Kind::TargetAngleOver;
            }
            with_tnang_total += tn ? 1 : 0;
            if (t.ability != kBlink) continue;
            ++blink_rows;
            blink_open += t.unknown ? 0 : 1;
            with_tnang += tn ? 1 : 0;
            blink_kinds += (blink_kinds.empty() ? "" : ", ") + spawns::blueprint_leaf(archetype);
        }
    }
    REAR_MEASURE("close blink: %zu rows, %zu open, %zu with a tnang; kinds: %s\n", blink_rows, blink_open, with_tnang, blink_kinds.c_str());
    REAR(blink_rows == 6 && blink_open == 6 && with_tnang == 6, "the Ocular's close blink: 6 rows, all open, each asking where the Ocular stands off its target's front (%zu, %zu, %zu)", blink_rows, blink_open, with_tnang);
    REAR(with_tnang_total == 6, "no other row of any creature asks that (%zu)", with_tnang_total);
}
AOC_REGISTER_TEST(test_mob_rear_the_rows_of_the_moves_for_a_player_behind_are_open);

// A3: a Skeleton whose player gets behind it during one of its swings.  The creature stands for a swing and keeps its facing; at its next look the player is more than 90 degrees off, and the
// Whirling Axe, first in its tree, is played as it stands.
void test_mob_rear_a_skeleton_spins_its_axe_at_a_player_who_gets_behind_it(Fixture& f) {
    std::printf("a Skeleton: the player gets behind it as a swing ends, it spins its axe all round (2 m, not 4.5 m), 6 s apart; in front of it never; a second player in front is hit too\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_rear;
    const std::string path = creature_path(f, kSkeleton);
    REAR(!path.empty() && tables.abilities_of(path), "the Skeleton's tree is in the tables");
    if (path.empty() || !tables.abilities_of(path)) return;
    const abilities::AbilityDef* spin = f.catalog->ability(kWhirlingAxe);
    REAR(spin != nullptr, "the data has the Whirling Axe (%s)", spin ? spin->row.name.c_str() : "");
    // behind it at 2 m
    {
        const Run r = rear_fight(f, tables, path, {gets_behind_when_the_first_swing_ends(200)}, 20.0);
        REAR(r.ran && !r.casts.empty(), "a fight of 20 s runs and it casts");
        if (r.ran && !r.casts.empty()) {
            const double first_swing = r.casts.front().t;
            const double spun = r.first(kWhirlingAxe);
            REAR_MEASURE("behind at 2 m after its first cast (%s at %.2f s): casts %s; first spin at %.2f s; spin hits on him %zu\n", r.casts.front().name.c_str(), first_swing, r.text().c_str(), spun, r.hits_of(0, kWhirlingHit));
            REAR(spun > first_swing && spun - first_swing <= 4.0, "it spins its axe within 4 s of the swing he stepped behind it after (%.2f s after it began)", spun - first_swing);
            REAR(r.hits_of(0, kWhirlingHit) >= 1, "the spin hits him at 2 m (%zu hits)", r.hits_of(0, kWhirlingHit));
        }
    }
    // behind it at 4.5 m: the spin does not reach
    {
        const Run r = rear_fight(f, tables, path, {gets_behind_when_the_first_swing_ends(450, 200)}, 20.0);
        REAR(r.ran, "the same fight with him 4.5 m behind it runs");
        REAR_MEASURE("behind at 4.5 m: casts %s; spin hits on him %zu\n", r.text().c_str(), r.hits_of(0, kWhirlingHit));
        REAR(r.hits_of(0, kWhirlingHit) == 0, "the spin never hits him at 4.5 m (%zu hits)", r.hits_of(0, kWhirlingHit));
    }
    // always behind it for 60 s: the spin comes again only after its 6 s
    {
        const Run r = rear_fight(f, tables, path, {stays_at(180, 200)}, 60.0);
        REAR(r.ran, "a fight of 60 s with him always at its back runs");
        std::map<int64_t, size_t> hit_kinds;
        for (const combat::IncomingHit& h : r.hits.empty() ? std::vector<combat::IncomingHit>() : r.hits[0]) ++hit_kinds[h.hit_guid];
        std::string hit_text;
        for (const auto& [guid, n] : hit_kinds) hit_text += (hit_text.empty() ? "" : ", ") + std::to_string(guid) + " x" + std::to_string(n);
        REAR_MEASURE("always behind at 2 m, 60 s: casts %s; shortest gap between two spins %.2f s; hits on him: %s\n", r.text().c_str(), r.shortest_gap(kWhirlingAxe), hit_text.c_str());
        REAR(r.hits_of(0, kWhirlingHit) >= 1, "the spins hit him (%zu hits)", r.hits_of(0, kWhirlingHit));
        REAR(r.count(kWhirlingAxe) >= 3, "it spins its axe again and again (%zu times in 60 s)", r.count(kWhirlingAxe));
        REAR(r.shortest_gap(kWhirlingAxe) >= 5.99, "two spins are at least 6 s apart (%.2f s)", r.shortest_gap(kWhirlingAxe));
    }
    // in front of it: never
    {
        const Run r = rear_fight(f, tables, path, {stays_at(0, 200)}, 60.0);
        REAR(r.ran, "a fight of 60 s with him always in front of it runs");
        REAR_MEASURE("always in front at 2 m, 60 s: casts %s\n", r.text().c_str());
        REAR(r.count(kWhirlingAxe) == 0, "it never spins its axe at a player in front of it (%zu)", r.count(kWhirlingAxe));
        REAR(r.casts.size() >= 5, "it fights him with its other moves (%zu casts)", r.casts.size());
    }
    // a second player in front of it is hit by the spin that is for the first
    {
        const Run r = rear_fight(f, tables, path, {gets_behind_when_the_first_swing_ends(200), stays_at(0, 200)}, 20.0);
        REAR(r.ran && r.hits.size() == 2, "a fight with two players runs");
        REAR_MEASURE("two players: spin hits on the one behind %zu, on the one in front %zu\n", r.hits_of(0, kWhirlingHit), r.hits_of(1, kWhirlingHit));
        REAR(r.hits_of(0, kWhirlingHit) >= 1 && r.hits_of(1, kWhirlingHit) >= 1, "the spin hits both: the one behind it (%zu) and the one in front (%zu)", r.hits_of(0, kWhirlingHit), r.hits_of(1, kWhirlingHit));
    }
    // with a shield as without: a plain Skeleton that carries the shield marker, and the Knight, who always does
    {
        const Run marked = rear_fight(f, tables, path, {gets_behind_when_the_first_swing_ends(200)}, 20.0, true);
        REAR(marked.ran, "a Skeleton with the shield marker fights");
        REAR_MEASURE("Skeleton with the shield marker, behind at 2 m: casts %s; spin hits %zu\n", marked.text().c_str(), marked.hits_of(0, kWhirlingHit));
        REAR(marked.count(kWhirlingAxe) >= 1 && marked.hits_of(0, kWhirlingHit) >= 1, "it spins its axe at him as well (%zu spins, %zu hits)", marked.count(kWhirlingAxe), marked.hits_of(0, kWhirlingHit));
        const std::string knight = creature_path(f, kKnight);
        if (!knight.empty() && tables.abilities_of(knight)) {
            const Run k = rear_fight(f, tables, knight, {gets_behind_when_the_first_swing_ends(200)}, 20.0);
            REAR(k.ran, "a Skeleton Knight fights");
            REAR_MEASURE("Skeleton Knight, behind at 2 m: casts %s; spin hits %zu\n", k.text().c_str(), k.hits_of(0, kWhirlingHit));
            REAR(k.count(kWhirlingAxe) >= 1 && k.hits_of(0, kWhirlingHit) >= 1, "the Knight spins its axe at him (%zu spins, %zu hits)", k.count(kWhirlingAxe), k.hits_of(0, kWhirlingHit));
        } else {
            REAR(false, "the Skeleton Knight is in the tables");
        }
    }
}
AOC_REGISTER_TEST(test_mob_rear_a_skeleton_spins_its_axe_at_a_player_who_gets_behind_it);

// A4: a player who stands still in front of a creature sees no difference: every kind that has such a row fights the same, to the tick, with the rows open and held back.
void test_mob_rear_a_player_who_stands_still_in_front_sees_no_difference(Fixture& f) {
    std::printf("a player who stands still in front of the creature (2 m and 6 m), 60 s, every kind with a row for a target behind: the same fight to the tick with the rows open and held back\n");
    using namespace mob_rear;
    combat::NpcAbilityData open, held;
    if (!load_creature_tables(open)) return;
    std::string error;
    REAR(load_held_tables(held, error), "the tables with those rows held back read (%s)", error.c_str());
    if (!error.empty()) return;
    size_t kinds = 0, same = 0;
    for (const auto& [archetype, tasks] : open.by_kind()) {
        bool has = false;
        for (const combat::CreatureAbility& t : tasks) has = has || (!t.unknown && t.asks_angle_over());
        if (!has) continue;
        ++kinds;
        const std::string leaf = spawns::blueprint_leaf(archetype);
        bool all = true;
        for (const double metres : {2.0, 6.0}) {
            const Run a = rear_fight(f, open, archetype, {stands_still_in_front(metres * 100.0)}, 60.0);
            const Run b = rear_fight(f, held, archetype, {stands_still_in_front(metres * 100.0)}, 60.0);
            if (!a.ran || !b.ran) {
                REAR(false, "%s: the fights at %.0f m run", leaf.c_str(), metres);
                all = false;
                continue;
            }
            bool equal = a.ticks.size() == b.ticks.size() && a.hits.size() == b.hits.size() && a.hits[0].size() == b.hits[0].size();
            size_t first_difference = 0;
            for (size_t i = 0; equal && i < a.ticks.size(); ++i) {
                const Tick &x = a.ticks[i], &y = b.ticks[i];
                if (x.x != y.x || x.y != y.y || x.yaw != y.yaw || x.ability != y.ability || x.began != y.began) {
                    equal = false;
                    first_difference = i;
                }
            }
            for (size_t i = 0; equal && i < a.hits[0].size(); ++i) equal = a.hits[0][i].hit_guid == b.hits[0][i].hit_guid && a.hits[0][i].at == b.hits[0][i].at;
            REAR_MEASURE("%s at %.0f m: %zu casts open, %zu held; %s (first tick that differs: %zu); open: %s; held: %s\n", leaf.c_str(), metres, a.casts.size(), b.casts.size(), equal ? "same" : "DIFFERENT", first_difference, a.text().c_str(), b.text().c_str());
            REAR(equal, "%s, player in front at %.0f m: the same fight to the tick (%zu casts)", leaf.c_str(), metres, a.casts.size());
            all = all && equal;
        }
        same += all ? 1 : 0;
    }
    REAR(kinds == 20 && same == kinds, "%zu of %zu kinds with a row for a target behind show no difference", same, kinds);
}
AOC_REGISTER_TEST(test_mob_rear_a_player_who_stands_still_in_front_sees_no_difference);

// A5: a player who runs round a Skeleton at 3 m for 60 s, and an Ocular: how often what is cast, before the rows were open and after.
void test_mob_rear_a_player_who_runs_round_a_skeleton(Fixture& f) {
    std::printf("a player who runs round a Skeleton at 3 m for 60 s: its casts by name before and after\n");
    using namespace mob_rear;
    combat::NpcAbilityData open, held;
    if (!load_creature_tables(open)) return;
    std::string error;
    REAR(load_held_tables(held, error), "the tables with those rows held back read (%s)", error.c_str());
    if (!error.empty()) return;
    constexpr double kRun = 600.0;   // cm a second
    const std::string skeleton = creature_path(f, kSkeleton);
    const Run before = rear_fight(f, held, skeleton, {circles(300, kRun)}, 60.0);
    const Run after = rear_fight(f, open, skeleton, {circles(300, kRun)}, 60.0);
    REAR(before.ran && after.ran, "the two fights of 60 s run");
    REAR_MEASURE("Skeleton, player circling at 3 m at %.0f cm/s, 60 s, BEFORE: %s\n", kRun, before.text().c_str());
    REAR_MEASURE("Skeleton, player circling at 3 m at %.0f cm/s, 60 s, AFTER:  %s; first spin at %.2f s; spin hits %zu\n", kRun, after.text().c_str(), after.first(kWhirlingAxe), after.hits_of(0, kWhirlingHit));
    REAR(before.count(kWhirlingAxe) == 0, "before, it never spins its axe at a player running round it (%zu)", before.count(kWhirlingAxe));
    // (it turns at 360 degrees a second and a runner on 3 m goes round at about 115 degrees a second: it keeps facing him, he is never behind it, and nothing changes)
    REAR(after.count(kWhirlingAxe) == 0 && after.text() == before.text(), "a runner at 3 m is never behind it: the same casts after (%zu spins)", after.count(kWhirlingAxe));
    // a runner it cannot turn after (1.5 m at 10 m a second: about 380 degrees a second) is behind it again and again
    const Run quick_before = rear_fight(f, held, skeleton, {circles(150, 1000.0)}, 60.0);
    const Run quick_after = rear_fight(f, open, skeleton, {circles(150, 1000.0)}, 60.0);
    REAR(quick_before.ran && quick_after.ran, "the two fights against a runner at 1.5 m and 10 m a second run");
    REAR_MEASURE("Skeleton, player circling at 1.5 m at 1000 cm/s (faster than it turns), 60 s, BEFORE: %s\n", quick_before.text().c_str());
    REAR_MEASURE("Skeleton, player circling at 1.5 m at 1000 cm/s (faster than it turns), 60 s, AFTER:  %s; spin hits %zu; shortest gap %.2f s\n", quick_after.text().c_str(), quick_after.hits_of(0, kWhirlingHit), quick_after.shortest_gap(kWhirlingAxe));
    REAR(quick_before.count(kWhirlingAxe) == 0 && quick_after.count(kWhirlingAxe) >= 1, "it spins its axe at the runner it cannot keep up with (%zu times, none before)", quick_after.count(kWhirlingAxe));
    REAR(quick_after.count(kWhirlingAxe) <= 10 && quick_after.shortest_gap(kWhirlingAxe) >= 5.99, "never more than once in 6 s (%zu in 60 s, the shortest gap %.2f s)", quick_after.count(kWhirlingAxe), quick_after.shortest_gap(kWhirlingAxe));
}
AOC_REGISTER_TEST(test_mob_rear_a_player_who_runs_round_a_skeleton);

// A6: the Giant's backward swipe, measured: a player stands still at 91 to 180 degrees on either side of it and 1.5 to 4.2 m from it as its first swing ends; how many swipes come in 30 s, how many
// land on him, and which of its two swipe montages (left or right) it plays against his side.
void test_mob_rear_a_giant_swipes_at_a_player_wherever_he_stands_behind_it(Fixture& f) {
    std::printf("a Giant's Flank Swipe against a player who stands still 91 to 180 degrees off its front on either side, 1.5 to 4.2 m away: swipes and hits in 30 s\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    using namespace mob_rear;
    const std::string path = creature_path(f, "Giant_Base.Default__Giant_Base_C");
    const abilities::AbilityDef* swipe = f.catalog->ability(kFlankSwipe);
    REAR(!path.empty() && tables.abilities_of(path) && swipe, "the Giant's tree and its Flank Swipe are in the data");
    if (path.empty() || !tables.abilities_of(path) || !swipe) return;
    std::set<int64_t> swipe_hits;
    for (const content::AbilityHitRow& r : swipe->hits) swipe_hits.insert(r.hit_guid);
    size_t places = 0, landed_everywhere = 0, never_landing = 0;
    for (const double degrees : {91.0, 110.0, 135.0, 160.0, 180.0}) {
        for (const double side : {1.0, -1.0}) {
            for (const double metres : {1.5, 2.5, 3.5, 4.2}) {
                const Run r = rear_fight(f, tables, path, {gets_behind_when_the_first_swing_ends(metres * 100.0, 250.0, side * degrees)}, 30.0);
                if (!r.ran) {
                    REAR(false, "the fight at %.0f degrees, %.1f m runs", side * degrees, metres);
                    continue;
                }
                size_t hits = 0;
                for (const combat::IncomingHit& h : r.hits[0]) hits += swipe_hits.count(h.hit_guid) != 0 ? 1 : 0;
                std::string montages;
                std::map<std::string, size_t> by_montage;
                for (const Cast& c : r.casts) {
                    if (c.ability != kFlankSwipe) continue;
                    const size_t dot = c.montage.find_last_of('.');
                    ++by_montage[dot == std::string::npos ? c.montage : c.montage.substr(dot + 1)];
                }
                for (const auto& [name, n] : by_montage) montages += (montages.empty() ? "" : ", ") + name + " x" + std::to_string(n);
                ++places;
                landed_everywhere += hits >= 1 ? 1 : 0;
                never_landing += (r.count(kFlankSwipe) >= 2 && hits == 0) ? 1 : 0;
                REAR(r.count(kFlankSwipe) >= 1 && hits == r.count(kFlankSwipe), "player %+.0f degrees at %.1f m: %zu swipes in 30 s, %zu land on him", side * degrees, metres, r.count(kFlankSwipe), hits);
                REAR_MEASURE("Giant, player %+.0f degrees at %.1f m: %zu swipes, %zu hits on him; first swipe at %.2f s; montages %s\n", side * degrees, metres, r.count(kFlankSwipe), hits, r.first(kFlankSwipe), montages.c_str());
            }
        }
    }
    REAR_MEASURE("%zu places: the swipe landed at %zu, swung again and again without landing at %zu\n", places, landed_everywhere, never_landing);
    // (the tree has the Giant's 12 s timer in one branch only and the ability has no wait of its own: the swipe comes at every look while he stands behind it, about every 3 s, and the Giant does not turn
    // round in between; it lands every time, wherever he stands)
    REAR(places == 40 && landed_everywhere == 40 && never_landing == 0, "the swipe lands on a player at all %zu places (%zu), and there is none where it swings and never lands (%zu)", places, landed_everywhere, never_landing);
}
AOC_REGISTER_TEST(test_mob_rear_a_giant_swipes_at_a_player_wherever_he_stands_behind_it);

// A8: the Ocular's close blink.  Its tree plays it from 12 s into the fight when the player is farther than 5 m, or when the Ocular stands more than 90 degrees off the player's front (he looks away).
// The distance half is checked on the real row (a player held 8 m or 15 m away makes the Ocular walk after him and cast nothing but its first attack, in the world: see the known issues), the facing half
// in the world.
void test_mob_rear_the_ocular_blinks_to_a_player_far_off_or_who_looks_away(Fixture& f) {
    std::printf("the Ocular's close blink: its row holds for a player farther than 5 m or one who has his back to it, not before 12 s; at 3 m it blinks to a player who turns his back and not to one who looks at it\n");
    combat::NpcAbilityData open;
    if (!load_creature_tables(open)) return;
    std::string error;
    using namespace mob_rear;
    const std::string ocular = creature_path(f, "/Ocular/Ocular.Default__Ocular_C");
    if (ocular.empty() || !open.abilities_of(ocular)) {
        REAR(false, "the Ocular is in the tables");
        return;
    }
    // the real row: 12 s into the tree, and (farther than 5 m or more than 90 degrees off the target's front), up to 20 m
    const combat::CreatureAbility* row = nullptr;
    for (const combat::CreatureAbility& t : *open.abilities_of(ocular)) {
        if (t.ability == kBlink) row = &t;
    }
    REAR(row != nullptr && !row->unknown && row->max_distance == 2000.0, "the Ocular's table has the close blink, open, up to 20 m");
    if (!row) return;
    const auto holds = [&](double tree_seconds, double surface_cm, double off_target_front, bool has_target) {
        combat::CondContext c;
        c.has_target = has_target;
        c.tree_seconds = tree_seconds;
        c.surface_distance = surface_cm;
        c.target_angle = off_target_front;
        for (const combat::CondGroup& g : row->groups) {
            if (!combat::eval_group(g, c)) return false;
        }
        return true;
    };
    REAR(holds(13, 800, 0, true), "13 s in, the player 8 m away and looking at it: it blinks");
    REAR(holds(13, 1500, 0, true), "13 s in, the player 15 m away and looking at it: it blinks");
    REAR(!holds(13, 300, 0, true), "13 s in, the player 3 m away and looking at it: it does not");
    REAR(!holds(13, 300, 90, true), "13 s in, the player 3 m away and the Ocular exactly 90 degrees off his front: it does not");
    REAR(holds(13, 300, 91, true), "13 s in, the player 3 m away and the Ocular 91 degrees off his front: it blinks");
    REAR(holds(13, 300, 180, true), "13 s in, the player 3 m away with his back to it: it blinks");
    REAR(!holds(11, 800, 180, true), "11 s in it does not, whatever he does");
    // in the world: the tables as they were (the close blink held), and now
    combat::NpcAbilityData before;
    REAR(load_tables_with_held(before, error, ":tnang(", true, "aoc_mob_rear_tables_blink"), "the tables as they were, with the close blink held, read (%s)", error.c_str());
    if (!error.empty()) return;
    const Run looks = rear_fight(f, open, ocular, {stays_at(0, 300)}, 60.0, false, {looks_at_it()});
    const Run was = rear_fight(f, before, ocular, {stays_at(0, 300)}, 60.0, false, {turns_his_back()});
    const Run now = rear_fight(f, open, ocular, {stays_at(0, 300)}, 60.0, false, {turns_his_back()});
    REAR(looks.ran && was.ran && now.ran, "the three fights of 60 s against a player held 3 m away run");
    REAR_MEASURE("Ocular, player held at 3 m looking at it, 60 s: %s\n", looks.text().c_str());
    REAR_MEASURE("Ocular, player held at 3 m with his back to it, 60 s, BEFORE: %s\n", was.text().c_str());
    REAR_MEASURE("Ocular, player held at 3 m with his back to it, 60 s, AFTER: %s; first blink at %.2f s, shortest gap %.2f s\n", now.text().c_str(), now.first(kBlink), now.shortest_gap(kBlink));
    REAR(looks.count(kBlink) == 0, "no blink to a player at 3 m who looks at it (%zu)", looks.count(kBlink));
    REAR(was.count(kBlink) == 0, "before, no blink to a player who had turned his back (%zu)", was.count(kBlink));
    REAR(now.count(kBlink) >= 3 && now.first(kBlink) >= 12.0, "it blinks to him now, not before 12 s (%zu blinks, the first at %.2f s)", now.count(kBlink), now.first(kBlink));
    REAR(now.count(kBlink) < 2 || now.shortest_gap(kBlink) >= 5.0, "two blinks are at least 5 s apart (%.2f s)", now.shortest_gap(kBlink));
    // where it ends up: a player who stands still with his back to it, and the Ocular at his side 1.3 s after the blink began, the two bodies meeting (the ground and a body in the way are the other blink
    // tests', which play the same Close montage)
    const Run still = rear_fight(f, open, ocular, {stands_still_in_front(300)}, 60.0, false, {turns_his_back()});
    REAR(still.ran && still.count(kBlink) >= 1, "against a player who stands still with his back to it, it blinks (%zu)", still.count(kBlink));
    for (const Cast& c : still.casts) {
        if (c.ability != kBlink) continue;
        double before_gap = -1, after_gap = -1;
        for (const Tick& t : still.ticks) {
            if (before_gap < 0 && t.t >= c.t) before_gap = std::hypot(t.px - t.x, t.py - t.y);
            if (t.t >= c.t + 1.3) {
                after_gap = std::hypot(t.px - t.x, t.py - t.y);
                break;
            }
        }
        REAR_MEASURE("the blink that began at %.2f s: %.0f cm from him when it began, %.0f cm 1.3 s later\n", c.t, before_gap, after_gap);
        REAR(after_gap >= 0 && after_gap <= 320.0 && after_gap <= before_gap + 1.0, "the blink that began at %.2f s ends at his side, the two bodies touching (%.0f cm between the centres, %.0f when it began)", c.t, after_gap, before_gap);
        break;
    }
    // its other moves still come: its attack and its Far A blink in the fight with his back turned, its gaze in the one where he looks at it (with his back turned the blink, first in its tree and on the
    // gaze's own 12 s timer, always takes the place of the gaze)
    std::map<std::string, size_t> after_by_name, looks_by_name;
    for (const Cast& c : now.casts) ++after_by_name[c.name];
    for (const Cast& c : looks.casts) ++looks_by_name[c.name];
    REAR(after_by_name["Ocular_BasicAttack"] >= 1 && after_by_name["Ocular_Blink_FarA"] >= 1, "with his back turned its attack (%zu) and its Far A blink (%zu) still come", after_by_name["Ocular_BasicAttack"], after_by_name["Ocular_Blink_FarA"]);
    REAR(looks_by_name["Ocular_Gaze"] >= 1 && looks_by_name["Ocular_BasicAttack"] >= 1, "looking at it, its gaze (%zu) and its attack (%zu) come as before", looks_by_name["Ocular_Gaze"], looks_by_name["Ocular_BasicAttack"]);
    REAR_MEASURE("gaze casts with his back turned: %zu\n", after_by_name["Ocular_Gaze"]);
}
AOC_REGISTER_TEST(test_mob_rear_the_ocular_blinks_to_a_player_far_off_or_who_looks_away);
