// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/elections_node_buffs_tests.inc: the mayor's 24 hour node buffs as plain rules (world/node_rewards.h running_commission_mods; the quests lane, milestone "the mayor's 24 hour node buffs")
//  (included by elections_registered.inc)
//
//    the rule       a finished commission (all its hand-ins) gives every modification of its record's reward for the modification's length, from the end it saved; a modification that is still
//                   running when it is given again runs one length longer, never past the finish plus 72 hours (kBoonLimitMs); the order of the vector, the time of the call and a restart change nothing
//    nothing saved  the node's saved form (ended_ms, completed) holds all of it: the same modifications with the same ends after a round trip, after a new mayor, after the mayor leaves
//    kept           the node's cap of kept commissions never drops one that still gives a modification
//    the data       the real content.db: 269 enabled player commissions, 261 of 24 hours, 1 of 48 and 7 with none; its effects and its two gaps
// ============================================================================

namespace node_buffs_test {

using namespace aoc::worldd;

constexpr int64_t kH = 3600000;
constexpr int64_t kT = 1795000000000;   // a time of the test's own
constexpr int64_t kModA = 7771, kModB = 7772, kMod48 = 7773;
constexpr int64_t kRecA = 8801, kRecB = 8802, kRec48 = 8803, kRecNone = 8804, kRecDup = 8805, kRecEmpty = 8806, kRecUnknown = 8899;
constexpr int64_t kRewardA = 9901, kRewardB = 9902, kReward48 = 9903, kRewardDup = 9904, kRewardEmpty = 9905;

/// The tables of the test: record A's reward gives modifications A and B for 24 hours each, record B's gives A only (so two records give one modification), record 48's gives one for 48 hours,
/// the Dup record's reward lists A twice, the Empty record's lists nothing and the None record has no reward.
struct Rig {
    world::NodeRewards book;
    world::MayoralData data;
    Rig() {
        book.add_reward_for_test(kRewardA, {{kModA, 24 * kH}, {kModB, 24 * kH}});
        book.add_reward_for_test(kRewardB, {{kModA, 24 * kH}});
        book.add_reward_for_test(kReward48, {{kMod48, 48 * kH}});
        book.add_reward_for_test(kRewardDup, {{kModA, 24 * kH}, {kModA, 24 * kH}});
        book.add_reward_for_test(kRewardEmpty, {});
        const auto add = [&](int64_t guid, int64_t reward) {
            world::MayoralRecord r;
            r.guid = guid;
            r.name = "MCOM_ANV_Test_" + std::to_string(guid);
            r.region = "ANV";
            r.kind = "PlayerSponsored";
            r.completion_count = 100;
            r.reward_id = reward;
            data.records[guid] = r;
        };
        add(kRecA, kRewardA);
        add(kRecB, kRewardB);
        add(kRec48, kReward48);
        add(kRecNone, 0);
        add(kRecDup, kRewardDup);
        add(kRecEmpty, kRewardEmpty);
    }
};

/// A commission of `record` that ended at `ended_ms`, with all its hand-ins unless `completed` says it ran out.
world::MayoralCommission finished(uint32_t id, int64_t record, int64_t ended_ms, bool completed = true) {
    world::MayoralCommission c;
    c.guid = world::MayorGuid{id, 1, 2, 3};
    c.commission = record;
    c.expires_ms = ended_ms;
    c.bought_ms = ended_ms - 48 * kH;
    c.ended_ms = ended_ms;
    c.completed = completed;
    return c;
}

std::vector<world::RunningMod> running(const Rig& r, const std::vector<world::MayoralCommission>& commissions, int64_t now_ms) {
    world::NodeMayoral n;
    n.commissions = commissions;
    return world::running_commission_mods(n, r.data, r.book, now_ms);
}

/// The end of modification `mod` in `v` (0: it is not running).
int64_t end_of(const std::vector<world::RunningMod>& v, int64_t mod) {
    for (const world::RunningMod& m : v) {
        if (m.mod == mod) return m.end_ms;
    }
    return 0;
}

}  // namespace node_buffs_test

void test_node_buffs_a_finish_gives_each_modification_for_its_length() {
    std::printf("the node buffs: a finished commission gives each modification of its reward for its length, from its end\n");
    using namespace node_buffs_test;
    Rig r;
    const std::vector<world::MayoralCommission> one = {finished(1, kRecA, kT)};
    const std::vector<world::RunningMod> at_end = running(r, one, kT);
    CHECK(at_end.size() == 2 && end_of(at_end, kModA) == kT + 24 * kH && end_of(at_end, kModB) == kT + 24 * kH, "one finish: both modifications of its reward run, 24 hours from its end");
    CHECK(running(r, one, kT + 24 * kH - 1).size() == 2 && running(r, one, kT + 24 * kH).empty(), "... they are running until the last millisecond, and not at their end");
    const std::vector<world::RunningMod> other = running(r, {finished(2, kRec48, kT)}, kT + kH);
    CHECK(other.size() == 1 && end_of(other, kMod48) == kT + 48 * kH, "a reward of 48 hours gives its modification 48 hours");
    CHECK(running(r, {}, kT).empty() && running(r, {finished(3, kRecNone, kT)}, kT).empty() && running(r, {finished(4, kRecEmpty, kT)}, kT).empty() &&
              running(r, {finished(5, kRecUnknown, kT)}, kT).empty(),
          "no commission, a record with no reward, a reward that lists nothing, and a record the data lost: nothing runs");
    const std::vector<world::RunningMod> twice = running(r, {finished(6, kRecDup, kT)}, kT);
    CHECK(twice.size() == 1 && end_of(twice, kModA) == kT + 24 * kH, "a reward that lists one modification twice gives it once: 24 hours, not 48");
}

void test_node_buffs_a_commission_that_did_not_finish_gives_nothing() {
    std::printf("the node buffs: a commission that ran out of time, or that still runs, gives nothing; one that finished at its expiry gives from there\n");
    using namespace node_buffs_test;
    Rig r;
    CHECK(running(r, {finished(1, kRecA, kT, /*completed=*/false)}, kT).empty(), "a commission that ended at its expiry without all its hand-ins gives no buff");
    world::MayoralCommission live = finished(2, kRecA, 0, false);   // (still running: ended_ms 0)
    live.expires_ms = kT + 40 * kH;
    CHECK(running(r, {live}, kT).empty(), "a commission that is still running gives nothing");
    world::MayoralCommission late = finished(3, kRecA, kT, true);   // (all its hand-ins were done and the server was down past the expiry: the sweep ended it AT its expiry)
    CHECK(end_of(running(r, {late}, kT + 10 * kH), kModA) == kT + 24 * kH && running(r, {late}, kT + 30 * kH).empty(), "one that has all its hand-ins and ended at its expiry gives from the expiry, as its saved end says");
}

void test_node_buffs_a_finish_while_it_runs_adds_up_to_the_limit() {
    std::printf("the node buffs: a modification given again while it runs gets one length more, never past 72 hours from that finish\n");
    using namespace node_buffs_test;
    Rig r;
    std::vector<world::MayoralCommission> all = {finished(1, kRecB, kT), finished(2, kRecB, kT + 10 * kH), finished(3, kRecB, kT + 11 * kH), finished(4, kRecB, kT + 12 * kH),
                                                 finished(5, kRecB, kT + 90 * kH)};
    const auto left_at = [&](size_t finished_so_far, int64_t hours) {
        const std::vector<world::MayoralCommission> so_far(all.begin(), all.begin() + static_cast<std::ptrdiff_t>(finished_so_far));
        return end_of(running(r, so_far, kT + hours * kH), kModA) - (kT + hours * kH);
    };
    CHECK(left_at(1, 0) == 24 * kH, "the first finish: 24 hours");
    CHECK(left_at(2, 10) == 38 * kH, "finished again 10 hours on (14 hours were left): 38 hours left");
    CHECK(left_at(3, 11) == 61 * kH, "a third at 11 hours: 61 hours left");
    CHECK(left_at(4, 12) == 72 * kH && world::mayoral::kBoonLimitMs == 72 * kH, "a fourth at 12 hours would be 85: the limit is 72 hours from that finish");
    CHECK(left_at(5, 90) == 24 * kH, "again after it ended (at 84 hours): 24 hours, nothing carried over");
    // the 48 hour modification: the limit is the larger of 72 hours and its own length
    const std::vector<world::MayoralCommission> long_ones = {finished(10, kRec48, kT), finished(11, kRec48, kT + 10 * kH), finished(12, kRec48, kT + 20 * kH)};
    CHECK(end_of(running(r, {long_ones[0], long_ones[1]}, kT + 10 * kH), kMod48) == kT + 82 * kH && end_of(running(r, long_ones, kT + 20 * kH), kMod48) == kT + 92 * kH,
          "a 48 hour modification given again at 10 hours ends at 82 (not 96), and at 20 hours more at 92");
}

void test_node_buffs_two_records_that_give_one_modification_are_one_modification() {
    std::printf("the node buffs: two commissions, of one record or of two, that give the same modification run one modification\n");
    using namespace node_buffs_test;
    Rig r;
    const std::vector<world::RunningMod> v = running(r, {finished(1, kRecA, kT), finished(2, kRecB, kT + 3 * kH)}, kT + 3 * kH);
    CHECK(v.size() == 2 && end_of(v, kModA) == kT + 48 * kH && end_of(v, kModB) == kT + 24 * kH, "A and B both give modification A: it runs once, 24 hours longer; modification B only the first gave");
    const std::vector<world::RunningMod> same = running(r, {finished(3, kRecA, kT), finished(4, kRecA, kT + 3 * kH)}, kT + 3 * kH);
    CHECK(same.size() == 2 && end_of(same, kModA) == kT + 48 * kH && end_of(same, kModB) == kT + 48 * kH, "two commissions of one record: both its modifications are 24 hours longer");
}

void test_node_buffs_the_order_and_the_time_of_the_call_change_no_end() {
    std::printf("the node buffs: the order of the commissions in the vector, and the time of the call, change no end\n");
    using namespace node_buffs_test;
    Rig r;
    std::vector<world::MayoralCommission> all = {finished(1, kRecA, kT), finished(2, kRecA, kT + 5 * kH), finished(3, kRecB, kT + 10 * kH), finished(4, kRecB, kT + 11 * kH),
                                                 finished(5, kRecB, kT + 12 * kH)};
    const std::vector<world::RunningMod> want = running(r, all, kT + 12 * kH);
    CHECK(want.size() == 2 && end_of(want, kModA) == kT + 84 * kH && end_of(want, kModB) == kT + 48 * kH, "(the finishes at 0, 5, 10, 11 and 12 hours: modification A ends at 84 hours, B at 48)");
    std::vector<size_t> order = {0, 1, 2, 3, 4};
    size_t tried = 0, same = 0;
    do {
        std::vector<world::MayoralCommission> shuffled;
        for (const size_t i : order) shuffled.push_back(all[i]);
        ++tried;
        if (running(r, shuffled, kT + 12 * kH) == want) ++same;
    } while (std::next_permutation(order.begin(), order.end()));
    CHECK(tried == 120 && same == 120, "all 120 orders of the vector give the same running modifications with the same ends");
    // a later call only drops the modifications that ended: nothing that runs has another end
    const std::vector<world::RunningMod> later = running(r, all, kT + 60 * kH);
    CHECK(later.size() == 1 && end_of(later, kModA) == kT + 84 * kH && running(r, all, kT + 84 * kH).empty(), "later calls drop what ended (B at 48 hours, A at 84) and keep every other end");
    // the same finish in the same moment (a tie) is ordered by guid, never by position
    std::vector<world::MayoralCommission> tie = {finished(8, kRecB, kT), finished(7, kRecB, kT)};
    const std::vector<world::RunningMod> a = running(r, tie, kT);
    std::swap(tie[0], tie[1]);
    CHECK(a == running(r, tie, kT) && end_of(a, kModA) == kT + 48 * kH, "two finishes at one millisecond give the same result in either order");
}

void test_node_buffs_a_clock_that_moves_back_or_a_bad_end_does_no_harm() {
    std::printf("the node buffs: a machine clock that moves back, and an end near the limit of the numbers, give no buff longer than 72 hours from the finish and no crash\n");
    using namespace node_buffs_test;
    Rig r;
    const std::vector<world::MayoralCommission> v = {finished(1, kRecA, kT), finished(2, kRecA, kT + kH), finished(3, kRecA, kT + 2 * kH), finished(4, kRecA, kT + 3 * kH)};
    const std::vector<world::RunningMod> back = running(r, v, kT - 5 * kH);   // (now is before the finishes)
    CHECK(back.size() == 2 && end_of(back, kModA) == kT + 75 * kH && end_of(back, kModB) == kT + 75 * kH, "a call earlier than the finishes: the same ends, none past the last finish (3 hours) plus 72 hours");
    const std::vector<world::RunningMod> huge = running(r, {finished(5, kRecA, INT64_MAX - 5), finished(6, kRecA, INT64_MAX - 4)}, kT);
    CHECK(huge.size() == 2 && end_of(huge, kModA) == INT64_MAX, "an end near the largest int64 saturates: no overflow");
}

void test_node_buffs_the_cap_of_kept_commissions_never_drops_a_buff() {
    std::printf("the node buffs: more than 400 ended commissions, or one older than 30 days: the ones that still give a buff are never the ones that go\n");
    using namespace node_buffs_test;
    namespace my = world::mayoral;
    Rig r;
    const int64_t now = kT + 400 * kH;
    {
        world::NodeMayoral n;
        for (uint32_t i = 0; i < 410; ++i) n.commissions.push_back(finished(1000 + i, kRecA, now - 100 * kH - static_cast<int64_t>(i) * 1000));   // (older than 72 hours: they give nothing now)
        for (uint32_t i = 0; i < 40; ++i) n.commissions.push_back(finished(2000 + i, kRecA, now - 10 * kH - static_cast<int64_t>(i) * 1000));      // (10 hours old: they give their buffs still)
        size_t forgotten = 0;
        my::sweep(n, r.data, now, &forgotten);
        bool fresh_kept = true;
        for (uint32_t i = 0; i < 40; ++i) fresh_kept = fresh_kept && my::find(n, world::MayorGuid{2000 + i, 1, 2, 3}) != nullptr;
        CHECK(n.commissions.size() == my::kMaxKept && forgotten == 50 && fresh_kept, "450 ended commissions: 50 go (the oldest), and all 40 that finished 10 hours ago stay");
        CHECK(end_of(world::running_commission_mods(n, r.data, r.book, now), kModA) > now, "... and the modification they give still runs after the sweep");
    }
    {
        world::NodeMayoral n;
        for (uint32_t i = 0; i < 405; ++i) n.commissions.push_back(finished(3000 + i, kRecA, now - 2 * kH - static_cast<int64_t>(i) * 1000));   // (all within 72 hours)
        size_t forgotten = 0;
        my::sweep(n, r.data, now, &forgotten);
        CHECK(forgotten == 0 && n.commissions.size() == 405, "405 commissions that all still give a buff: none is forgotten, whatever the cap");
    }
    {
        world::NodeMayoral n;
        n.commissions.push_back(finished(4000, kRecA, now - 31 * 24 * kH));
        n.commissions.push_back(finished(4001, kRecA, now - 29 * 24 * kH));
        size_t forgotten = 0;
        my::sweep(n, r.data, now, &forgotten);
        CHECK(forgotten == 1 && my::find(n, world::MayorGuid{4000, 1, 2, 3}) == nullptr && my::find(n, world::MayorGuid{4001, 1, 2, 3}) != nullptr && running(r, n.commissions, now).empty(),
              "one that ended 31 days ago is forgotten (72 hours is far below 30 days: it gave nothing for 28 days)");
    }
}

void test_node_buffs_the_saved_node_gives_the_same_buffs() {
    std::printf("the node buffs: the node's saved form holds all of it: the same modifications with the same ends after the round trip, a new mayor and the mayor leaving\n");
    using namespace node_buffs_test;
    Rig r;
    world::Elections el{world::ElectionRules{}};
    world::NodeElection base = nst::rich_node(el, nst::kNodeA);
    std::vector<world::MayoralCommission> commissions = {finished(1, kRecA, kT), finished(2, kRecB, kT + 10 * kH), finished(3, kRecA, kT + 11 * kH, /*completed=*/false), finished(4, kRec48, kT + 12 * kH)};
    commissions[0].done = {"0000000000000000000000000000000a", "0000000000000000000000000000000b"};
    base.mayoral.commissions = commissions;
    const int64_t now = kT + 13 * kH;
    const std::vector<world::RunningMod> before = world::running_commission_mods(base.mayoral, r.data, r.book, now);
    CHECK(before.size() == 3 && end_of(before, kModA) == kT + 48 * kH && end_of(before, kModB) == kT + 24 * kH && end_of(before, kMod48) == kT + 60 * kH,
          "(the node runs A until 48 hours, B until 24 and the 48 hour one until 60)");
    svc::NodeState s = world::to_node_state(nst::kNodeA, base, 3);
    CHECK(world::sanitize(s) == 0, "the saved form needs no repair");
    const world::NodeElection back = world::from_node_state(s);
    CHECK(back.mayoral == base.mayoral && world::running_commission_mods(back.mayoral, r.data, r.book, now) == before, "after the save and the load: the same commissions, the same modifications with the same ends");
    // a restart while the buffs run, and the node saved again as a part
    world::NodeElection reloaded = world::from_node_state(world::to_node_state(nst::kNodeA, back, 4));
    CHECK(world::running_commission_mods(reloaded.mayoral, r.data, r.book, now + 5 * kH) == running(r, commissions, now + 5 * kH), "a second round trip, later: still the same");

    // a new mayor, and the mayor gone: the commissions, so the buffs, are untouched
    world::Elections stage{world::ElectionRules{}};
    stage.set_citizen(nst::kNodeA, who(41, kAnn, "Ann", 1000));
    stage.set_citizen(nst::kNodeA, who(47, kBob, "Bob", 2000));
    stage.change_node(nst::kNodeA, [&](world::NodeElection& e) {
        e.mayoral.commissions = commissions;
        return true;
    });
    const auto buffs = [&] { return world::running_commission_mods(stage.node(nst::kNodeA)->mayoral, r.data, r.book, now); };
    const std::vector<world::RunningMod> held = buffs();
    stage.set_mayor(nst::kNodeA, who(41, kAnn, "Ann"), now);
    CHECK(stage.mayor_node(41) == nst::kNodeA && buffs() == held, "Ann becomes mayor: the same running modifications");
    stage.set_mayor(nst::kNodeA, who(47, kBob, "Bob"), now + 1000);
    CHECK(stage.mayor_node(47) == nst::kNodeA && stage.mayor_node(41) == 0 && buffs() == held, "a new mayor: the same running modifications");
    stage.set_mayor(nst::kNodeA, who(0, "", ""), now + 2000);
    stage.remove_citizen(47);
    CHECK(stage.mayor_node(47) == 0 && buffs() == held && !held.empty(), "no mayor, and the old mayor no citizen: the same running modifications");
}

void test_node_buffs_the_real_tables() {
    std::printf("the node buffs: on the real content.db the 269 enabled player commissions give 261 buffs of 24 hours, 1 of 48 and 7 none; the effects and the two gaps\n");
    using namespace node_buffs_test;
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : "dist/content/content.db";
    if (!std::filesystem::exists(path)) {
        std::printf("  [skip] SKIP: no %s\n", path.c_str());
        return;
    }
    std::string why;
    const auto data = world::MayoralData::load(path, why);
    const auto book = world::NodeRewards::load(path, why);
    CHECK(data.has_value() && book.has_value(), "the mayoral commissions and the node rewards of the real content.db load");
    if (!data || !book) return;
    size_t enabled = 0, day = 0, two_days = 0, none = 0;
    std::set<int64_t> mods, effects;
    for (const auto& [guid, rec] : data->records) {
        if (rec.kind != "PlayerSponsored" || rec.disabled) continue;
        ++enabled;
        const std::vector<world::RewardMod>* list = book->mods_of(rec.reward_id);
        if (!list || list->empty()) {
            ++none;
            continue;
        }
        bool all_day = true, all_two = true;
        for (const world::RewardMod& m : *list) {
            all_day = all_day && m.duration_ms == 24 * 3600000;
            all_two = all_two && m.duration_ms == 48 * 3600000;
            mods.insert(m.mod);
            for (const world::NodeBoon& b : book->boons_of(m.mod)) effects.insert(b.effect);
        }
        day += all_day ? 1 : 0;
        two_days += all_two ? 1 : 0;
    }
    CHECK(enabled == 269 && day == 261 && two_days == 1 && none == 7, "269 enabled player commissions: 261 give 24 hour modifications, 1 gives 48 hours, 7 give none (the war ones and one with no reward)");
    CHECK(mods.size() == 65, "... they give 65 different modifications");
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READONLY, nullptr) != SQLITE_OK) {
        std::printf("  [FAIL] the content.db does not open\n");
        ++g_fail;
        return;
    }
    size_t in_tables = 0;
    std::vector<int64_t> missing;
    for (const int64_t e : effects) {
        sqlite3_stmt* st = nullptr;
        int64_t n = 0;
        if (sqlite3_prepare_v2(db, ("SELECT count(*) FROM ab_effect WHERE guid = " + std::to_string(e)).c_str(), -1, &st, nullptr) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW) n = sqlite3_column_int64(st, 0);
        sqlite3_finalize(st);
        if (n == 1) ++in_tables;
        else missing.push_back(e);
    }
    sqlite3_close(db);
    constexpr int64_t kCaravanEffect = 6064633697631993871ll, kCaravanMod = 6064633855548522597ll, kNoEffectMod = 6064633855564972136ll;
    CHECK(effects.size() == 36 && in_tables == 35 && missing == std::vector<int64_t>{kCaravanEffect}, "36 different effects (none is 0), 35 in the ability tables; the one that is not is the Caravan Speed boon");
    CHECK(mods.count(kNoEffectMod) == 1 && book->boons_of(kNoEffectMod).empty(), "the modification that names effect 0 gives no boon (it is read as nothing, with no log)");
    const std::vector<world::NodeBoon>& caravan = book->boons_of(kCaravanMod);
    CHECK(caravan.size() == 1 && caravan[0].effect == kCaravanEffect && !caravan[0].on_character && !world::boon_reaches(caravan[0], true, 4, true), "the Caravan Speed boon reaches no character (no caravans)");
    // the 24 and 48 hour lengths run through the rule on the real tables: a commission of each kind finished now
    const world::MayoralRecord* day_rec = nullptr;
    const world::MayoralRecord* two_rec = nullptr;
    for (const auto& [guid, rec] : data->records) {
        if (rec.kind != "PlayerSponsored" || rec.disabled) continue;
        const std::vector<world::RewardMod>* list = book->mods_of(rec.reward_id);
        if (!list || list->empty()) continue;
        if ((*list)[0].duration_ms == 24 * 3600000 && !day_rec) day_rec = &rec;
        if ((*list)[0].duration_ms == 48 * 3600000 && !two_rec) two_rec = &rec;
    }
    CHECK(day_rec && two_rec, "(a record of each length was found)");
    if (!day_rec || !two_rec) return;
    world::NodeMayoral n;
    world::MayoralCommission c1, c2;
    c1.guid = world::MayorGuid{1, 1, 1, 1};
    c1.commission = day_rec->guid;
    c1.ended_ms = kT;
    c1.completed = true;
    c2.guid = world::MayorGuid{2, 2, 2, 2};
    c2.commission = two_rec->guid;
    c2.ended_ms = kT;
    c2.completed = true;
    n.commissions = {c1};
    const std::vector<world::RunningMod> day_mods = world::running_commission_mods(n, *data, *book, kT);
    n.commissions = {c2};
    const std::vector<world::RunningMod> two_mods = world::running_commission_mods(n, *data, *book, kT);
    bool day_ok = !day_mods.empty(), two_ok = !two_mods.empty();
    for (const world::RunningMod& m : day_mods) day_ok = day_ok && m.end_ms == kT + 24 * 3600000;
    for (const world::RunningMod& m : two_mods) two_ok = two_ok && m.end_ms == kT + 48 * 3600000;
    CHECK(day_ok && two_ok, "a commission of the real tables that finishes now runs its modifications 24 hours, and the 48 hour one 48 hours");
}

// ============================================================================================================================
//  the goods of a finished commission (world::give_commission_goods, shared with the buildings' hourly income: world::give_commodities)
// ============================================================================================================================

namespace node_goods_test {

using namespace aoc::worldd;

// the commodities of the real tables the seven commissions give, and the items they make (world/node_inventory_table.h)
constexpr int64_t kMaterialsT1 = 6064629297287200784ll, kMaterialsT2 = 6064629297286348815ll, kWeaponsT1 = 6064629297281630217ll, kArmorT1 = 6064632020907458576ll, kAlchemyT2 = 6064629297284186124ll;
constexpr int64_t kItemMaterialsT1 = 6064629286803144958ll, kItemMaterialsT2 = 6064629286809239822ll, kItemWeaponsT1 = 6064629286807732490ll, kItemArmorT1 = 6064632020002537473ll,
                  kItemAlchemyT2 = 6064629286817235235ll;
constexpr int64_t kNoItemCommodity = 5555;   // a commodity the tables know no item of
constexpr int64_t kSetA = 7781, kSetB = 7782, kGear = 7783, kOdd = 7784;
constexpr int64_t kRewardTwoSets = 9981, kRewardTwice = 9982, kRewardGear = 9983, kRewardOdd = 9984, kRewardNowhere = 9985;

/// The test's own tables: two sets of 80 Materials T1 and 20 Materials T2 (a commission that gives two modifications), one of Weapons T1, and one of odd gifts.
world::NodeRewards book() {
    world::NodeRewards b;
    for (const int64_t set : {kSetA, kSetB}) {
        b.add_commodity_for_test(set, {kMaterialsT1, 80});
        b.add_commodity_for_test(set, {kMaterialsT2, 20});
    }
    b.add_commodity_for_test(kGear, {kWeaponsT1, 75});
    b.add_commodity_for_test(kOdd, {kNoItemCommodity, 7});   // (no item)
    b.add_commodity_for_test(kOdd, {kMaterialsT1, 3});
    b.add_commodity_for_test(kOdd, {kMaterialsT2, 0});       // (no quantity)
    b.add_reward_for_test(kRewardTwoSets, {{kSetA, 24 * 3600000ll}, {kSetB, 24 * 3600000ll}});
    b.add_reward_for_test(kRewardTwice, {{kSetA, 24 * 3600000ll}, {kSetA, 24 * 3600000ll}});
    b.add_reward_for_test(kRewardGear, {{kGear, 24 * 3600000ll}});
    b.add_reward_for_test(kRewardOdd, {{kOdd, 24 * 3600000ll}});
    return b;
}

int64_t of(const std::vector<world::GoodsGiven>& v, int64_t item) {
    int64_t n = 0;
    for (const world::GoodsGiven& g : v) n += g.item == item ? g.arrived : 0;
    return n;
}

}  // namespace node_goods_test

static void test_node_goods_a_finish_gives_each_set_once() {
    std::printf("the node goods: a commission's finish puts the goods of each modification of its reward in the stores once; the same modification listed twice counts once; a reward the tables do not list gives nothing\n");
    using namespace node_goods_test;
    const world::NodeRewards b = book();
    std::map<int64_t, int32_t> stored{{999, 12}};
    const std::vector<world::GoodsGiven> two = world::give_commission_goods(b, kRewardTwoSets, stored);
    CHECK(two.size() == 4 && of(two, kItemMaterialsT1) == 160 && of(two, kItemMaterialsT2) == 40, "a reward of two sets of 80 + 20 gives both: 160 Materials T1 and 40 Materials T2, four gifts");
    CHECK(stored.size() == 3 && stored[kItemMaterialsT1] == 160 && stored[kItemMaterialsT2] == 40 && stored[999] == 12, "... in the stores, beside what they held");
    std::map<int64_t, int32_t> once;
    world::give_commission_goods(b, kRewardTwice, once);
    CHECK(once.size() == 2 && once[kItemMaterialsT1] == 80 && once[kItemMaterialsT2] == 20, "a reward that lists one modification twice gives it once");
    std::map<int64_t, int32_t> none{{999, 12}};
    const std::vector<world::GoodsGiven> nothing = world::give_commission_goods(b, kRewardNowhere, none);
    CHECK(nothing.empty() && none.size() == 1 && none[999] == 12, "a reward the tables do not list gives nothing and touches nothing");
    CHECK(world::give_commission_goods(b, 0, none).empty() && none.size() == 1, "a record with no reward (0) gives nothing");
    std::map<int64_t, int32_t> gear;
    world::give_commission_goods(b, kRewardGear, gear);
    CHECK(gear.size() == 1 && gear[kItemWeaponsT1] == 75, "a reward of Weapons T1: 75 of its item");
}

static void test_node_goods_a_commodity_with_no_item_is_skipped_and_the_cap_holds() {
    std::printf("the node goods: a commodity that makes no item or has no quantity is skipped (and named once); a store holds at most INT32_MAX; the hourly income is the same code\n");
    using namespace node_goods_test;
    const world::NodeRewards b = book();
    std::map<int64_t, int32_t> stored;
    std::vector<int64_t> unknown;
    const std::vector<world::GoodsGiven> odd = world::give_commission_goods(b, kRewardOdd, stored, &unknown);
    CHECK(odd.size() == 1 && of(odd, kItemMaterialsT1) == 3 && stored.size() == 1 && stored[kItemMaterialsT1] == 3, "odd gifts: only the one with an item and a quantity arrives (3 Materials T1)");
    CHECK(unknown == std::vector<int64_t>{kNoItemCommodity}, "... and the commodity that makes no item is named (the one with no quantity is not: it has an item)");
    // the cap
    std::map<int64_t, int32_t> full{{kItemMaterialsT1, INT32_MAX - 10}, {kItemMaterialsT2, INT32_MAX}};
    const std::vector<world::GoodsGiven> capped = world::give_commission_goods(b, kRewardTwoSets, full);
    CHECK(full[kItemMaterialsT1] == INT32_MAX && full[kItemMaterialsT2] == INT32_MAX && of(capped, kItemMaterialsT1) == 10 && of(capped, kItemMaterialsT2) == 0,
          "a store near INT32_MAX takes what fits (10 of the 160), one that is full takes none, and nothing wraps");
    // the hourly income: the same code, times the hours due
    std::map<int64_t, int32_t> hours;
    const std::vector<world::GoodsGiven> three = world::give_commodities(b, kSetA, 3, hours);
    CHECK(hours[kItemMaterialsT1] == 240 && hours[kItemMaterialsT2] == 60 && three.size() == 2 && three[0].units == 240 && three[1].units == 60, "three hours of a set: 240 and 60");
    std::map<int64_t, int32_t> untouched{{999, 1}};
    CHECK(world::give_commodities(b, kSetA, 0, untouched).empty() && world::give_commodities(b, kSetA, -2, untouched).empty() && untouched.size() == 1 && untouched[999] == 1,
          "no hours (or a negative count) gives nothing");
    CHECK(world::give_commodities(b, 424242, 5, untouched).empty() && untouched.size() == 1, "a modification the tables do not list gives nothing");
    std::map<int64_t, int32_t> nearly{{kItemMaterialsT1, INT32_MAX - 100}};
    const std::vector<world::GoodsGiven> clipped = world::give_commodities(b, kSetA, 10, nearly);
    CHECK(nearly[kItemMaterialsT1] == INT32_MAX && clipped[0].units == 800 && clipped[0].arrived == 100, "the hourly income counts what the gift asked (800), the store what it took (100)");
}

static void test_node_goods_the_real_tables() {
    std::printf("the node goods: on the real content.db seven enabled commissions give goods; Collect Lumber Small pays both its sets\n");
    using namespace node_goods_test;
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : "dist/content/content.db";
    if (!std::filesystem::exists(path)) {
        std::printf("  [skip] SKIP: no %s\n", path.c_str());
        return;
    }
    std::string why;
    const auto data = world::MayoralData::load(path, why);
    const auto rewards = world::NodeRewards::load(path, why);
    CHECK(data.has_value() && rewards.has_value(), "the mayoral commissions and the node rewards of the real content.db load");
    if (!data || !rewards) return;
    struct Want {
        const char* name;
        std::map<int64_t, int32_t> items;
        size_t gifts;
    };
    const std::map<int64_t, int32_t> one_set{{kItemMaterialsT1, 80}, {kItemMaterialsT2, 20}};
    const std::map<int64_t, int32_t> two_sets{{kItemMaterialsT1, 160}, {kItemMaterialsT2, 40}};
    const std::vector<Want> wants = {
        {"MCOM_RVR_ANY_Collect_Lumber_Small", two_sets, 4},
        {"MCOM_SAN_ANY_Collect_Lumber_Small", two_sets, 4},
        {"MCOM_RVR_Kill_Goblins_Gravehide_Medium", {{kItemWeaponsT1, 75}, {kItemArmorT1, 35}, {kItemAlchemyT2, 20}}, 3},
        {"MCOM_RVR_Miraleth_GoTo_Scout", one_set, 2},
        {"MCOM_RVR_Scout_Goto_Each", one_set, 2},
        {"MCOM_RVR_Winstead_GoTo_Scout", one_set, 2},
        {"MCOM_RVR_Winstead_Kill_Bandits", one_set, 2},
    };
    std::set<std::string> giving;
    std::vector<int64_t> unknown;
    size_t matched = 0;
    for (const auto& [guid, rec] : data->records) {
        if (rec.kind != "PlayerSponsored" || rec.disabled) continue;
        std::map<int64_t, int32_t> stored;
        const std::vector<world::GoodsGiven> given = world::give_commission_goods(*rewards, rec.reward_id, stored, &unknown);
        if (given.empty()) continue;
        giving.insert(rec.name);
        for (const Want& w : wants) {
            if (rec.name != w.name) continue;
            if (stored == w.items && given.size() == w.gifts) ++matched;
            else std::printf("    (%s gave %zu gift(s), %zu item(s))\n", rec.name.c_str(), given.size(), stored.size());
        }
    }
    CHECK(giving.size() == 7, "exactly seven enabled player commissions give goods");
    CHECK(matched == 7, "each gives what the data says: Collect Lumber Small (RVR and SAN) 160 + 40 from its two sets, Gravehide Medium 75 + 35 + 20, the four of the node effect 80 + 20");
    CHECK(unknown.empty(), "every commodity of them makes an item (nothing is skipped)");
}

AOC_REGISTER_TEST(test_node_goods_a_finish_gives_each_set_once);
AOC_REGISTER_TEST(test_node_goods_a_commodity_with_no_item_is_skipped_and_the_cap_holds);
AOC_REGISTER_TEST(test_node_goods_the_real_tables);

AOC_REGISTER_TEST(test_node_buffs_a_finish_gives_each_modification_for_its_length);
AOC_REGISTER_TEST(test_node_buffs_a_commission_that_did_not_finish_gives_nothing);
AOC_REGISTER_TEST(test_node_buffs_a_finish_while_it_runs_adds_up_to_the_limit);
AOC_REGISTER_TEST(test_node_buffs_two_records_that_give_one_modification_are_one_modification);
AOC_REGISTER_TEST(test_node_buffs_the_order_and_the_time_of_the_call_change_no_end);
AOC_REGISTER_TEST(test_node_buffs_a_clock_that_moves_back_or_a_bad_end_does_no_harm);
AOC_REGISTER_TEST(test_node_buffs_the_cap_of_kept_commissions_never_drops_a_buff);
AOC_REGISTER_TEST(test_node_buffs_the_saved_node_gives_the_same_buffs);
AOC_REGISTER_TEST(test_node_buffs_the_real_tables);
