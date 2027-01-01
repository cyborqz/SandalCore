// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/items_session_destiny_tasks_tests.inc: the tasks that count what the character buys, learns, crafts and spends (quests milestone, the Destiny tasks)
//  (registered with AOC_REGISTER_TEST in items_session_registered.inc: test_worldd_items_session.cpp runs them through aoc_tests::run)
//
//  Through the real content.db of the Tailoring session tests (the Textile Mill vendor, the Back's recipe item, the Tailoring station) and the Bard's skill tree, the quests of one
//  objective each, of the kinds the Destiny tasks use:
//
//    a purchase     the cart bought at the town shop counts for the Purchase task; a cart the shop refuses counts nothing
//    a recipe item  the recipe item used counts for the ConsumableRecipe task
//    a craft        the Back made counts for the Craft task of its kind, its item and its rarity (Common) and not for the one that wants Rare
//    skill ranks    a rank bought in the Bard's tree counts for the Adventuring task, a refund counts nothing
// ============================================================================
#include "crafting/rewards.h"
#include "destiny_task_rig.h"

namespace dtasks {

constexpr int64_t kBase = 6064639500000000000ll;
constexpr int64_t kBought = kBase + 10, kRecipe = kBase + 20, kCraftedCommon = kBase + 30, kCraftedRare = kBase + 40, kRanks = kBase + 50;

inline std::vector<content::QuestRow> quests() {
    std::vector<content::QuestRow> out;
    {   // two of the Light reagents bought (a unit each)
        content::QuestRow q = destiny_task_rig::task(kBought, "Task_Bought", "Collect", 2);
        q.objectives[0].collect_type = "Purchase";
        q.objectives[0].items = {tls::kLightBack, tls::kLightChest};
        out.push_back(std::move(q));
    }
    {   // a recipe item used
        content::QuestRow q = destiny_task_rig::task(kRecipe, "Task_Recipe", "EventNotification", 1);
        q.objectives[0].notify = "ConsumableRecipe";
        out.push_back(std::move(q));
    }
    {   // the Back made, Common
        content::QuestRow q = destiny_task_rig::task(kCraftedCommon, "Task_Crafted_Common", "Collect", 1);
        q.objectives[0].collect_type = "Craft";
        q.objectives[0].items = {tls::kBackItem};
        q.objectives[0].rarities = {"Common"};
        out.push_back(std::move(q));
    }
    {   // the Back made, Rare or better: the Back at quality 1 is Common
        content::QuestRow q = destiny_task_rig::task(kCraftedRare, "Task_Crafted_Rare", "Collect", 1);
        q.objectives[0].collect_type = "Craft";
        q.objectives[0].items = {tls::kBackItem};
        q.objectives[0].rarities = {"Rare", "Heroic", "Epic", "Legendary", "Artifact"};
        out.push_back(std::move(q));
    }
    return out;
}

/// The quest `guid` is finished (done and still in the log, or finished and out of it).
inline bool finished(const PlayerSession& s, int64_t guid) {
    const auto* q = s.quest_log().find(guid);
    return (q && q->status == aoc::worldd::quest::Status::Completed) || s.quest_log().completions(guid) > 0;
}

}  // namespace dtasks

static void test_tasks_tailoring_purchase_recipe_craft() {
    std::printf("destiny tasks: the Textile Mill's cart, the Back's recipe item and the Back made count for their tasks, through the real session\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the Tailoring session tests are skipped\n");
        return;
    }
    destiny_task_rig::Rig rig;
    svc::Character who = tls_character(2, {}, {tls_stack(0, tls::kThreadSnowdrop, 2), tls_stack(1, tls::kSkinGrem, 1)}, "cyb", 100000, 25);
    who.quest_log = svc::SavedQuestLog{};
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) { rig.attach(w, dtasks::quests()); });
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    const TlsVendor textile = tls_add_vendor(h, tls::kTextileMillAsset, "Textile Mill Vendor", 400, 0);
    CHECK(textile.id != 0, "the Textile Mill vendor stands 4 m from the player");
    if (textile.id == 0) return;
    ws_phase_in(h);
    for (const char* name : {"Task_Bought", "Task_Recipe", "Task_Crafted_Common", "Task_Crafted_Rare"}) rig.api.give(kCyb, name);
    rig.commands_arrive();
    ws_run(h, 600);
    CHECK(h.s->quest_log().instances().size() == 4 && !dtasks::finished(*h.s, dtasks::kBought), "(the four tasks are in the log, none done)");

    // a cart the shop refuses (an item the Textile Mill does not sell: the Hideworks' oil) counts nothing
    h.request(ws_interact(textile.component), h.pawn_ch);
    CHECK(h.s->vendor_opens() == 1 && h.s->vendor_def() == tls::kTextileMill, "(the Textile Mill's window is open)");
    const size_t refused_before = h.s->vendor_refused();
    h.request(tls_purchase(tls_cart(tls::kTextileMill, {{tls::kFleshloosenOil, 1}})), h.pc_ch);
    ws_run(h, 300);
    CHECK(h.s->vendor_refused() > refused_before && !dtasks::finished(*h.s, dtasks::kBought) && h.s->quest_log().find(dtasks::kBought)->objectives[0].count == 0,
          "a cart the shop refuses counts nothing for the Purchase task");

    // the cart: the recipe item and two Light reagents (a unit of each reagent counts; the recipe item is no item of the task)
    h.request(tls_purchase(tls_cart(tls::kTextileMill, {{tls::kBackTeaching, 1}, {tls::kLightBack, 1}, {tls::kLightChest, 1}})), h.pc_ch);
    ws_run(h, 600);
    CHECK(h.s->vendor_purchases() == 1, "the cart is applied");
    CHECK(dtasks::finished(*h.s, dtasks::kBought), "the two reagents bought finished the Purchase task");
    CHECK(!dtasks::finished(*h.s, dtasks::kRecipe) && !dtasks::finished(*h.s, dtasks::kCraftedCommon), "(nothing else counted: the recipe item is bought, not used, and nothing is made)");

    // the recipe item used: the Back is learned, the item is used up, and the ConsumableRecipe task is finished
    const auto teaching = tls_in_bag(*h.s, tls::kBackTeaching);
    CHECK(teaching.has_value(), "(the recipe item is in the bag)");
    if (teaching) {
        h.request(item_used(3, teaching->slot, teaching->instance_guid), h.pawn_ch);
        ws_run(h, 600);
        CHECK(std::find(h.s->taught_recipes().begin(), h.s->taught_recipes().end(), tls::kBackRecipe) != h.s->taught_recipes().end(), "using the recipe item teaches the AcademicAegis Back");
        CHECK(dtasks::finished(*h.s, dtasks::kRecipe), "the recipe item used finished the ConsumableRecipe task");
    }

    // the craft: the Back is made at the station, Common; the Common task is finished and the Rare one is not
    const WsStation station = tls_station(h, tls::kT1, "CraftingStation_Tailoring_T1");
    CHECK(station.id != 0, "(the Tailoring station stands 3 m from the player)");
    if (station.id == 0) return;
    ws_phase_in(h);
    h.request(ws_interact(station.component), h.pawn_ch);
    h.request(ws_start_craft(station, tls::kBackRecipe, {wss_resource(tls::kThreadSnowdrop, 2), wss_resource(tls::kSkinGrem, 1)}), h.pc_ch);
    CHECK(h.s->quick_active() && h.s->quick_started() == 1, "(the craft begins)");
    ws_run(h, 2400);
    h.settle();
    ws_run(h, 600);
    const auto back = tls_in_bag(*h.s, tls::kBackItem);
    CHECK(h.s->quick_made() == 1 && back.has_value() && back->quality == 1, "(the Back is made at quality 1: Common)");
    CHECK(dtasks::finished(*h.s, dtasks::kCraftedCommon), "the Back made finished the Craft task of its item and its rarity (Common)");
    CHECK(!dtasks::finished(*h.s, dtasks::kCraftedRare) && h.s->quest_log().find(dtasks::kCraftedRare) && h.s->quest_log().find(dtasks::kCraftedRare)->objectives[0].count == 0,
          "... and not the Craft task that wants Rare or better: the rarity of the Back made is Common");
    CHECK(h.s->quests_finished() >= 3, "(three quests are finished in all)");
    rig.flush();
}

static void test_tasks_skill_ranks_bought() {
    std::printf("destiny tasks: a skill rank bought counts for the task of its tree's leveling type, a refund counts nothing\n");
    destiny_task_rig::Rig rig;
    svc::Character who = bard_at(3);   // two Archetype, two Stamina and two Weapon points
    who.quest_log = svc::SavedQuestLog{};
    constexpr int64_t kAdventuringTask = dtasks::kRanks, kOtherTask = dtasks::kRanks + 10;
    std::vector<content::QuestRow> quests;
    {
        content::QuestRow q = destiny_task_rig::task(kAdventuringTask, "Task_Ranks", "SkillTreeChange", 2);
        q.objectives[0].leveling_types = {content::kGuidAdventuring};
        quests.push_back(std::move(q));
    }
    {   // a weapon tree's type: the Bard's class tree does not count for it
        content::QuestRow q = destiny_task_rig::task(kOtherTask, "Task_Ranks_Weapon", "SkillTreeChange", 1);
        q.objectives[0].leveling_types = {6064632150835986432ll};
        quests.push_back(std::move(q));
    }
    Harness h(who, true, false, nullptr, [&](PlayerWorld& w) { rig.attach(w, quests); });
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined, with quests)");
    if (!h.s || !h.s->quests_on()) return;
    rig.api.give(kCyb, "Task_Ranks");
    rig.api.give(kCyb, "Task_Ranks_Weapon");
    rig.commands_arrive();
    ws_run(h, 600);
    const auto count = [&](int64_t quest) -> int64_t {
        const auto* q = h.s->quest_log().find(quest);
        return q ? q->objectives[0].count : -1;
    };
    CHECK(count(kAdventuringTask) == 0 && count(kOtherTask) == 0, "(the two tasks are open)");
    const int64_t bard = tree_guid(h, "Bard");
    const int64_t menacing = rank_named(h, "Bard", "Bard_Music_Menacing"), shielding = rank_named(h, "Bard", "Bard_Dance_Shielding");
    h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
    ws_run(h, 300);
    CHECK(h.s->talent_requests_applied() == 1 && count(kAdventuringTask) == 1 && count(kOtherTask) == 0, "a rank of the Bard's tree counts one for the Adventuring task and nothing for the weapon task");
    h.request(purchase_rpc(build_of({{menacing, bard, false}})), h.pawn_ch);
    ws_run(h, 300);
    CHECK(h.s->talent_requests_applied() == 2 && count(kAdventuringTask) == 1, "a refund counts nothing");
    h.request(purchase_rpc(build_of({{shielding, bard, true}})), h.pawn_ch);   // refused or taken: a rank that needs another one first
    h.request(purchase_rpc(build_of({{menacing, bard, true}})), h.pawn_ch);
    ws_run(h, 300);
    CHECK(dtasks::finished(*h.s, kAdventuringTask), "two ranks bought in all finish the Adventuring task (a refund in between did not count)");
    rig.flush();
}

/// ServerSendProcessingStationRequest as the client sends it to collect a finished job.
static BunchWriter dtasks_claim(const emit::FIntrepidNetworkGUID& station, const std::string& job_guid) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSendProcessingStationRequest");
    repl::ProcessingRequest req;
    req.station = station;
    req.type = crafting::kClaimed;
    if (const auto g = items::guid_of(job_guid)) req.state.job = *g;
    const auto params = rpc ? repl::processing_request_params(*rpc, req) : std::nullopt;
    return params ? actor_rpc(pc, "ServerSendProcessingStationRequest", *params) : BunchWriter();
}

static void test_tasks_processing_claim() {
    std::printf("destiny tasks: the items of a finished processing job, collected at the station, count for the Process task\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the processing test is skipped\n");
        return;
    }
    constexpr int64_t kSnowdropPowder = 6064632355595288601ll;   // Alchemy_T1_Powder_Snowdrop_FTUE: a recipe of the Alchemy processing station
    constexpr int64_t kAlchemyStation = 6064632377680855040ll;   // ProcessingStation_Alchemy_FTUE
    constexpr int64_t kQuestProcessed = 6064639500000000700ll, kQuestOther = 6064639500000000710ll;
    constexpr uint64_t kStationSeed = 0x5150u;                    // (the seed ws_add_station gives its station: the job's station key is made from it)
    svc::ProcessingJob job;
    job.job_guid = "0123456789abcdef0123456789abcdef";
    job.station_key = crafting::station_key(kStationSeed);
    job.recipe_guid = kSnowdropPowder;
    job.quantity = 1;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    job.queued_at_ms = now_ms - 60000;
    job.started_at_ms = now_ms - 50000;
    job.duration_ms = 1000;   // (done long ago)
    // what the job makes: worked out from the data as the session works it out when the job is collected
    int64_t product = 0;
    {
        std::string error;
        auto db = content::ContentDb::open(ws_real_db(), error);
        auto recipes = db ? db->craft_recipe_data(error) : std::nullopt;
        const auto rewards = recipes ? crafting::roll_job(*recipes, job, 5, crafting::job_ratings(job)) : std::nullopt;
        if (rewards && !rewards->products.empty()) product = rewards->products.front().item;
        char what[200];
        std::snprintf(what, sizeof what, "(the recipe's product is worked out from the data: item %lld; %s)", static_cast<long long>(product), error.c_str());
        CHECK(product != 0, what);
    }
    if (product == 0) return;
    destiny_task_rig::Rig rig;
    svc::Character who = tls_character(0, {}, {}, "cyb", 100000, 5);
    who.quest_log = svc::SavedQuestLog{};
    who.processing_jobs.push_back(job);
    Harness h(who, true, true, ws_real_db(), [&](PlayerWorld& w) {
        std::vector<content::QuestRow> quests;
        content::QuestRow made = destiny_task_rig::task(kQuestProcessed, "Task_Processed", "Collect", 1);
        made.objectives[0].collect_type = "Process";
        made.objectives[0].items = {product};
        quests.push_back(std::move(made));
        content::QuestRow other = destiny_task_rig::task(kQuestOther, "Task_Crafted_Not_Processed", "Collect", 1);
        other.objectives[0].collect_type = "Craft";   // the same item made by a craft is another task's: a job collected is not one
        other.objectives[0].items = {product};
        quests.push_back(std::move(other));
        rig.attach(w, std::move(quests));
    });
    CHECK(h.s != nullptr && h.s->quests_on(), "(joined with quests)");
    CHECK(h.s != nullptr && h.s->processing_jobs().size() == 1, "(the finished job is the character's)");
    if (!h.s || !h.s->quests_on()) return;
    const WsStation station = ws_add_station(h, kAlchemyStation, "ProcessingStation_Alchemy_FTUE", "", 300, 0);
    CHECK(station.id != 0, "(the station stands 3 m from the player)");
    if (station.id == 0) return;
    h.fx.world->registry().modify(station.id, world::Change::State, [](world::WorldActor& a) { a.station.processing = true; });
    const world::WorldActor* actor = h.fx.world->registry().find(station.id);
    CHECK(actor != nullptr && actor->station.seed == kStationSeed, "(the station's seed is the one the job's key is made from)");
    ws_phase_in(h);
    rig.api.give(kCyb, "Task_Processed");
    rig.api.give(kCyb, "Task_Crafted_Not_Processed");
    rig.commands_arrive();
    ws_run(h, 600);
    CHECK(h.s->quest_log().instances().size() == 2 && !dtasks::finished(*h.s, kQuestProcessed), "(both tasks are open)");
    h.request(dtasks_claim(station.guid, job.job_guid), h.pc_ch);
    ws_run(h, 600);
    CHECK(h.s->processing_jobs().empty(), "the job is collected");
    CHECK(dtasks::finished(*h.s, kQuestProcessed), "the items of the job collected finished the Process task");
    CHECK(!dtasks::finished(*h.s, kQuestOther), "... and not the task that counts the same item crafted");
    rig.flush();
}

/// The XP buff (the node buffs' milestone): the Adventuring experience of a collected processing job is multiplied by (1 + AdventuringXPAddMult): the same number is on the session, on the
/// client's XPTracker and in what the saver was given.  A buff of 5 % and one of 50 % (which shows on any amount), and none.
static void test_processing_xp_buff() {
    std::printf("an XP buff on a processing job: its Adventuring experience is multiplied, on the session, on the client's bar and in the save\n");
    if (!ws_real_db()) {
        std::printf("  [skip] no real content.db: the processing test is skipped\n");
        return;
    }
    constexpr int64_t kTimber = 6064628968112914432ll;           // LumberMilling_T1_Timber_Oak: a recipe whose reward table reaches AdventuringXP_Activity_Process
    constexpr int64_t kAlchemyStation = 6064632377680855040ll;   // ProcessingStation_Alchemy_FTUE (the claim does not ask the station for the recipe)
    constexpr uint64_t kStationSeed = 0x5150u;                    // (the seed ws_add_station gives its station: the job's station key is made from it)
    constexpr int kLevel = 5;
    svc::ProcessingJob job;
    job.job_guid = "0123456789abcdef0123456789abcdee";
    job.station_key = crafting::station_key(kStationSeed);
    job.recipe_guid = kTimber;
    job.quantity = 1;
    const int64_t now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    job.queued_at_ms = now_ms - 60000;
    job.started_at_ms = now_ms - 50000;
    job.duration_ms = 1000;   // (done long ago)
    int64_t base = -1;   // what the job's recipe pays, worked out from the data as the session works it out when the job is collected
    {
        std::string error;
        auto db = content::ContentDb::open(ws_real_db(), error);
        auto recipes = db ? db->craft_recipe_data(error) : std::nullopt;
        const auto rewards = recipes ? crafting::roll_job(*recipes, job, kLevel, crafting::job_ratings(job)) : std::nullopt;
        if (rewards) base = rewards->adventuring_xp;
        char what[200];
        std::snprintf(what, sizeof what, "(the recipe pays %lld Adventuring experience at level %d, worked out from the data; %s)", static_cast<long long>(base), kLevel, error.c_str());
        CHECK(base > 0, what);
    }
    if (base <= 0) return;
    struct Got {
        bool    ok = false;
        int64_t gained = -1, bar = -1, saved = -1;
    };
    const auto collect = [&](double buff) {
        Got out;
        svc::Character who = tls_character(0, {}, {}, "cyb", 100000, kLevel);
        who.processing_jobs.push_back(job);
        Harness h(who, true, true, ws_real_db());
        if (!h.s || h.s->processing_jobs().size() != 1) return out;
        if (buff != 0.0) h.s->set_xp_add_mult_for_test(buff);
        const WsStation station = ws_add_station(h, kAlchemyStation, "ProcessingStation_Alchemy_FTUE", "", 300, 0);
        if (station.id == 0) return out;
        h.fx.world->registry().modify(station.id, world::Change::State, [](world::WorldActor& a) { a.station.processing = true; });
        ws_phase_in(h);
        const int64_t before = h.s->progress().xp;
        h.request(dtasks_claim(station.guid, job.job_guid), h.pc_ch);
        ws_run(h, 600);
        out.ok = h.s->processing_jobs().empty();
        out.gained = h.s->progress().xp - before;
        const auto bar = h.mirror.tracker.experience(adventuring_id());
        out.bar = bar ? *bar - before : -1;
        if (!h.sink.progress.empty() && !h.sink.progress.back().second.experience.empty()) out.saved = h.sink.progress.back().second.experience[0].xp - before;
        return out;
    };
    const Got plain = collect(0.0), five = collect(0.05), half = collect(0.5);
    std::printf("    (the job's Adventuring experience: %lld; at 5 %%: %lld; at 50 %%: %lld)\n", static_cast<long long>(plain.gained), static_cast<long long>(five.gained), static_cast<long long>(half.gained));
    CHECK(plain.ok && plain.gained == base && plain.bar == base && plain.saved == base, "with no buff the collected job gives the recipe's experience, and the session, the client's bar and the save agree");
    CHECK(five.ok && five.gained == aoc::worldd::leveling::earned_xp(base, 0.05) && five.bar == five.gained && five.saved == five.gained,
          "with a buff of 5 % it gives the experience times 1.05, to the nearest point: the same number on the session, the bar and the save");
    CHECK(half.ok && half.gained == aoc::worldd::leveling::earned_xp(base, 0.5) && half.gained > base && half.bar == half.gained && half.saved == half.gained, "with a buff of 50 % it gives 1.5 times: the same number on the session, the bar and the save");
}

AOC_REGISTER_TEST(test_tasks_tailoring_purchase_recipe_craft);
AOC_REGISTER_TEST(test_processing_xp_buff);
AOC_REGISTER_TEST(test_tasks_processing_claim);
AOC_REGISTER_TEST(test_tasks_skill_ranks_bought);
