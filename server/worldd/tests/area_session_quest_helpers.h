// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_quest_helpers.h: shared quest harness and stream readers
//  for destiny and quest-event area-session TUs
// ============================================================================
#pragma once

#include "area_session_dialogue_helpers.h"
#include "quest/quest_book.h"
#include "quest/quest_log.h"
#include "quest/quest_service.h"
#include "quest/quest_wire.h"

#include <atomic>
#include <mutex>
#include <span>
#include <thread>

namespace qs = aoc::worldd::quest;

inline constexpr int64_t kSoshaInstance = 6064634562958262298ll;
inline constexpr int64_t kSoshaRoot = 6064634563434774564ll;
inline constexpr int64_t kSoshaOfferTop = 6064634563458629669ll;
inline constexpr int64_t kAcceptNode = 6064634569414541543ll;
inline constexpr int64_t kCorruptedMemories = 6064634563262021659ll;
inline constexpr int64_t kCorruptedFirstObjective = 6064634563268640796ll;
inline constexpr int64_t kOfTheRootways = 6064634760119582720ll;
inline constexpr int64_t kWelcomeToVerra = 6064634641390699452ll;
inline constexpr int64_t kRainOfRocks = 6064634349883364413ll;
inline constexpr int64_t kRockSack = 6064632196779935710ll;
inline constexpr int64_t kMissingQuest = 6064633689987481604ll;
inline constexpr int64_t kStartingAreaZoi = 6064629127135166465ll;
inline constexpr double  kStartingAreaX = -819456, kStartingAreaY = 624384;
inline constexpr double  kJoevaX = -1084437, kJoevaY = 503729;

struct QuestTestData {
    content::QuestData      quests;
    std::optional<dl::Book> book;
};

svc::SavedQuestLog log_after_start();
std::optional<QuestTestData> quest_test_data(std::string& why);
bool area_claim_a_held_task(Harness& h);
content::QuestData area_tasks_without_tables(content::QuestData d);

namespace quest_shared {

class FakeQuestApi : public svc::QuestApi {
public:
    FakeQuestApi();
    ~FakeQuestApi() override;
    svc::QuestLogResult load_log(const std::string& id) override;
    svc::CallStatus save_log(const std::string& id, const svc::SavedQuestLog& log) override;
    svc::CallStatus take_commands(const std::string& id, std::vector<svc::QuestCommand>& out) override;
    void queue(const std::string& id, std::string kind, std::string quest = {}, std::string name = {}, int64_t value = 0);
    svc::SavedQuestLog log(const std::string& id);
    /// The character service's coupled save (bags, experience and quest log in one transaction) stored this log: the quest tables hold it, as after a save of the worker's.
    void store(const std::string& id, const svc::SavedQuestLog& log);
    size_t coupled_saves();
    void hold_saves(bool on);
    size_t saves();

private:
    std::mutex mu_;
    std::map<std::string, svc::SavedQuestLog> logs_;
    std::map<std::string, std::vector<svc::QuestCommand>> inbox_;
    size_t  saves_ = 0, coupled_ = 0;
    int64_t next_ = 0;
    std::atomic<bool> hold_{false};
};

struct QuestHarness : Harness {
    FakeQuestApi&                    api;
    std::unique_ptr<qs::QuestWorker> worker;
    uint64_t                         talker = 0;
    bool                             ended = false;
    bool                             auto_claim = true;

    QuestHarness(FakeQuestApi& api_, const QuestTestData& data, svc::SavedQuestLog log, svc::Character r = cyb_record(), bool gm = false);
    ~QuestHarness() override;
    void end();
    void saved();
    void commands();
    void click();
};

}  // namespace quest_shared

using quest_shared::FakeQuestApi;
using quest_shared::QuestHarness;

using Cmds = std::span<const schema::RepCommand>;

struct QuestBlock {
    std::vector<repl::FastArrayField> fields;
    size_t                            bits = 0;
};

struct SeenQuest {
    int64_t                                      record = 0;
    std::string                                  instance, parent, preview;   // (preview: the item's QuestPreviewGuid)
    int64_t                                      locality = -1, node = INT64_MIN;   // (node: the item's NodeId)
    int32_t                                      cache_id = -1, vars_id = -1;
    std::vector<std::pair<std::string, int64_t>> objectives;
    std::vector<std::pair<uint64_t, int32_t>>    variables;
    std::string                                  variables_key;
};

std::vector<QuestBlock> quest_blocks_of(const fake::Delivered& d, const emit::FIntrepidNetworkGUID& guid, const schema::ClassSchema& cls);
std::vector<QuestBlock> quest_blocks_since(const Harness& h, size_t from, size_t* others = nullptr);
std::vector<SeenQuest> quests_in(const QuestBlock& b);

const repl::Value* value_at(Cmds cmds, const repl::ElementState& es, std::string_view path);
int64_t int_at(Cmds cmds, const repl::ElementState& es, std::string_view path);
std::string guid_at(Cmds cmds, const repl::ElementState& es, const std::string& prefix);
BunchWriter abandon_rpc(const std::vector<qs::Guid128>& guids, uint64_t state = 7);
BunchWriter debug_start_rpc(int64_t quest, bool bypass);
BunchWriter sub_dialogue_response(repl::SubDialogueResponse answer);
bool walk_to_offer(QuestHarness& h, ClientDialogue& client, std::vector<PcBlock>& last);

struct SeenPanel {
    size_t               count = 0;
    int64_t              type = -1, quest = 0, preview_quest = 0, node = 0, pending_next = -1;
    std::vector<int64_t> initial;
};
SeenPanel panel_of(const PcBlock& b);
bool has_handle(const std::vector<PcBlock>& blocks, uint16_t handle);
