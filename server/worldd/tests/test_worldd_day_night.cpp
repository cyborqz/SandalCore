// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  test_worldd_day_night.cpp  (Living world: the day and the night)
//
//  On the REAL content.db (contentc with the despawning strategy), npc_motion.tsv, the people's look tables beside it and the retail templates:
//
//    the selection   the hour of the game day changes what the Riverlands' points spawn: at hour 7 the selection is what it was (the list of windowed points is a side output, nothing else changes); Citadel of
//                    Steelbloom (RVR_CSB_Base_Pop) has 0 windowed points and keeps its exact hour-7 Forsaken Blades garrison across every hour; the 1,485 points the hour can change follow inclusive whole-hour
//                    windows: at hour 20 the 809 night mobs arrive while day mobs stay (overlap), at hour 21 the 666 day mobs close (559 leave at once, the 107 day goblins of the Killing Fields stay until killed),
//                    at hour 5 the 666 day mobs arrive while night mobs stay (overlap), at hour 6 the 809 night mobs leave, and 10 twilight ravens come at hour 18 and go at hour 22; nothing at the other hours, no
//                    point swaps one mob for another, no point uses a timed strategy; a world started at hour H and a world that reached it are the same, point by point (the asset, the level, the place), for every
//                    hour from 0 to 23; 25 pairs of a day and a night point stand at the same centimetre at Jarrak's Throne
//    the manager     spawns/hour_populations.h on the real world: the clock's edges and a jump over two, backwards, to the same hour and again before the last change is spread; the changes spread over ticks (at most 50
//                    NPCs a tick, the longest tick printed); a mob in a fight, a corpse with its loot, a mob that is waiting for its respawn, a goblin of the 107 alive and killed; the respawn gate; both positions of the
//                    fight switch; the recipes' references stay what they were; the NPCs of a point carry its reference; no wrong actor or id at a place two windows share
//    the world       PlayerWorld::start_day_night follows the world clock a game master sets (the same clock the sky reads), and is off with the spawn filter off
// ============================================================================
#include "content/content_db.h"
#include "fake_client.h"
#include "net/connection.h"
#include "npc/motion_table.h"
#include "protocol/server_guid_allocator.h"
#include "session/actor_view.h"
#include "session/player_world.h"
#include "spawns/area_loader.h"
#include "spawns/captured_spawns.h"
#include "spawns/generic_npc.h"
#include "spawns/hour_populations.h"
#include "spawns/npc_looks.h"
#include "spawns/population.h"
#include "spawns/spawn_filter.h"
#include "world/actor_registry.h"
#include "world/world_clock.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace aoc::worldd;
namespace fs = std::filesystem;

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); g_pass++; } \
    else { std::printf("  [FAIL] %s\n", msg); g_fail++; } \
} while (0)
#define CHECKF(cond, ...) do { \
    if (cond) { g_pass++; } \
    else { std::printf("  [FAIL] "); std::printf(__VA_ARGS__); std::printf("\n"); g_fail++; } \
} while (0)

#ifndef DAYNIGHT_CONTENT_DB_PATH
#define DAYNIGHT_CONTENT_DB_PATH "dist/content/content.db"
#endif
#ifndef DAYNIGHT_MOTION_PATH
#define DAYNIGHT_MOTION_PATH "dist/content/npc_motion.tsv"
#endif

using Wall = std::chrono::steady_clock;
namespace pconn = aoc::protocol::conn;
static constexpr size_t kNone = static_cast<size_t>(-1);

// ---- the world the tests share ----------------------------------------------------------------------------------------------------------------

struct Env {
    std::optional<content::ContentDb>        db;
    std::optional<spawns::CapturedData>      captured;
    npc::MotionTable                         table;
    std::optional<content::PopulationData>   data;
    std::unique_ptr<spawns::NpcLooks>        looks;
    std::optional<spawns::GenericNpcs>       generic;
    spawns::TemplateSource                   templates;
    spawns::SpawnContext                     base;   // the world's own context (PlayerWorld::load_area sets the same: who the data dresses, the open world's camps)
    spawns::AreaConfig                       area = spawns::AreaConfig::riverlands();
    std::string                              motion_path;
    std::string                              db_path;
};
static Env g;

static bool setup() {
    std::string error;
    const char* env = std::getenv("AOC_CONTENT_DB");
    g.db_path = env && *env ? env : DAYNIGHT_CONTENT_DB_PATH;
    g.db = content::ContentDb::open(g.db_path, error);
    if (!g.db) {
        std::printf("  [FAIL] content.db %s does not open: %s\n", g.db_path.c_str(), error.c_str());
        return false;
    }
    g.captured = spawns::CapturedData::load(error);
    if (!g.captured) {
        std::printf("  [FAIL] the captured spawns do not load: %s\n", error.c_str());
        return false;
    }
    const char* env_motion = std::getenv("AOC_NPC_MOTION");
    g.motion_path = env_motion && *env_motion ? env_motion : DAYNIGHT_MOTION_PATH;
    if (!g.table.load(g.motion_path, error)) {
        std::printf("  [FAIL] the Blueprint table %s does not load: %s\n", g.motion_path.c_str(), error.c_str());
        return false;
    }
    g.data = g.db->population_data(error);
    if (!g.data) {
        std::printf("  [FAIL] population_data: %s\n", error.c_str());
        return false;
    }
    const auto combat = g.db->combat_rows(error);
    if (!combat) {
        std::printf("  [FAIL] the combat tables: %s\n", error.c_str());
        return false;
    }
    g.looks = spawns::NpcLooks::load(fs::path(g.motion_path).parent_path().string(), &g.table, &*combat, &*g.captured, error);
    if (!g.looks) {
        std::printf("  [FAIL] the people's looks: %s\n", error.c_str());
        return false;
    }
    g.generic.emplace(*g.captured, &g.table, spawns::GenericConfig{});
    g.templates = spawns::TemplateSource{&*g.captured, &*g.generic, g.looks.get()};
    g.base.hour = 7.0;
    g.base.open_camp_props = true;
    g.base.looks_ok = [](const content::NpcAssetRow& a) { return g.looks->can_dress(a); };
    return true;
}

using Verdict = std::optional<spawns::DataSpawn>;
using Entry = std::tuple<uint64_t, double, double, int64_t, int, double>;   // the point's seed, x, y; the asset, the level, z

static Entry entry_of(const spawns::DataSpawn& s) { return Entry{s.seed, s.x, s.y, s.asset ? s.asset->guid : 0, s.level, s.z}; }

static std::vector<spawns::DataSpawn> select_at(double hour, spawns::PopulationStats& st, std::vector<spawns::WindowedPoint>* windowed) {
    spawns::SpawnContext ctx = g.base;
    ctx.hour = hour;
    const spawns::SpawnFilter filter(ctx, &g.table);
    return spawns::select_data_spawns(*g.data, g.templates, g.area, st, &filter, windowed);
}

static std::vector<spawns::WindowedPoint>      g_windowed;      // the points the hour can change, selected at hour 7
static std::array<std::vector<Verdict>, 24>    g_verdict;       // each of them judged at each hour

struct Change {
    size_t came = 0, went = 0, went_staying = 0, swapped = 0;
};

/// What the hour `to` does to the points when the world stood at hour `from` (the points as they were judged).
static Change change(int from, int to) {
    Change c;
    for (size_t i = 0; i < g_windowed.size(); ++i) {
        const Verdict& a = g_verdict[static_cast<size_t>(from)][i];
        const Verdict& b = g_verdict[static_cast<size_t>(to)][i];
        if (!a && b) {
            ++c.came;
        } else if (a && !b) {
            ++c.went;
            c.went_staying += a->despawn == content::Despawn::NoRespawns ? 1 : 0;
        } else if (a && b && (a->asset != b->asset || a->level != b->level)) {
            ++c.swapped;
        }
    }
    return c;
}

// ---- the selection --------------------------------------------------------------------------------------------------------------------------------

static void test_selection() {
    std::printf("the selection: the points the hour of the game day can change\n");
    spawns::PopulationStats plain_st, win_st;
    const auto t0 = Wall::now();
    const std::vector<spawns::DataSpawn> plain = select_at(7.0, plain_st, nullptr);
    const std::vector<spawns::DataSpawn> with = select_at(7.0, win_st, &g_windowed);
    std::printf("    two selections at hour 7 in %.1f s: %zu NPCs, %zu points follow the hour\n", std::chrono::duration<double>(Wall::now() - t0).count(), with.size(), g_windowed.size());

    // the start at hour 7 is what it was: asking for the windowed points changes nothing else
    bool same = plain.size() == with.size();
    for (size_t i = 0; same && i < plain.size(); ++i) same = entry_of(plain[i]) == entry_of(with[i]) && plain[i].camp_prop == with[i].camp_prop;
    CHECK(same && plain_st.spawned == win_st.spawned && plain_st.filtered == win_st.filtered && plain_st.no_template == win_st.no_template, "the list of windowed points is a side output: the selection at hour 7 is the same list and the same counts");
    const auto dropped = plain_st.filtered.find(spawns::Why::TimeOfDay);
    CHECKF(dropped != plain_st.filtered.end() && dropped->second == 943, "at hour 7 the filter drops 943 points for another hour (%zu)", dropped == plain_st.filtered.end() ? size_t(0) : dropped->second);
    CHECKF(plain_st.spawned == 11989, "and spawns 11,989 NPCs (the world's 12,028 are these and the 39 quest objects its templates add) (%zu)", plain_st.spawned);

    // each point judged at each hour
    const auto t1 = Wall::now();
    for (int h = 0; h < 24; ++h) {
        spawns::SpawnContext ctx = g.base;
        ctx.hour = h;
        const spawns::SpawnFilter filter(ctx, &g.table);
        g_verdict[static_cast<size_t>(h)].clear();
        for (const spawns::WindowedPoint& w : g_windowed) g_verdict[static_cast<size_t>(h)].push_back(spawns::judge_point(*g.data, g.templates, filter, w.in));
    }
    std::printf("    %zu points judged at each of the 24 hours in %.1f s\n", g_windowed.size(), std::chrono::duration<double>(Wall::now() - t1).count());

    // the point's own verdict at hour 7 is what the selection made of it
    bool agrees = true;
    for (size_t i = 0; i < g_windowed.size(); ++i) {
        const Verdict& v = g_verdict[7][i];
        if (g_windowed[i].spawned == kNone) {
            agrees = agrees && !v.has_value();
        } else {
            const spawns::DataSpawn& s = with[g_windowed[i].spawned];
            agrees = agrees && v.has_value() && entry_of(*v) == entry_of(s);
        }
    }
    CHECK(agrees, "judged again at hour 7 each point is the NPC the selection made of it, or nothing");

    // Citadel of Steelbloom (RVR_CSB_Base_Pop) has 0 windowed points and keeps identical spawns at every hour
    size_t csb_windowed = 0;
    for (const spawns::WindowedPoint& w : g_windowed) {
        if (w.in.world_spawn && w.in.world_spawn->name == "RVR_CSB_Base_Pop") ++csb_windowed;
    }
    CHECKF(csb_windowed == 0, "Citadel of Steelbloom (RVR_CSB_Base_Pop) has 0 windowed points (%zu)", csb_windowed);
    const auto csb_entries_of = [&](const std::vector<spawns::DataSpawn>& list) {
        std::vector<Entry> out;
        for (const spawns::DataSpawn& s : list) {
            const auto ws = g.data->world_spawns.find(s.placement);
            if (ws != g.data->world_spawns.end() && ws->second.name == "RVR_CSB_Base_Pop") out.push_back(entry_of(s));
        }
        std::sort(out.begin(), out.end());
        return out;
    };
    const std::vector<Entry> csb_at_7 = csb_entries_of(with);
    std::printf("    Citadel of Steelbloom (RVR_CSB_Base_Pop) at hour 7: %zu spawns\n", csb_at_7.size());
    CHECKF(csb_at_7.size() > 200, "Citadel of Steelbloom spawns its daytime Forsaken Blades garrison at hour 7 (%zu)", csb_at_7.size());

    // which points ever spawn, and how
    size_t ever = 0, ever_staying = 0, timed = 0;
    for (size_t i = 0; i < g_windowed.size(); ++i) {
        bool any = false, staying = false;
        for (int h = 0; h < 24; ++h) {
            const Verdict& v = g_verdict[static_cast<size_t>(h)][i];
            if (!v) continue;
            any = true;
            staying = staying || v->despawn == content::Despawn::NoRespawns;
            timed += v->despawn == content::Despawn::Timed ? 1 : 0;
        }
        ever += any ? 1 : 0;
        ever_staying += staying ? 1 : 0;
    }
    CHECKF(ever == 1485, "1,485 of the points spawn a mob at some hour of the day (%zu)", ever);
    CHECKF(ever_staying == 107, "107 of them have a strategy that lets the mob stay until it is killed (%zu)", ever_staying);
    CHECKF(timed == 0, "none of them uses the timed strategy (%zu verdicts do)", timed);

    // the edges (inclusive endpoints: day 5..20 and night 20..5 overlap at hours 5 and 20; twilight 18..21 leaves at 22)
    const Change at5 = change(4, 5), at6 = change(5, 6), at18 = change(17, 18), at20 = change(19, 20), at21 = change(20, 21), at22 = change(21, 22);
    CHECKF(at5.came == 666 && at5.went == 0, "hour 5 (overlap): 666 day mobs arrive while night stays (%zu came, %zu went)", at5.came, at5.went);
    CHECKF(at6.came == 0 && at6.went == 809, "hour 6: 809 night mobs leave (%zu came, %zu went)", at6.came, at6.went);
    CHECKF(at18.came == 10 && at18.went == 0 && at22.came == 0 && at22.went == 10, "hour 18: 10 twilight ravens come; hour 22: they leave (%zu, %zu; %zu, %zu)", at18.came, at18.went, at22.came, at22.went);
    CHECKF(at20.came == 809 && at20.went == 0, "hour 20 (overlap): 809 night mobs arrive while day stays (%zu came, %zu went)", at20.came, at20.went);
    CHECKF(at21.came == 0 && at21.went == 666 && at21.went_staying == 107, "hour 21: 666 day mobs close (559 leave at once, 107 stay until killed) while night and ravens stay (%zu, %zu, %zu)",
           at21.came, at21.went, at21.went_staying);
    bool quiet = true;
    for (int h = 0; h < 24; ++h) {
        if (h == 5 || h == 6 || h == 18 || h == 20 || h == 21 || h == 22) continue;
        const Change c = change((h + 23) % 24, h);
        quiet = quiet && c.came == 0 && c.went == 0 && c.swapped == 0;
    }
    CHECK(quiet, "no other hour changes a point (0, 10 and 23 among them)");
    size_t swaps = 0;
    for (int a = 0; a < 24; ++a) {
        for (int b = 0; b < 24; ++b) swaps += change(a, b).swapped;
    }
    CHECKF(swaps == 0, "no point turns one mob into another between any two hours (%zu)", swaps);

    // key Riverlands sites still swap as expected (Baneswood, Jarrak's Throne, Killing Fields) and overlap at hours 5 and 20
    for (const char* ws_name : {"RVR_Baneswood_Cemetery_Base_Pop", "RVR_Small_POI_Jarraks_Throne", "RVR_Lionhold_North_Killing_Fields"}) {
        size_t day_only = 0, night_only = 0, overlap_ok = 0;
        for (size_t i = 0; i < g_windowed.size(); ++i) {
            if (!g_windowed[i].in.world_spawn || g_windowed[i].in.world_spawn->name != ws_name) continue;
            const bool d = g_verdict[12][i].has_value() && !g_verdict[2][i].has_value();
            const bool n = g_verdict[2][i].has_value() && !g_verdict[12][i].has_value();
            day_only += d ? 1 : 0;
            night_only += n ? 1 : 0;
            if ((d || n) && g_verdict[5][i].has_value() && g_verdict[20][i].has_value()) ++overlap_ok;
        }
        CHECKF(day_only > 0 && night_only > 0 && overlap_ok == day_only + night_only, "%s swaps day (%zu) and night (%zu) with full overlap at hours 5 and 20 (%zu)", ws_name, day_only, night_only, overlap_ok);
    }

    // a world started at hour H is the world that reached it, point by point, and Steelbloom stays identical across all 24 hours
    size_t bad_hours = 0, csb_bad_hours = 0;
    for (int h = 0; h < 24; ++h) {
        spawns::PopulationStats st;
        const std::vector<spawns::DataSpawn> fresh = select_at(h, st, nullptr);
        if (csb_entries_of(fresh) != csb_at_7) ++csb_bad_hours;
        std::vector<Entry> started, reached;
        for (const spawns::DataSpawn& s : fresh) started.push_back(entry_of(s));
        std::set<size_t> windowed_at_7;
        for (const spawns::WindowedPoint& w : g_windowed) {
            if (w.spawned != kNone) windowed_at_7.insert(w.spawned);
        }
        for (size_t i = 0; i < with.size(); ++i) {
            if (windowed_at_7.count(i) == 0) reached.push_back(entry_of(with[i]));
        }
        for (const Verdict& v : g_verdict[static_cast<size_t>(h)]) {
            if (v) reached.push_back(entry_of(*v));
        }
        std::sort(started.begin(), started.end());
        std::sort(reached.begin(), reached.end());
        if (started != reached) {
            ++bad_hours;
            std::printf("    hour %d: a start has %zu NPCs, reaching it %zu\n", h, started.size(), reached.size());
        }
    }
    CHECKF(csb_bad_hours == 0, "Citadel of Steelbloom (RVR_CSB_Base_Pop) spawns the exact same Forsaken Blades at every hour 0..23 including 0, 5, 6, 7, 12, 20, 21, 22 (%zu hours differ)", csb_bad_hours);
    CHECKF(bad_hours == 0, "for every hour from 0 to 23 a start at that hour spawns the same NPCs as the hour 7 world changed to it (asset, level, place) (%zu hours differ)", bad_hours);

    // two windows at one place: a day mob and a night mob at the same centimetre
    std::map<std::tuple<long long, long long, long long>, std::vector<size_t>> by_place;
    for (size_t i = 0; i < g_windowed.size(); ++i) {
        const spawns::Point& p = g_windowed[i].in.pt;
        by_place[{std::llround(p.x), std::llround(p.y), std::llround(p.z)}].push_back(i);
    }
    size_t pairs = 0, throne = 0;
    for (const auto& [place, list] : by_place) {
        bool day = false, night = false, here = false;
        for (const size_t i : list) {
            const bool by_day = g_verdict[12][i].has_value() && !g_verdict[2][i].has_value();
            const bool by_night = g_verdict[2][i].has_value() && !g_verdict[12][i].has_value();
            day = day || by_day;
            night = night || by_night;
            here = here || g_windowed[i].in.set->name.find("Jarraks_Throne") != std::string::npos;
        }
        pairs += day && night ? 1 : 0;
        throne += day && night && here ? 1 : 0;
    }
    CHECKF(pairs == 26 && throne == 25, "26 places have a day mob and a night mob at the same centimetre, 25 of them at Jarrak's Throne (ravens by day, bats by night) (%zu, %zu)", pairs, throne);
}

// ---- the manager on the real world ------------------------------------------------------------------------------------------------------------

struct Fakes {
    std::set<uint64_t>    dead, fighting;
    std::vector<uint64_t> taken, made;
};

struct Run {
    size_t                            ticks = 0, max_changed = 0;
    double                            max_ms = 0, total_ms = 0;
    spawns::HourPopulations::Stats    before, after;
    uint64_t came() const { return after.came - before.came; }
    uint64_t went() const { return after.went - before.went; }
    uint64_t stayed() const { return after.stayed - before.stayed; }
    uint64_t held() const { return after.held - before.held; }
    uint64_t corpses() const { return after.corpses_left - before.corpses_left; }
    uint64_t adopted() const { return after.adopted - before.adopted; }
    uint64_t passes() const { return after.passes - before.passes; }
};

/// The world ticks (30 a second) with the clock at `hour` until the change is spread.
static Run run_to(spawns::HourPopulations& hp, double& now, double hour) {
    Run r;
    r.before = hp.stats();
    for (int guard = 0; guard < 20000; ++guard) {
        now += 1.0 / 30.0;
        const auto t = Wall::now();
        const size_t changed = hp.tick(now, hour);
        const double ms = std::chrono::duration<double, std::milli>(Wall::now() - t).count();
        ++r.ticks;
        r.max_changed = std::max(r.max_changed, changed);
        r.max_ms = std::max(r.max_ms, ms);
        r.total_ms += ms;
        if (hp.settled()) break;
    }
    r.after = hp.stats();
    return r;
}

/// A client's side of one connection for the scenes below: a fake client, the connection and the view of the registry that serves it, standing at a place.
struct Viewer {
    spawns::Point             place;
    Connection                connection;
    fake::Client              client;
    ActorView                 view;
    Clock::time_point         origin;
    double                    time = 0;
    world::ActorRegistry&     registry;

    static ActorView::Config config_of(uint64_t player) {
        ActorView::Config c;
        c.player_id = player;
        return c;
    }
    Viewer(world::ActorRegistry& reg, uint64_t player, const spawns::Point& at, const Clock::time_point& t0)
        : place(at),
          connection(ConnectionConfig{pconn::OuterHeader{0x500c7696u, 0, 5}, pconn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0),
          client(pconn::OuterHeader{0x500c7696u, 0, 5}, pconn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870),
          view(reg, config_of(player), [](uint32_t) { return false; }),
          origin(t0),
          registry(reg) {}
    /// The world's view pass for `seconds`: ten a second, the client acknowledges what it receives.
    void run(double seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 10.0 + 0.5); ++i) {
            time += 0.1;
            const Clock::time_point t = origin + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(time));
            view.tick(connection, place.x, place.y, t);
            for (auto& pkt : connection.flush(t)) client.receive(pkt);
            connection.receive(client.packet({}), t);
            for (const AckEvent& e : connection.take_ack_events()) view.on_ack(e);
        }
    }
    std::vector<uint64_t> npcs_within(double cm) const {
        std::vector<uint64_t> ids, out;
        registry.query(place.x, place.y, cm, ids);
        for (const uint64_t id : ids) {
            const world::WorldActor* a = registry.find(id);
            if (a && a->kind == world::ActorKind::Npc && std::hypot(a->x - place.x, a->y - place.y) <= cm) out.push_back(id);
        }
        return out;
    }
    size_t not_awake(const std::vector<uint64_t>& ids) const {
        size_t n = 0;
        for (const uint64_t id : ids) n += view.state_of(id) == world::ClientState::Awake ? 0 : 1;
        return n;
    }
};

static void test_manager() {
    std::printf("the hour's population on the real Riverlands\n");
    aoc::protocol::ServerGuidAllocator guids(60, 0x6ee87ee4u);
    const spawns::Minter mint = [&guids] { return guids.next(); };
    world::ActorRegistry registry;
    spawns::SpawnContext ctx = g.base;
    ctx.hour = 7.0;
    const spawns::SpawnFilter filter(ctx, &g.table);
    spawns::AreaSources sources;
    sources.db = &*g.db;
    sources.captured = &*g.captured;
    sources.generic = &*g.generic;
    sources.filter = &filter;
    sources.looks = g.looks.get();
    std::string error;
    const auto load_start = Wall::now();
    auto report = spawns::load_area(registry, sources, g.area, mint, 60, 0.0, error);
    CHECK(report.has_value(), "the Riverlands load at hour 7");
    if (!report) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    std::printf("    loaded in %.1f s: %zu actors, %zu recipes\n", std::chrono::duration<double>(Wall::now() - load_start).count(), registry.size(), report->recipes.size());
    const size_t windowed_n = report->windowed.size();
    CHECK(windowed_n == g_windowed.size(), "the loader keeps the same windowed points the selection names");
    size_t refs = 0, placeholders = 0;
    bool refs_ok = true;
    for (const spawns::WindowedPoint& w : report->windowed) {
        if (w.ref == 0) continue;
        ++refs;
        refs_ok = refs_ok && w.ref <= report->recipes.size();
        placeholders += report->recipes[w.ref - 1].open == nullptr ? 1 : 0;
    }
    CHECKF(refs_ok && refs >= 1485 && refs <= windowed_n && placeholders > 700, "the windowed points have a recipe slot (%zu of %zu), and the ones that spawned nothing at hour 7 (%zu: the night's) an empty one after all the others", refs, windowed_n,
           placeholders);
    const size_t recipes_at_start = report->recipes.size();
    size_t spawned_at_7 = 0;
    for (const spawns::WindowedPoint& w : report->windowed) spawned_at_7 += w.spawned != kNone ? 1 : 0;
    CHECK(report->recipes.size() >= placeholders + spawned_at_7, "the recipes of hour 7 are the loader's, and the empty ones come after them");

    Fakes fk;
    spawns::HourPopulations::Hooks hooks;
    hooks.spawned = [&](uint64_t id, const content::NpcInstanceRow*, const content::NpcRouteRow*) { fk.made.push_back(id); };
    hooks.dead = [&](uint64_t id) { return fk.dead.count(id) != 0; };
    hooks.in_fight = [&](uint64_t id) { return fk.fighting.count(id) != 0; };
    hooks.take_away = [&](uint64_t id) {
        fk.taken.push_back(id);
        registry.remove(id);
    };
    spawns::HourPopulations hp(registry, *report, g.templates, ctx, &g.table, mint, 60, nullptr, hooks, spawns::HourPopulations::Config{});
    const size_t followed = hp.start();
    CHECKF(followed == refs && hp.hour() == 7 && hp.settled(), "the manager follows %zu points and stands at hour 7, settled", followed);
    const auto ref_of = [&](size_t i) { return report->windowed[i].ref; };

    // how the world stands: every point shows what it was judged to at `hour` (a staying goblin may stand where its window is closed)
    const auto census = [&](int hour, size_t& staying) {
        staying = 0;
        size_t wrong = 0;
        for (size_t i = 0; i < windowed_n; ++i) {
            const auto v = hp.view_of(ref_of(i));
            if (!v) continue;
            const world::WorldActor* a = v->actor != 0 ? registry.find(v->actor) : nullptr;
            const Verdict& want = g_verdict[static_cast<size_t>(hour)][i];
            bool ok;
            if (want) {
                ok = a && a->npc.asset_guid == (want->asset ? want->asset->guid : 0) && a->npc.level == want->level && std::fabs(a->x - want->x) < 1.0 && std::fabs(a->y - want->y) < 1.0 &&
                     a->npc.spawn_ref == ref_of(i) && v->open;
            } else if (a && v->lingers) {
                ok = !v->open;
                ++staying;
            } else {
                ok = !v->open;
            }
            if (!ok && ++wrong <= 3) std::printf("    point %zu (reference %u) at hour %d is not what it was judged to be\n", i, ref_of(i), hour);
        }
        return wrong;
    };
    size_t staying = 0;
    CHECK(census(7, staying) == 0, "at the start every point shows what hour 7 says, each NPC carrying its point's reference");

    // the day goblins that stay: their actors at the start
    std::map<uint32_t, uint64_t> goblins;
    for (size_t i = 0; i < windowed_n; ++i) {
        if (ref_of(i) != 0 && g_verdict[12][i] && g_verdict[12][i]->despawn == content::Despawn::NoRespawns) goblins[ref_of(i)] = hp.view_of(ref_of(i))->actor;
    }
    CHECKF(goblins.size() == 107, "107 day points have the strategy that lets the mob stay (%zu)", goblins.size());

    double now = 1.0;
    // ---- a day: hour 18, 19, 20 (overlap), 21 (day closes), 22 (ravens leave), 5 (overlap), 6 (night leaves)
    Run r = run_to(hp, now, 18.0);
    CHECKF(r.came() == 10 && r.went() == 0 && r.passes() == 1, "hour 18: the 10 twilight ravens come (%llu came, %llu went)", static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()));
    CHECK(census(18, staying) == 0, "...and the world is what hour 18 says");
    r = run_to(hp, now, 19.0);
    CHECK(r.came() == 0 && r.went() == 0 && r.passes() == 1, "hour 19: nothing changes");
    const size_t actors_at_19 = registry.size();

    r = run_to(hp, now, 20.0);
    std::printf("    hour 20 (overlap): %llu came, %llu went, %llu stay; %zu ticks, at most %zu NPCs in a tick, the longest tick %.2f ms (all ticks %.0f ms)\n", static_cast<unsigned long long>(r.came()),
                static_cast<unsigned long long>(r.went()), static_cast<unsigned long long>(r.stayed()), r.ticks, r.max_changed, r.max_ms, r.total_ms);
    CHECKF(r.came() == 809 && r.went() == 0 && r.stayed() == 0 && r.held() == 0 && r.corpses() == 0, "hour 20 (overlap): 809 night mobs come while day mobs stay (%llu, %llu, %llu)",
           static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()), static_cast<unsigned long long>(r.stayed()));
    CHECKF(r.max_changed <= 50 && r.ticks >= 16, "the hour-20 arrival is spread over %zu ticks, never more than 50 NPCs made or taken out in one (%zu)", r.ticks, r.max_changed);
    CHECKF(r.max_ms < 250.0, "the longest tick of hour 20 took %.2f ms (a world tick is 33 ms: the numbers above)", r.max_ms);
    CHECK(census(20, staying) == 0 && staying == 0, "the world is what hour 20 says (both day and night open)");
    CHECK(registry.size() == actors_at_19 + 809, "the registry holds 809 more during the hour-20 overlap");

    r = run_to(hp, now, 21.0);
    std::printf("    hour 21 (day closes): %llu came, %llu went, %llu stay; %zu ticks, at most %zu NPCs in a tick, the longest tick %.2f ms\n", static_cast<unsigned long long>(r.came()),
                static_cast<unsigned long long>(r.went()), static_cast<unsigned long long>(r.stayed()), r.ticks, r.max_changed, r.max_ms);
    CHECKF(r.came() == 0 && r.went() == 559 && r.stayed() == 107 && r.held() == 0 && r.corpses() == 0, "hour 21: 559 day mobs leave at once and the 107 goblins stay until killed while twilight ravens stay (%llu, %llu, %llu)",
           static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()), static_cast<unsigned long long>(r.stayed()));
    CHECK(census(21, staying) == 0 && staying == 107, "the world is what hour 21 says, and the 107 goblins stand where their window is closed");
    bool goblins_same = true;
    for (const auto& [ref, actor] : goblins) goblins_same = goblins_same && hp.view_of(ref)->actor == actor && registry.find(actor) != nullptr;
    CHECK(goblins_same, "the goblins are the same actors, still in the world");
    CHECK(registry.size() == actors_at_19 + 809 - 559, "the registry holds 809 more and 559 fewer after day closes");

    r = run_to(hp, now, 22.0);
    CHECKF(r.came() == 0 && r.went() == 10, "hour 22: the 10 twilight ravens leave (%llu)", static_cast<unsigned long long>(r.went()));
    CHECK(census(22, staying) == 0 && staying == 107, "...and the world is what hour 22 says");

    r = run_to(hp, now, 5.0);
    std::printf("    hour 5 (overlap): %llu came, %llu went, %llu kept; %zu ticks, the longest tick %.2f ms\n", static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()),
                static_cast<unsigned long long>(r.adopted()), r.ticks, r.max_ms);
    CHECKF(r.came() == 559 && r.went() == 0 && r.adopted() == 107 && r.max_changed <= 50, "hour 5 (overlap): 559 day mobs come, the 107 goblins that stayed are the point's again, and night stays (%llu, %llu, %llu)",
           static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()), static_cast<unsigned long long>(r.adopted()));
    CHECK(census(5, staying) == 0 && staying == 0, "the world is what hour 5 says");
    goblins_same = true;
    for (const auto& [ref, actor] : goblins) goblins_same = goblins_same && hp.view_of(ref)->actor == actor && registry.find(actor) != nullptr && hp.view_of(ref)->open;
    CHECK(goblins_same, "...with the same 107 goblins");

    r = run_to(hp, now, 6.0);
    std::printf("    hour 6 (night closes): %llu came, %llu went; %zu ticks, the longest tick %.2f ms\n", static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()), r.ticks, r.max_ms);
    CHECKF(r.came() == 0 && r.went() == 809 && r.max_changed <= 50, "hour 6: the night's 809 go (%llu, %llu)", static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()));
    CHECK(census(6, staying) == 0 && staying == 0, "the world is what hour 6 says");

    r = run_to(hp, now, 12.0);
    CHECK(r.came() == 0 && r.went() == 0, "hour 12: nothing changes after dawn");

    // ---- the clock: a jump over two edges, backwards, to the same hour, twice before a tick, and again before the change is spread
    r = run_to(hp, now, 20.5);
    CHECKF(r.passes() == 1 && r.came() == 809 + 10 && r.went() == 0, "a clock set forwards over the edges of hours 18 and 20 is judged once, for hour 20: the night's 809 and the 10 ravens come while day stays (%llu pass, %llu came, %llu went)",
           static_cast<unsigned long long>(r.passes()), static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()));
    CHECK(hp.hour() == 20 && census(20, staying) == 0, "...the world is what hour 20 says");
    const uint64_t passes_before = hp.stats().passes;
    now += 1.0 / 30.0;
    hp.tick(now, 20.9);
    CHECK(hp.stats().passes == passes_before && hp.settled(), "a clock set to another minute of the same hour changes nothing");
    r = run_to(hp, now, 21.5);
    CHECKF(r.passes() == 1 && r.came() == 0 && r.went() == 559 && r.stayed() == 107, "hour 21.5 closes the day shift while night and ravens remain (%llu came, %llu went, %llu stayed)",
           static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()), static_cast<unsigned long long>(r.stayed()));
    r = run_to(hp, now, 19.5);
    CHECKF(r.passes() == 1 && r.came() == 559 && r.went() == 809 && r.adopted() == 107, "a clock set backwards over hours 21 and 20 brings the day back and takes the night away (%llu came, %llu went, %llu adopted)",
           static_cast<unsigned long long>(r.came()), static_cast<unsigned long long>(r.went()), static_cast<unsigned long long>(r.adopted()));
    CHECK(census(19, staying) == 0 && staying == 0, "...the world is what hour 19 says (the goblins that stayed are the points' again)");
    // a clock set twice before the next tick is read once: the second value
    r = run_to(hp, now, 4.0);
    CHECK(r.passes() == 1 && census(4, staying) == 0, "the clock read at the next tick is the one that counts: one change, hour 4");
    // and again, while the first change is still being spread
    now += 1.0 / 30.0;
    hp.tick(now, 19.0);
    for (int i = 0; i < 12; ++i) {
        now += 1.0 / 30.0;
        hp.tick(now, 19.0);
    }
    CHECK(!hp.settled() && hp.hour() == 19, "(a change to hour 19 is under way)");
    const spawns::HourPopulations::Stats mid = hp.stats();
    r = run_to(hp, now, 5.0);
    CHECKF(hp.settled() && hp.hour() == 5 && census(5, staying) == 0, "a clock set to hour 5 before the change to hour 19 was spread starts from the world as it stands, and ends at hour 5");
    CHECK(r.after.passes == mid.passes + 1 && r.max_changed <= 50, "...in one more change, never more than 50 NPCs in a tick");
    r = run_to(hp, now, 12.0);
    CHECK(census(12, staying) == 0 && hp.settled(), "back at hour 12 the day is whole");
    CHECK(report->recipes.size() == recipes_at_start, "no recipe was added or taken away: the references of the NPCs stayed what they were");

    // ---- the points the scenes below stand on (at hour 12 every day point has its mob)
    std::set<size_t> used;
    const auto pick = [&](const auto& pred) {
        for (size_t i = 0; i < windowed_n; ++i) {
            if (used.count(i) != 0 || ref_of(i) == 0 || !pred(i)) continue;
            const auto v = hp.view_of(ref_of(i));
            if (!v || v->actor == 0 || registry.find(v->actor) == nullptr) continue;
            used.insert(i);
            return i;
        }
        return kNone;
    };
    const auto day_immediate = [&](size_t i) { return g_verdict[12][i] && !g_verdict[2][i] && g_verdict[12][i]->despawn == content::Despawn::Immediate; };
    const auto day_staying = [&](size_t i) { return g_verdict[12][i] && !g_verdict[2][i] && g_verdict[12][i]->despawn == content::Despawn::NoRespawns; };
    const size_t respawn_i = pick(day_immediate), fight_i = pick(day_immediate), corpse_i = pick(day_immediate), gone_i = pick(day_immediate);
    const size_t goblin_alive_i = pick(day_staying), goblin_dead_i = pick(day_staying);
    CHECK(respawn_i != kNone && fight_i != kNone && corpse_i != kNone && gone_i != kNone && goblin_alive_i != kNone && goblin_dead_i != kNone, "the scenes find their points: day mobs that leave and day goblins that stay");
    if (respawn_i == kNone || fight_i == kNone || corpse_i == kNone || gone_i == kNone || goblin_alive_i == kNone || goblin_dead_i == kNone) return;
    const auto actor_of = [&](size_t i) { return hp.view_of(ref_of(i))->actor; };

    // the respawn gate while the window is open: a dead NPC's point makes it again, one that still stands does not
    {
        const uint32_t ref = ref_of(respawn_i);
        const uint64_t actor = actor_of(respawn_i);
        CHECK(!hp.respawn_allowed(ref), "while the point's mob stands the aftermath may not make another");
        CHECK(hp.respawn_allowed(ref, actor), "...unless a game master replaces that mob");
        fk.dead.insert(actor);
        CHECK(hp.respawn_allowed(ref), "a dead mob's point makes it again while its window is open");
        fk.dead.erase(actor);
        uint32_t other = 1;
        while (other <= report->recipes.size() && hp.owns(other)) ++other;
        CHECK(other <= report->recipes.size() && hp.respawn_allowed(other), "a point that does not follow the hour is not asked");
    }

    // ---- the edge (hour 21 closes the day window), with a mob in a fight, a corpse with loot, a mob waiting for its respawn, and the goblins alive and dead
    const uint64_t fight_actor = actor_of(fight_i), corpse_actor = actor_of(corpse_i), gone_actor = actor_of(gone_i), alive_actor = actor_of(goblin_alive_i), dead_goblin = actor_of(goblin_dead_i);
    fk.fighting.insert(fight_actor);
    fk.dead.insert(corpse_actor);
    fk.dead.insert(dead_goblin);
    registry.remove(gone_actor);   // killed, its corpse closed, its respawn timer waiting
    fk.taken.clear();
    r = run_to(hp, now, 21.0);
    CHECK(registry.find(fight_actor) == nullptr && std::count(fk.taken.begin(), fk.taken.end(), fight_actor) == 1 && !hp.view_of(ref_of(fight_i))->open && hp.view_of(ref_of(fight_i))->actor == 0,
          "a mob in a fight at the edge is taken out at once (the switch is on)");
    CHECK(registry.find(corpse_actor) != nullptr && !hp.view_of(ref_of(corpse_i))->open && std::count(fk.taken.begin(), fk.taken.end(), corpse_actor) == 0, "a corpse with its loot stays; its point is closed");
    CHECK(!hp.view_of(ref_of(gone_i))->open && hp.view_of(ref_of(gone_i))->actor == 0, "a mob that was waiting for its respawn: its point is closed with nothing to take out");
    CHECK(registry.find(alive_actor) != nullptr && hp.view_of(ref_of(goblin_alive_i))->lingers && !hp.view_of(ref_of(goblin_alive_i))->open, "a goblin that stays is alive, its point closed");
    CHECK(registry.find(dead_goblin) != nullptr && !hp.view_of(ref_of(goblin_dead_i))->lingers && !hp.view_of(ref_of(goblin_dead_i))->open, "a goblin of the 107 that was killed stays as a corpse and nothing stays for it");
    CHECKF(r.corpses() == 2 && r.stayed() == 106 && r.went() == 557, "the change counts 2 corpses left, 106 goblins that stay and 557 mobs taken out (%llu, %llu, %llu)", static_cast<unsigned long long>(r.corpses()),
           static_cast<unsigned long long>(r.stayed()), static_cast<unsigned long long>(r.went()));
    const uint64_t refused_before = hp.stats().respawns_refused;
    const bool none_allowed = !hp.respawn_allowed(ref_of(corpse_i)) && !hp.respawn_allowed(ref_of(gone_i)) && !hp.respawn_allowed(ref_of(goblin_alive_i)) && !hp.respawn_allowed(ref_of(goblin_dead_i)) &&
                              !hp.respawn_allowed(ref_of(fight_i));
    CHECK(none_allowed && hp.stats().respawns_refused >= refused_before + 5, "a mob killed before its window closed does not respawn while the window is closed, a staying goblin killed later does not either");

    // ---- the other position of the switch: a night mob in a fight at hour 6 (when night closes) stays until the fight is over
    const auto night_open = [&](size_t i) { return g_verdict[2][i] && !g_verdict[12][i]; };
    const size_t night_fight_i = pick(night_open);
    CHECK(night_fight_i != kNone, "(a night mob that stands)");
    if (night_fight_i == kNone) return;
    const uint64_t night_actor = actor_of(night_fight_i);
    hp.set_remove_even_in_a_fight(false);
    fk.fighting.insert(night_actor);
    fk.taken.clear();
    r = run_to(hp, now, 6.0);
    CHECK(r.held() == 1 && registry.find(night_actor) != nullptr && hp.view_of(ref_of(night_fight_i))->lingers && std::count(fk.taken.begin(), fk.taken.end(), night_actor) == 0,
          "with the switch off a night mob that is in a fight when night closes (hour 6) stays");
    now += 1.0 / 30.0;
    hp.tick(now, 6.0);
    CHECK(registry.find(night_actor) != nullptr, "...and keeps standing while the fight goes on");
    fk.fighting.erase(night_actor);
    now += 1.0 / 30.0;
    hp.tick(now, 6.0);
    CHECK(registry.find(night_actor) == nullptr && !hp.view_of(ref_of(night_fight_i))->lingers && hp.view_of(ref_of(night_fight_i))->actor == 0, "...and goes when the fight is over");
    hp.set_remove_even_in_a_fight(true);

    // ---- what comes at dawn: the fresh ones are whole and at their points; the goblin that stayed is the point's again; the corpse stays beside the new mob
    CHECK(census(6, staying) == 0, "the world is what hour 6 says");
    CHECK(hp.view_of(ref_of(goblin_alive_i))->actor == alive_actor && hp.view_of(ref_of(goblin_alive_i))->open, "the goblin that stayed is the point's again");
    CHECK(hp.view_of(ref_of(goblin_dead_i))->actor != dead_goblin && registry.find(hp.view_of(ref_of(goblin_dead_i))->actor) != nullptr && registry.find(dead_goblin) != nullptr,
          "the goblin that was killed comes back at the opening, whole, with its corpse still lying there");
    CHECK(hp.view_of(ref_of(corpse_i))->actor != corpse_actor && hp.view_of(ref_of(fight_i))->actor != fight_actor && hp.view_of(ref_of(gone_i))->actor != 0, "the mobs the window had taken or lost come back at the opening");
    const uint64_t refused_now = hp.stats().respawns_refused;
    CHECK(!hp.respawn_allowed(ref_of(corpse_i)) && hp.stats().respawns_refused == refused_now + 1, "a timer that was left over from before no longer makes a second mob (another one of the point stands)");
    bool unique = true;
    std::set<uint64_t> ids;
    registry.for_each([&](const world::WorldActor& a) { unique = unique && ids.insert(a.id).second; });
    CHECK(unique, "every actor has its own id");

    // ---- a mob that was killed while the aftermath does not respawn (--no-respawn, --no-loot): it stays dead, the opening of its window does not bring it back
    {
        r = run_to(hp, now, 12.0);
        const size_t killed_i = pick(day_immediate), missing_i = pick(day_immediate);
        CHECK(killed_i != kNone && missing_i != kNone, "(two day mobs that stand)");
        if (killed_i == kNone || missing_i == kNone) return;
        const uint64_t killed_actor = actor_of(killed_i), missing_actor = actor_of(missing_i);
        fk.dead.insert(killed_actor);      // killed, its corpse still lying there
        registry.remove(missing_actor);    // killed, its corpse closed
        hp.set_remake_dead(false);
        r = run_to(hp, now, 21.0);
        CHECK(!hp.view_of(ref_of(killed_i))->open && !hp.view_of(ref_of(missing_i))->open, "(their window closes at hour 21 with them dead)");
        r = run_to(hp, now, 5.0);
        CHECKF(r.came() == 557 && !hp.view_of(ref_of(killed_i))->open && hp.view_of(ref_of(killed_i))->actor == killed_actor && !hp.view_of(ref_of(missing_i))->open && hp.view_of(ref_of(missing_i))->actor == 0,
               "with no respawn in the world the window opens and the two mobs killed before it closed do not come back (%llu mobs came: the other 557)", static_cast<unsigned long long>(r.came()));
        CHECK(registry.find(missing_actor) == nullptr, "...and nothing stands where the one with no corpse stood");
        hp.set_remake_dead(true);
        r = run_to(hp, now, 12.0);
        CHECKF(r.came() == 2 && hp.view_of(ref_of(killed_i))->open && hp.view_of(ref_of(missing_i))->open && hp.view_of(ref_of(killed_i))->actor != killed_actor,
               "with respawns back on, the next judgement makes them (%llu came)", static_cast<unsigned long long>(r.came()));
        CHECK(census(12, staying) == 0, "...and the world is what hour 12 says");
    }

    // ---- two windows at one place: ravens by day, bats by night, one mob at a time, the right one
    std::map<std::tuple<long long, long long, long long>, std::vector<size_t>> by_place;
    for (size_t i = 0; i < windowed_n; ++i) {
        const spawns::Point& p = report->windowed[i].in.pt;
        by_place[{std::llround(p.x), std::llround(p.y), std::llround(p.z)}].push_back(i);
    }
    std::vector<std::pair<size_t, size_t>> pairs;   // (the day point, the night point)
    size_t view_pair = kNone, throne = 0;          // the pairs at Jarrak's Throne, and the one the client stands on
    for (const auto& [place, list] : by_place) {
        size_t day = kNone, night = kNone;
        for (const size_t i : list) {
            if (g_verdict[12][i] && !g_verdict[2][i]) day = i;
            if (g_verdict[2][i] && !g_verdict[12][i]) night = i;
        }
        if (day == kNone || night == kNone) continue;
        pairs.emplace_back(day, night);
        if (report->windowed[day].in.set->name.find("Jarraks_Throne") != std::string::npos) {
            ++throne;
            if (view_pair == kNone) view_pair = pairs.size() - 1;
        }
    }
    CHECKF(pairs.size() == 26 && throne == 25 && view_pair != kNone, "26 places are shared by a day point and a night point, 25 of them at Jarrak's Throne (%zu, %zu)", pairs.size(), throne);
    if (view_pair == kNone) return;
    const auto stands_at = [&](size_t i, size_t& n) {
        n = 0;
        uint64_t found = 0;
        const spawns::Point& p = report->windowed[i].in.pt;
        std::vector<uint64_t> near;
        registry.query(p.x, p.y, 15000.0, near);   // (the 150 m ring a player sees)
        for (const uint64_t id : near) {
            const world::WorldActor* a = registry.find(id);
            if (a && a->kind == world::ActorKind::Npc && std::fabs(a->x - p.x) < 1.0 && std::fabs(a->y - p.y) < 1.0 && fk.dead.count(id) == 0) {
                ++n;
                found = id;
            }
        }
        return found;
    };
    r = run_to(hp, now, 12.0);
    // ---- what a player sees: two clients with their views of the registry (the fake client the other view tests use): one on the first shared place of Jarrak's Throne, one at Miraleth, the densest place
    {
        const Clock::time_point tview{std::chrono::seconds(5000)};
        spawns::Point miraleth;
        miraleth.x = -638156.0;
        miraleth.y = 635757.0;
        miraleth.z = 15576.0;
        Viewer throne(registry, 1, report->windowed[pairs[view_pair].first].in.pt, tview);
        Viewer town(registry, 2, miraleth, tview);
        const auto view_for = [&](double seconds) {
            throne.run(seconds);
            town.run(seconds);
        };
        view_for(60.0);
        const std::vector<uint64_t> throne_noon = throne.npcs_within(14000.0), town_noon = town.npcs_within(14000.0);
        const uint64_t day_actor = hp.view_of(ref_of(pairs[view_pair].first))->actor, night_actor_before = hp.view_of(ref_of(pairs[view_pair].second))->actor;
        CHECKF(throne_noon.size() > 10 && throne.not_awake(throne_noon) == 0, "the client at Jarrak's Throne opened every one of the %zu mobs within 140 m (%zu not awake)", throne_noon.size(), throne.not_awake(throne_noon));
        CHECKF(town_noon.size() > 30 && town.not_awake(town_noon) == 0, "the client at Miraleth opened every one of the %zu mobs within 140 m (%zu not awake)", town_noon.size(), town.not_awake(town_noon));
        CHECK(day_actor != 0 && throne.view.state_of(day_actor) == world::ClientState::Awake && night_actor_before == 0, "...at the shared place the day mob, and no night mob there");
        const size_t throne_destroyed = throne.view.stats().closes_destroyed, town_destroyed = town.view.stats().closes_destroyed;
        const std::set<uint64_t> throne_before(throne_noon.begin(), throne_noon.end()), town_before(town_noon.begin(), town_noon.end());
        // hour 20 overlap: night mobs open while day mobs remain open
        for (int guard = 0; guard < 5000; ++guard) {
            now += 1.0 / 30.0;
            hp.tick(now, 20.0);
            view_for(0.1);
            if (hp.settled()) break;
        }
        view_for(10.0);
        const uint64_t night_actor = hp.view_of(ref_of(pairs[view_pair].second))->actor;
        CHECK(night_actor != 0 && night_actor != day_actor && registry.find(day_actor) != nullptr && throne.view.state_of(day_actor) == world::ClientState::Awake &&
                  throne.view.state_of(night_actor) == world::ClientState::Awake,
              "at overlap hour 20 both the day mob and the night mob are awake at the shared place");
        // hour 21: day mobs close while night mobs stay open
        const double change_began = throne.time;
        for (int guard = 0; guard < 5000; ++guard) {
            now += 1.0 / 30.0;
            hp.tick(now, 21.0);
            view_for(0.1);
            if (hp.settled()) break;
        }
        // every open and close of the change done, and when (the world's seconds since the clock was set)
        double done_at = -1.0;
        for (int i = 0; i < 600 && done_at < 0; ++i) {
            view_for(0.1);
            if (throne.not_awake(throne.npcs_within(14000.0)) == 0 && town.not_awake(town.npcs_within(14000.0)) == 0) done_at = throne.time - change_began;
        }
        view_for(20.0);
        const std::vector<uint64_t> throne_night = throne.npcs_within(14000.0), town_night = town.npcs_within(14000.0);
        size_t gone = 0, still_open = 0, town_gone = 0, town_still_open = 0;
        for (const uint64_t id : throne_before) {
            if (registry.find(id) != nullptr) continue;
            ++gone;
            still_open += throne.view.state_of(id) == world::ClientState::None ? 0 : 1;
        }
        for (const uint64_t id : town_before) {
            if (registry.find(id) != nullptr) continue;
            ++town_gone;
            town_still_open += town.view.state_of(id) == world::ClientState::None ? 0 : 1;
        }
        CHECKF(gone >= 1 && still_open == 0, "the mobs the change took out within 140 m of Jarrak's Throne (%zu) are closed for the client", gone);
        CHECKF(town_gone >= 20 && town_still_open == 0, "...and the %zu within 140 m of Miraleth are closed for that client", town_gone);
        CHECKF(throne.view.stats().closes_destroyed >= throne_destroyed + gone && town.view.stats().closes_destroyed >= town_destroyed + town_gone, "...each with a close of its own (%zu and %zu closes)",
               throne.view.stats().closes_destroyed - throne_destroyed, town.view.stats().closes_destroyed - town_destroyed);
        CHECKF(throne.not_awake(throne_night) == 0 && town.not_awake(town_night) == 0, "every mob now within 140 m is open for each client, the night's that came and the goblins that stay (%zu and %zu mobs, %zu and %zu not awake)",
               throne_night.size(), town_night.size(), throne.not_awake(throne_night), town.not_awake(town_night));
        CHECKF(town_night.size() > 100 && town_night.size() > town_noon.size(), "Miraleth at night holds the 127 mobs that come and more than by day (%zu, by day %zu)", town_night.size(), town_noon.size());
        CHECKF(done_at >= 0.0 && done_at <= 8.0, "every open and close of the change was done within %.1f s of the clock being set (the spreading is about 1.2 s of it)", done_at);
        CHECK(registry.find(day_actor) == nullptr && throne.view.state_of(day_actor) == world::ClientState::None &&
                  throne.view.state_of(night_actor) == world::ClientState::Awake && throne.view.channel_of(night_actor) != 0,
              "at hour 21 the shared place's day mob is closed and the night mob, another actor with its own channel, stays open");
        CHECKF(throne.view.stats().broken == 0 && throne.view.stats().refused_opens == 0 && town.view.stats().broken == 0 && town.view.stats().refused_opens == 0,
               "no actor was broken or refused by either client's view (%zu, %zu refused)", throne.view.stats().refused_opens, town.view.stats().refused_opens);
        // and the other way round at dawn of the next day
        for (int guard = 0; guard < 5000; ++guard) {
            now += 1.0 / 30.0;
            hp.tick(now, 12.0);
            view_for(0.1);
            if (hp.settled()) break;
        }
        view_for(30.0);
        const std::vector<uint64_t> throne_day = throne.npcs_within(14000.0), town_day = town.npcs_within(14000.0);
        const uint64_t day_again = hp.view_of(ref_of(pairs[view_pair].first))->actor;
        CHECK(throne.not_awake(throne_day) == 0 && town.not_awake(town_day) == 0 && day_again != 0 && day_again != day_actor && throne.view.state_of(day_again) == world::ClientState::Awake &&
                  throne.view.state_of(night_actor) == world::ClientState::None && registry.find(night_actor) == nullptr,
              "back at hour 12 the night mob is closed and the day mob comes again as a new actor, open for the client; Miraleth's day mobs are open again too");
        CHECK(town.view.stats().broken == 0 && town.view.stats().refused_opens == 0, "...and the Miraleth client's view still shows nothing broken or refused");
    }

    bool day_ok = true, overlap_ok = true, night_ok = true;
    for (const auto& [day, night] : pairs) {
        size_t n_day = 0;
        const uint64_t d = stands_at(day, n_day);   // (the two points have one place)
        const world::WorldActor* a = d ? registry.find(d) : nullptr;
        day_ok = day_ok && n_day == 1 && a && a->npc.asset_guid == g_verdict[12][day]->asset->guid && a->npc.spawn_ref == ref_of(day);
        (void)night;
    }
    CHECK(day_ok, "by day exactly one mob stands at each shared place, the day point's own");
    r = run_to(hp, now, 20.0);
    for (const auto& [day, night] : pairs) {
        size_t n = 0;
        stands_at(day, n);
        overlap_ok = overlap_ok && n == 2;
        (void)night;
    }
    CHECK(overlap_ok, "at overlap hour 20 both the day mob and the night mob stand at each shared place");
    r = run_to(hp, now, 2.0);
    for (const auto& [day, night] : pairs) {
        size_t n = 0;
        const uint64_t d = stands_at(night, n);
        const world::WorldActor* a = d ? registry.find(d) : nullptr;
        night_ok = night_ok && n == 1 && a && a->npc.asset_guid == g_verdict[2][night]->asset->guid && a->npc.spawn_ref == ref_of(night);
    }
    CHECK(night_ok, "by night (hour 2) exactly one mob stands at each, the night point's own, with its own reference");

    // ---- the day is whole again at hour 7, as at the start
    r = run_to(hp, now, 7.0);
    CHECK(census(7, staying) == 0 && hp.settled(), "back at hour 7 every point shows what it did at the start");
    CHECK(report->recipes.size() == recipes_at_start, "the recipes are as many as they were at the start");
    const spawns::HourPopulations::Stats totals = hp.stats();
    std::printf("    in all: %llu NPCs made, %llu taken out, %llu respawns refused, the longest tick %.2f ms\n", static_cast<unsigned long long>(totals.came), static_cast<unsigned long long>(totals.went),
                static_cast<unsigned long long>(totals.respawns_refused), totals.longest_tick_ms);
}

// ---- the world ------------------------------------------------------------------------------------------------------------------------------

static void test_world() {
    std::printf("PlayerWorld::start_day_night follows the world clock\n");
    std::string error;
    spawns::AreaConfig circle;   // the 1 km around the login spot: the Ruins of Aela's Killing Fields are in it
    aoc::protocol::ServerGuidAllocator guids(60, 0x6ee87ee4u);
    PlayerWorld world(&*g.db, "", bootstrap::GameStateMode::Tier2, 60, guids);
    spawns::SpawnContext ctx;
    ctx.hour = 7.0;
    ctx.open_camp_props = true;
    world.set_spawn_context(ctx);
    if (!world.load_blueprints(g.motion_path, error)) std::printf("    (no Blueprint table: %s)\n", error.c_str());
    const bool loaded = world.load_area(circle, error);
    CHECK(loaded, "the area loads");
    if (!loaded) {
        std::printf("    %s\n", error.c_str());
        return;
    }
    world.set_day_clock(world::WorldClock::starting_at(7.0));
    const size_t windowed = world.area_report()->windowed.size();
    CHECKF(windowed > 20, "the area around the login spot has points that follow the hour (%zu)", windowed);
    CHECK(world.day_night() == nullptr, "nothing follows the hour before start_day_night");
    spawns::HourPopulations::Config off;
    off.enabled = false;
    CHECK(world.start_day_night(off) == 0 && world.day_night() == nullptr, "a disabled config follows nothing");
    const size_t followed = world.start_day_night(spawns::HourPopulations::Config{});
    CHECKF(followed > 0 && followed <= windowed && world.day_night() != nullptr, "it follows the points that have a recipe (%zu of %zu)", followed, windowed);
    CHECK(world.start_day_night(spawns::HourPopulations::Config{}) == 0, "and once");
    double now = 1.0;
    world.tick_world(now);
    CHECK(world.day_night()->hour() == 7 && world.day_night()->settled(), "the first tick reads hour 7 from the world clock");

    const auto standing = [&]() {
        size_t n = 0;
        for (const spawns::WindowedPoint& w : world.area_report()->windowed) {
            const auto v = world.day_night()->view_of(w.ref);
            if (v && v->open && v->actor != 0 && world.registry().find(v->actor) != nullptr) ++n;
        }
        return n;
    };
    const size_t by_day = standing();
    // a game master's set-time: the clock reads hour 20 of the current game day, as GmTravel sets it
    const double day = std::floor(world.day_clock().game_time(now) / world::WorldClock::kGameDay);
    world.set_day_clock(world::WorldClock::reading(day * world::WorldClock::kGameDay + 20.0 * 3600.0, now));
    for (int i = 0; i < 400 && !(world.day_night()->hour() == 20 && world.day_night()->settled()); ++i) {
        now += 1.0 / 30.0;
        world.tick_world(now);
    }
    CHECK(world.day_night()->hour() == 20 && world.day_night()->settled(), "set-time to hour 20: the world's tick judges it and spreads the change");
    // every point shows what hour 20 says: its mob stands exactly when the point is judged to spawn one at hour 20 (a staying goblin may stand where its window is closed)
    spawns::SpawnContext at20 = world.spawn_context();
    at20.hour = 20.0;
    const spawns::SpawnFilter filter20(at20, &g.table);
    size_t wrong = 0, night_standing = 0;
    for (const spawns::WindowedPoint& w : world.area_report()->windowed) {
        const auto v = world.day_night()->view_of(w.ref);
        if (!v) continue;
        const bool stands = v->actor != 0 && world.registry().find(v->actor) != nullptr;
        const bool wanted = spawns::judge_point(*world.area_report()->data, g.templates, filter20, w.in).has_value();
        if (wanted != (v->open && stands) && !(v->lingers && stands)) ++wrong;
        night_standing += v->open && stands ? 1 : 0;
    }
    CHECKF(wrong == 0, "every point of the area shows what hour 20 says (%zu differ; %zu mobs stand, %zu stood by day)", wrong, night_standing, by_day);
    // set-time to hour 21 (day closes, night and twilight stay)
    world.set_day_clock(world::WorldClock::reading(day * world::WorldClock::kGameDay + 21.0 * 3600.0, now));
    for (int i = 0; i < 400 && !(world.day_night()->hour() == 21 && world.day_night()->settled()); ++i) {
        now += 1.0 / 30.0;
        world.tick_world(now);
    }
    spawns::SpawnContext at21 = world.spawn_context();
    at21.hour = 21.0;
    const spawns::SpawnFilter filter21(at21, &g.table);
    size_t wrong21 = 0;
    for (const spawns::WindowedPoint& w : world.area_report()->windowed) {
        const auto v = world.day_night()->view_of(w.ref);
        if (!v) continue;
        const bool stands = v->actor != 0 && world.registry().find(v->actor) != nullptr;
        const bool wanted = spawns::judge_point(*world.area_report()->data, g.templates, filter21, w.in).has_value();
        if (wanted != (v->open && stands) && !(v->lingers && stands)) ++wrong21;
    }
    CHECKF(world.day_night()->hour() == 21 && world.day_night()->settled() && wrong21 == 0, "set-time to hour 21 closes the day shift cleanly (%zu differ)", wrong21);
    // set-time back to hour 7
    world.set_day_clock(world::WorldClock::reading(day * world::WorldClock::kGameDay + 7.0 * 3600.0, now));
    for (int i = 0; i < 400 && !(world.day_night()->hour() == 7 && world.day_night()->settled()); ++i) {
        now += 1.0 / 30.0;
        world.tick_world(now);
    }
    CHECKF(world.day_night()->hour() == 7 && standing() == by_day, "set-time back to hour 7 gives the day back, the same number of mobs (%zu)", by_day);

    // the spawn filter off: nothing is judged by the hour
    aoc::protocol::ServerGuidAllocator guids2(60, 0x6ee87ee4u);
    PlayerWorld bare(&*g.db, "", bootstrap::GameStateMode::Tier2, 60, guids2);
    spawns::SpawnContext unfiltered;
    unfiltered.enabled = false;
    bare.set_spawn_context(unfiltered);
    if (bare.load_blueprints(g.motion_path, error) && bare.load_area(circle, error)) {
        CHECK(bare.area_report()->windowed.empty() && bare.start_day_night(spawns::HourPopulations::Config{}) == 0, "with the spawn filter off no point follows the hour");
    } else {
        CHECK(false, "the unfiltered area loads");
    }
}

int main() {
    if (!setup()) return 2;
    test_selection();
    test_manager();
    test_world();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
