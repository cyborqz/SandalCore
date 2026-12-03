// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_quest_harness.cpp: compiled FakeQuestApi and
//  QuestHarness methods for split test_worldd_area_session TUs
// ============================================================================
#include "area_session_quest_helpers.h"

namespace quest_shared {

FakeQuestApi::FakeQuestApi() = default;
FakeQuestApi::~FakeQuestApi() = default;

svc::QuestLogResult FakeQuestApi::load_log(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu_);
    svc::QuestLogResult r;
    r.status = svc::CallStatus::Ok;
    r.log = logs_[id];
    return r;
}

svc::CallStatus FakeQuestApi::save_log(const std::string& id, const svc::SavedQuestLog& log) {
    while (hold_.load()) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::lock_guard<std::mutex> lock(mu_);
    logs_[id] = log;
    ++saves_;
    return svc::CallStatus::Ok;
}

svc::CallStatus FakeQuestApi::take_commands(const std::string& id, std::vector<svc::QuestCommand>& out) {
    std::lock_guard<std::mutex> lock(mu_);
    auto& box = inbox_[id];
    out.insert(out.end(), box.begin(), box.end());
    box.clear();
    return svc::CallStatus::Ok;
}

void FakeQuestApi::queue(const std::string& id, std::string kind, std::string quest, std::string name, int64_t value) {
    std::lock_guard<std::mutex> lock(mu_);
    svc::QuestCommand c;
    c.id = ++next_;
    c.kind = std::move(kind);
    c.quest = std::move(quest);
    c.name = std::move(name);
    c.value = value;
    inbox_[id].push_back(std::move(c));
}

svc::SavedQuestLog FakeQuestApi::log(const std::string& id) {
    std::lock_guard<std::mutex> lock(mu_);
    return logs_[id];
}

void FakeQuestApi::store(const std::string& id, const svc::SavedQuestLog& log) {
    std::lock_guard<std::mutex> lock(mu_);
    logs_[id] = log;
    ++coupled_;
}

size_t FakeQuestApi::coupled_saves() {
    std::lock_guard<std::mutex> lock(mu_);
    return coupled_;
}

void FakeQuestApi::hold_saves(bool on) { hold_.store(on); }

size_t FakeQuestApi::saves() {
    std::lock_guard<std::mutex> lock(mu_);
    return saves_;
}

QuestHarness::QuestHarness(FakeQuestApi& api_, const QuestTestData& data, svc::SavedQuestLog log, svc::Character r, bool gm) : Harness(std::move(r)), api(api_) {
    before_tick = [this](Clock::time_point) {
        if (auto_claim) area_claim_a_held_task(*this);
    };
    record.quest_log = std::move(log);
    qs::QuestWorker::Config wc;
    wc.poll_interval = milliseconds(20);
    worker = std::make_unique<qs::QuestWorker>(api, wc);
    fx.world->set_dialogue(*data.book);
    fx.world->set_quests(qs::QuestBook(area_tasks_without_tables(data.quests)));
    fx.world->set_quest_worker(worker.get());
    sink.keeps_quest_log = [this](const std::string& id, const svc::SavedQuestLog& log) { api.store(id, log); };   // (the coupled save writes the quest tables, as the quest service's own does)
    fx.world->set_gm_commands(gm);
    const spawns::OpenTemplate* vendor_t = fx.captured->template_for(spawns::kGmVendorArchetype);
    if (!vendor_t) { std::printf("  [FAIL] no vendor template\n"); std::exit(2); }
    talker = fx.add(*vendor_t, kCx + 800, kCy + 300, false, 0, "Sosha Terim", kSoshaRoot);
    if (world::WorldActor* a = fx.world->registry().find(talker)) a->npc.instance_guid = kSoshaInstance;
    start();
}

QuestHarness::~QuestHarness() { end(); }

void QuestHarness::end() {
    if (ended) return;
    ended = true;
    s->finish("the test ends");
    worker->flush(seconds(3));
}

void QuestHarness::saved() {
    run(milliseconds(100));
    worker->flush(seconds(3));
}

void QuestHarness::commands() {
    std::this_thread::sleep_for(milliseconds(150));
    saved();
}

void QuestHarness::click() {
    client_request(interact(fx.world->registry().find(talker)->npc.interact_component), pawn_ch);
}

}  // namespace quest_shared
