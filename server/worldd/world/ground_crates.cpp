// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  world/ground_crates.cpp
// ============================================================================
#include "world/ground_crates.h"

#include "bootstrap/constants.h"
#include "protocol/repl/codecs.h"
#include "protocol/repl/value.h"
#include "protocol/schema/generated/index.h"
#include "spawns/spawn_util.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace aoc::worldd::world {

namespace repl = ::aoc::protocol::repl;
namespace schema = ::aoc::protocol::schema;
namespace gen = ::aoc::protocol::schema::gen;
using protocol::emit::FIntrepidNetworkGUID;

namespace {

constexpr uint32_t kStatsCompChecksum = 4031330514u;
constexpr uint32_t kLootStorageCompChecksum = 618977575u;
constexpr uint32_t kLootCompChecksum = 37080713u;
constexpr uint32_t kInteractableCompChecksum = 2170799233u;
constexpr uint64_t kGameSystemsPackageId = 158953490572197689ull;
constexpr const char* kInteractFailMessage = "Cannot pickup crate.  Only one crate may be carried.";

uint64_t export_id_of(const char* path) {
    uint64_t h = 1469598103934665603ull;
    for (const char* p = path; *p; ++p) {
        h ^= static_cast<unsigned char>(*p);
        h *= 1099511628211ull;
    }
    return h | 1ull;
}

repl::ExportChain cargo_actor_archetype() {
    repl::ExportChain chain;
    repl::ExportLink obj, pkg;
    obj.guid = FIntrepidNetworkGUID::from_u64(export_id_of("/Script/GameSystemsPlugin.Default__AoCCargoActor"));
    obj.name = "Default__AoCCargoActor";
    obj.has_checksum = true;
    obj.checksum = 0;
    pkg.guid = FIntrepidNetworkGUID::from_u64(kGameSystemsPackageId);
    pkg.name = "/Script/GameSystemsPlugin";
    pkg.has_checksum = true;
    pkg.checksum = 0;
    chain.push_back(std::move(obj));
    chain.push_back(std::move(pkg));
    return chain;
}

repl::Value guid_word(uint32_t w) { return repl::Value::i64(static_cast<int32_t>(w)); }

repl::Value guid_list(const std::vector<repl::GuidValue>& guids) {
    repl::ArrayValue list;
    for (const repl::GuidValue& g : guids) {
        repl::ElementState e;
        e.values[1] = guid_word(g.a);
        e.values[2] = guid_word(g.b);
        e.values[3] = guid_word(g.c);
        e.values[4] = guid_word(g.d);
        list.elements.push_back(std::move(e));
    }
    return repl::Value(std::move(list));
}

repl::ArrayValue build_input_states(uint8_t state0, const std::vector<repl::GuidValue>& guids0, uint8_t state1 = kCrateInputBusy) {
    repl::ArrayValue arr;
    arr.elements.reserve(4);
    for (int i = 0; i < 4; ++i) {
        repl::ElementState e;
        const uint8_t st = (i == 0) ? state0 : (i == 1) ? state1 : kCrateInputBusy;
        const std::vector<repl::GuidValue> empty;
        const auto& g = (i == 0) ? guids0 : empty;
        e.values[1] = repl::Value::u64(st);
        e.values[2] = guid_list(g);
        e.values[3] = repl::Value::u64(st);
        e.values[4] = guid_list(g);
        arr.elements.push_back(std::move(e));
    }
    return arr;
}

repl::ArrayValue build_can_activate(bool in0, bool in1) {
    repl::ArrayValue arr;
    arr.elements.reserve(4);
    for (int i = 0; i < 4; ++i) {
        repl::ElementState e;
        e.values[1] = repl::Value::boolean((i == 0 && in0) || (i == 1 && in1));
        arr.elements.push_back(std::move(e));
    }
    return arr;
}

repl::Subobject* find_subobject(repl::Actor& a, const char* cls) {
    for (repl::Subobject& s : a.subobjects) {
        if (s.obj.schema && std::string_view(s.obj.schema->name) == cls) return &s;
    }
    return nullptr;
}

}  // namespace

// ============================================================================
//  CrateJobs
// ============================================================================

CrateJobs::CrateJobs(CrateJobsConfig config) : config_(config) {}

CrateJobs::~CrateJobs() { stop(); }

void CrateJobs::start_if_needed_locked() {
    if (!stop_ && !thread_.joinable()) {
        thread_ = std::thread([this] { run(); });
    }
}

void CrateJobs::stop() {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) return;
        stop_ = true;
        queue_.clear();
    }
    cv_.notify_all();
    done_cv_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void CrateJobs::set_login_check(LoginCheck check) {
    std::lock_guard<std::mutex> lock(gate_mu_);
    login_pending_ = std::move(check);
}

void CrateJobs::set_config(CrateJobsConfig config) {
    std::lock_guard<std::mutex> lock(mu_);
    config_ = config;
}

bool CrateJobs::acquire_character(const std::string& character_id) {
    std::lock_guard<std::mutex> lock(gate_mu_);
    ++open_ops_[character_id];
    if (login_pending_ && login_pending_(character_id)) {
        const auto it = open_ops_.find(character_id);
        if (it != open_ops_.end() && --it->second == 0) open_ops_.erase(it);
        return false;
    }
    return true;
}

uint64_t CrateJobs::submit_drop(svc::DropWorldCrateRequest request, PositionSink* sink) {
    if (!sink || request.character_id.empty()) return 0;
    const std::string char_id = request.character_id;
    if (!acquire_character(char_id)) return 0;

    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::Drop;
            job.drop_req = std::move(request);
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket == 0) {
        release(char_id);
        return 0;
    }
    cv_.notify_one();
    return ticket;
}

uint64_t CrateJobs::submit_pickup(svc::PickupWorldCrateRequest request, PositionSink* sink) {
    if (!sink || request.character_id.empty()) return 0;
    const std::string char_id = request.character_id;
    if (!acquire_character(char_id)) return 0;

    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::Pickup;
            job.pickup_req = std::move(request);
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket == 0) {
        release(char_id);
        return 0;
    }
    cv_.notify_one();
    return ticket;
}

uint64_t CrateJobs::submit_expire(int64_t now_ms, PositionSink* sink) {
    if (!sink) return 0;
    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::Expire;
            job.expire_now_ms = now_ms;
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket != 0) cv_.notify_one();
    return ticket;
}

uint64_t CrateJobs::submit_reload(int64_t now_ms, PositionSink* sink) {
    if (!sink) return 0;
    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::Reload;
            job.expire_now_ms = now_ms;
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket != 0) cv_.notify_one();
    return ticket;
}

uint64_t CrateJobs::submit_fetch_personal(std::string crate_guid, PositionSink* sink) {
    if (!sink || crate_guid.empty()) return 0;
    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::FetchPersonal;
            job.fetch_crate_guid = std::move(crate_guid);
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket != 0) cv_.notify_one();
    return ticket;
}

uint64_t CrateJobs::submit_pack_personal(svc::PackPersonalCrateRequest request, PositionSink* sink) {
    if (!sink || request.character_id.empty()) return 0;
    const std::string char_id = request.character_id;
    if (!acquire_character(char_id)) return 0;

    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::PackPersonal;
            job.pack_req = std::move(request);
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket == 0) {
        release(char_id);
        return 0;
    }
    cv_.notify_one();
    return ticket;
}

uint64_t CrateJobs::submit_unpack_personal(svc::UnpackPersonalCrateRequest request, PositionSink* sink) {
    if (!sink || request.character_id.empty()) return 0;
    const std::string char_id = request.character_id;
    if (!acquire_character(char_id)) return 0;

    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::UnpackPersonal;
            job.unpack_req = std::move(request);
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket == 0) {
        release(char_id);
        return 0;
    }
    cv_.notify_one();
    return ticket;
}

uint64_t CrateJobs::submit_crack(svc::CrackWorldCrateRequest request, PositionSink* sink) {
    if (!sink || request.crate_guid.empty()) return 0;
    uint64_t ticket = 0;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!stop_) {
            start_if_needed_locked();
            ticket = next_ticket_++;
            PendingJob job;
            job.ticket = ticket;
            job.kind = CrateJobKind::Crack;
            job.crack_req = std::move(request);
            job.sink = sink;
            job.ready_at = std::chrono::steady_clock::now();
            queue_.push_back(std::move(job));
        }
    }
    if (ticket != 0) cv_.notify_one();
    return ticket;
}

bool CrateJobs::take(uint64_t ticket, CrateJobAnswer& out) {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = done_.find(ticket);
    if (it == done_.end()) return false;
    out = std::move(it->second);
    done_.erase(it);
    return true;
}

void CrateJobs::release(const std::string& character_id) {
    if (character_id.empty()) return;
    std::lock_guard<std::mutex> lock(gate_mu_);
    const auto it = open_ops_.find(character_id);
    if (it == open_ops_.end()) return;
    if (--it->second == 0) open_ops_.erase(it);
}

bool CrateJobs::saving(const std::string& character_id) const {
    std::lock_guard<std::mutex> lock(gate_mu_);
    const auto it = open_ops_.find(character_id);
    return it != open_ops_.end() && it->second > 0;
}

bool CrateJobs::has_open_ops() const {
    std::lock_guard<std::mutex> lock(gate_mu_);
    return !open_ops_.empty();
}

void CrateJobs::wait_for_progress(std::chrono::milliseconds max_wait) {
    std::unique_lock<std::mutex> lock(mu_);
    done_cv_.wait_for(lock, max_wait, [this] {
        return stop_ || !done_.empty() || (queue_.empty() && !in_flight_);
    });
}

std::chrono::milliseconds CrateJobs::backoff_for(int attempt) const {
    const int64_t base = std::max<int64_t>(0, config_.retry_delay.count());
    const int64_t cap = std::max<int64_t>(base, config_.retry_cap.count());
    const int shift = std::clamp(attempt - 1, 0, 20);
    int64_t delay = base;
    for (int i = 0; i < shift; ++i) {
        if (delay >= cap) {
            delay = cap;
            break;
        }
        delay = std::min(cap, delay * 2);
    }
    return std::chrono::milliseconds(delay);
}

void CrateJobs::run() {
    for (;;) {
        PendingJob job;
        {
            std::unique_lock<std::mutex> lock(mu_);
            for (;;) {
                if (stop_) return;
                if (queue_.empty()) {
                    cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
                    continue;
                }
                const auto now = std::chrono::steady_clock::now();
                auto ready_it = queue_.end();
                auto earliest = queue_.front().ready_at;
                for (auto it = queue_.begin(); it != queue_.end(); ++it) {
                    if (it->ready_at <= now) {
                        ready_it = it;
                        break;
                    }
                    if (it->ready_at < earliest) earliest = it->ready_at;
                }
                if (ready_it != queue_.end()) {
                    job = std::move(*ready_it);
                    queue_.erase(ready_it);
                    in_flight_ = true;
                    break;
                }
                cv_.wait_until(lock, earliest);
            }
        }

        ++job.attempts;
        CrateJobAnswer answer;
        answer.kind = job.kind;
        answer.attempts = job.attempts;
        bool retryable = false;

        if (job.kind == CrateJobKind::Drop) {
            svc::DropWorldCrateResult res = job.sink->drop_world_crate_now(job.drop_req);
            answer.status = res.status;
            answer.replayed = res.replayed;
            answer.reason = std::move(res.reason);
            retryable = (answer.status == svc::CallStatus::Unavailable || answer.status == svc::CallStatus::Failed);
        } else if (job.kind == CrateJobKind::Pickup) {
            // Pickup deletes the world_crates row and is not idempotent across unclear failures: fail closed on Unavailable/Failed.
            svc::PickupWorldCrateResult res = job.sink->pickup_world_crate_now(job.pickup_req);
            answer.status = res.status;
            answer.pickup_outcome = res.outcome;
            if (!res.crate.crate_guid.empty()) answer.picked_crate = std::move(res.crate);
            answer.reason = std::move(res.reason);
            if (answer.status == svc::CallStatus::Unavailable || answer.status == svc::CallStatus::Failed) {
                answer.undecided = true;
            }
        } else if (job.kind == CrateJobKind::Expire) {
            svc::ExpireWorldCratesResult res = job.sink->expire_world_crates_now(job.expire_now_ms);
            answer.status = res.status;
            answer.expired_guids = std::move(res.expired_crate_guids);
            answer.reason = std::move(res.reason);
            retryable = (answer.status == svc::CallStatus::Unavailable || answer.status == svc::CallStatus::Failed);
        } else if (job.kind == CrateJobKind::FetchPersonal) {
            svc::FetchPersonalCrateResult res = job.sink->fetch_personal_crate_now(job.fetch_crate_guid);
            answer.status = res.status;
            answer.personal_contents = std::move(res.contents);
            answer.reason = std::move(res.reason);
        } else if (job.kind == CrateJobKind::PackPersonal) {
            svc::PackPersonalCrateResult res = job.sink->pack_personal_crate_now(job.pack_req);
            answer.status = res.status;
            answer.replayed = res.replayed;
            answer.reason = std::move(res.reason);
            retryable = (answer.status == svc::CallStatus::Unavailable || answer.status == svc::CallStatus::Failed);
        } else if (job.kind == CrateJobKind::UnpackPersonal) {
            svc::UnpackPersonalCrateResult res = job.sink->unpack_personal_crate_now(job.unpack_req);
            answer.status = res.status;
            answer.replayed = res.replayed;
            answer.personal_contents = std::move(res.contents);
            answer.reason = std::move(res.reason);
            if (answer.status == svc::CallStatus::Unavailable || answer.status == svc::CallStatus::Failed) {
                answer.undecided = true;
            }
        } else if (job.kind == CrateJobKind::Crack) {
            svc::CrackWorldCrateResult res = job.sink->crack_world_crate_now(job.crack_req);
            answer.status = res.status;
            answer.crack_outcome = res.outcome;
            if (!res.crate.crate_guid.empty()) answer.cracked_crate = std::move(res.crate);
            answer.personal_contents = std::move(res.contents);
            answer.reason = std::move(res.reason);
        } else {
            svc::ListWorldCratesResult res = job.sink->list_world_crates(job.expire_now_ms);
            answer.status = res.status;
            answer.reloaded_crates = std::move(res.crates);
            answer.reason = std::move(res.reason);
            retryable = (answer.status == svc::CallStatus::Unavailable || answer.status == svc::CallStatus::Failed);
        }

        {
            std::lock_guard<std::mutex> lock(mu_);
            in_flight_ = false;
            const int max_attempts = std::max(1, config_.max_attempts);
            if (retryable && !stop_ && job.attempts < max_attempts) {
                const auto delay = backoff_for(job.attempts);
                const char* op_name = job.kind == CrateJobKind::Drop ? "drop"
                                    : job.kind == CrateJobKind::PackPersonal ? "pack_personal"
                                    : job.kind == CrateJobKind::Reload ? "reload" : "expire";
                spdlog::warn("[crates] {} attempt {}/{} unclear ({}: {}); retrying in {} ms",
                             op_name, job.attempts, max_attempts, svc::call_status_name(answer.status), answer.reason, delay.count());
                job.ready_at = std::chrono::steady_clock::now() + delay;
                queue_.push_back(std::move(job));
                cv_.notify_one();
                continue;
            }
            if (retryable && (job.kind == CrateJobKind::Drop || job.kind == CrateJobKind::PackPersonal)) {
                answer.undecided = true;
                spdlog::critical("[crates] {} attempt(s) exhausted for {} ({}: {}); failing closed without overwriting database",
                                 job.attempts,
                                 job.kind == CrateJobKind::Drop ? job.drop_req.crate.crate_guid : job.pack_req.crate_guid,
                                 svc::call_status_name(answer.status), answer.reason);
            }
            done_[job.ticket] = std::move(answer);
        }
        done_cv_.notify_all();
    }
}

// ============================================================================
//  AAoCCargoActor builder & helpers
// ============================================================================

svc::InventoryItem inventory_item_of_crate(const svc::WorldCrate& crate) {
    svc::InventoryItem item;
    item.container = svc::ItemContainer::Equipment;
    item.slot = items::equip::CargoHold;
    item.item_record_id = crate.item_record_id;
    item.instance_guid = crate.crate_guid;
    item.quantity = 1;
    item.quality = crate.quality;
    item.durability = crate.durability;
    item.created_at_ms = crate.created_at_ms;
    item.origin_node_id = crate.origin_node_id;
    item.custom_data = crate.custom_data;
    return item;
}

namespace {

void populate_crowbar_input(repl::ElementState& in1) {
    in1 = repl::ElementState{};
    in1.values[1] = repl::Value(repl::NameValue::plain("/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_BreakOpenCrate"));
    in1.values[2] = repl::Value(repl::NameValue::plain("TUI_Icon_Interaction_BreakOpenCrate"));
    in1.values[6] = repl::Value::i64(kPidBreakOpenCrate);
    in1.values[9] = repl::Value(repl::NameValue::plain("/Game/Characters/Animations/00_BASE/All_M_Crate_Rummage_Montage"));
    in1.values[10] = repl::Value(repl::NameValue::plain("All_M_Crate_Rummage_Montage"));
    repl::TextValue fail_msg;
    fail_msg.flags = 0;
    fail_msg.history = 0xFF;
    fail_msg.has_string = true;
    fail_msg.source = kCrowbarRequiredCallout;
    in1.values[25] = repl::Value(std::move(fail_msg));
    in1.values[26] = repl::Value::boolean(true);   // InteractionInputData.bIsFlaggingAction
}

}  // namespace

std::optional<WorldActor> build_cargo_actor(const svc::WorldCrate& crate,
                                            int64_t now_ms,
                                            const std::function<FIntrepidNetworkGUID()>& mint,
                                            std::string& error,
                                            const items::ItemCatalog* catalog) {
    error.clear();
    if (!mint) {
        error = "no GUID minter for ground crate";
        return std::nullopt;
    }
    if (!std::isfinite(crate.x) || !std::isfinite(crate.y) || !std::isfinite(crate.z) || !std::isfinite(crate.yaw)) {
        error = "ground crate coordinates are not finite";
        return std::nullopt;
    }

    const schema::ClassSchema* cargo_schema = gen::find_class_schema("AAoCCargoActor");
    const schema::ClassSchema* stats_schema = gen::find_class_schema("UAoCStatsComponent");
    const schema::ClassSchema* storage_schema = gen::find_class_schema("UItemStorageComponent");
    const schema::ClassSchema* loot_schema = gen::find_class_schema("ULootComponent");
    const schema::ClassSchema* inter_schema = gen::find_class_schema("UInteractableComponent");
    if (!cargo_schema || !stats_schema || !storage_schema || !loot_schema || !inter_schema) {
        error = "missing generated schema for AAoCCargoActor or one of its components";
        return std::nullopt;
    }

    const FIntrepidNetworkGUID actor_guid = mint();
    const FIntrepidNetworkGUID stats_guid = mint();
    const FIntrepidNetworkGUID storage_guid = mint();
    const FIntrepidNetworkGUID loot_guid = mint();
    const FIntrepidNetworkGUID inter_guid = mint();

    // Keep dropper_guid strictly for CurrentInputStates (10-second dropper lock).
    // AAoCCargoActor::CharacterGuid registers/unregisters with client UActorTrackingSubsystem
    // on BeginPlay/EndPlay; using dropper_guid here would evict the player's own PlayerPawn_C.
    const std::optional<repl::GuidValue> dropper_guid = items::guid_of(crate.dropper_guid);
    const std::optional<repl::GuidValue> parsed_crate_guid = items::guid_of(crate.crate_guid);
    const bool valid_unique_crate_guid =
        parsed_crate_guid.has_value() &&
        (parsed_crate_guid->a | parsed_crate_guid->b | parsed_crate_guid->c | parsed_crate_guid->d) != 0u &&
        (!dropper_guid || !(*parsed_crate_guid == *dropper_guid));
    const repl::GuidValue crate_actor_guid = valid_unique_crate_guid
        ? *parsed_crate_guid
        : repl::GuidValue{
              static_cast<uint32_t>(actor_guid.ObjectId),
              static_cast<uint32_t>(actor_guid.ObjectId >> 32),
              0x43524154u,  // "CRAT"
              1u};

    // Subobject 1: Stats (UAoCStatsComponent) with MoveSpeedMult = 0.
    repl::Subobject stats_sub;
    stats_sub.guid = stats_guid;
    stats_sub.name = "Stats";
    stats_sub.checksum = kStatsCompChecksum;
    stats_sub.obj.schema = stats_schema;
    {
        repl::FastArrayState* arr = stats_sub.obj.arrays.get(*stats_schema, "StatRepInt32EveryoneProxy");
        if (!arr) {
            error = "UAoCStatsComponent lacks StatRepInt32EveryoneProxy";
            return std::nullopt;
        }
        repl::ElementState es;
        es.values[1] = repl::Value(repl::StatInt32Inst{kCargoMoveSpeedStat, 0u, false, 0u, 0u});
        if (!arr->add(std::move(es))) {
            error = "UAoCStatsComponent refused MoveSpeedMult entry";
            return std::nullopt;
        }
    }

    // Subobject 2: LootStorage (UItemStorageComponent), empty.
    repl::Subobject storage_sub;
    storage_sub.guid = storage_guid;
    storage_sub.name = "LootStorage";
    storage_sub.checksum = kLootStorageCompChecksum;
    storage_sub.obj.schema = storage_schema;

    // Subobject 3: LootComp (ULootComponent) pointing to LootStorage.
    repl::Subobject loot_sub;
    loot_sub.guid = loot_guid;
    loot_sub.name = "LootComp";
    loot_sub.checksum = kLootCompChecksum;
    loot_sub.obj.schema = loot_schema;
    if (!loot_sub.obj.state.set(*loot_schema, "ServerLootContainer", repl::Value(storage_guid))) {
        error = "ULootComponent refused ServerLootContainer";
        return std::nullopt;
    }

    // Subobject 4: InteractableComponent (UInteractableComponent) with ICD_CargoActor + Input 0 pickup + Input 1 crowbar break-open.
    repl::Subobject inter_sub;
    inter_sub.guid = inter_guid;
    inter_sub.name = "InteractableComponent";
    inter_sub.checksum = kInteractableCompChecksum;
    inter_sub.obj.schema = inter_schema;
    {
        const bool locked = (now_ms < crate.public_at_ms) && dropper_guid.has_value();
        repl::ArrayValue can_activate = build_can_activate(/*in0=*/true, /*in1=*/!locked);

        repl::ArrayValue input_data;
        input_data.elements.resize(4);
        {
            repl::ElementState& in0 = input_data.elements[0];
            in0.values[1] = repl::Value(repl::NameValue::plain("/Game/UI/Icons/InteractPrompt/TUI_Icon_Interaction_PickUpCrate"));
            in0.values[2] = repl::Value(repl::NameValue::plain("TUI_Icon_Interaction_PickUpCrate"));
            in0.values[6] = repl::Value::i64(kPidPickupCrate);
            in0.values[9] = repl::Value(repl::NameValue::plain("/Game/Characters/Animations/00_BASE/All_PickUpCrate_M_Montage"));
            in0.values[10] = repl::Value(repl::NameValue::plain("All_PickUpCrate_M_Montage"));
            repl::TextValue fail_msg;
            fail_msg.flags = 0;
            fail_msg.history = 0xFF;
            fail_msg.has_string = true;
            fail_msg.source = kInteractFailMessage;
            in0.values[25] = repl::Value(std::move(fail_msg));
        }
        // Leave Input 1 empty during the 10-second dropper lock so the UE5 client's loop over populated
        // InteractionInputData entries does not overwrite Input 0's bCanInteract=true with Input 1's Busy=false.
        if (!locked) {
            populate_crowbar_input(input_data.elements[1]);
        }

        std::vector<repl::GuidValue> state_guids;
        if (locked) state_guids.push_back(*dropper_guid);
        repl::ArrayValue states = build_input_states(locked ? kCrateInputIndividual : kCrateInputPublic, state_guids,
                                                     locked ? kCrateInputBusy : kCrateInputPublic);

        const bool inter_ok =
            inter_sub.obj.state.set(*inter_schema, "ComponentDefId.Guid", repl::Value::i64(kIcdCargoActor)) &&
            inter_sub.obj.state.set(*inter_schema, "CanInputActivate", repl::Value(std::move(can_activate))) &&
            inter_sub.obj.state.set(*inter_schema, "InteractionInputData", repl::Value(std::move(input_data))) &&
            inter_sub.obj.state.set(*inter_schema, "CurrentInputStates", repl::Value(std::move(states)));
        if (!inter_ok) {
            error = "UInteractableComponent refused ground crate state";
            return std::nullopt;
        }
    }

    WorldActor w;
    w.id = actor_guid.ObjectId;
    w.kind = ActorKind::Crate;
    w.x = crate.x;
    w.y = crate.y;
    w.z = crate.z;
    w.yaw_degrees = crate.yaw;
    w.label = "AoCCargoActor";
    w.crate.crate_guid = crate.crate_guid;
    w.npc.interact_component = inter_guid.ObjectId;
    w.npc.interact_def = kPidPickupCrate;
    w.npc.interactable_def = kIcdCargoActor;

    repl::Actor& a = w.actor;
    a.guid = actor_guid;
    a.obj.schema = cargo_schema;
    a.open.archetype = cargo_actor_archetype();
    a.open.level = bootstrap::persistent_level_export();
    a.open.spawn.location = repl::quantize_vector(10, crate.x, crate.y, crate.z);
    a.open.spawn.rotation = repl::Rot{0, spawns::util::angle16(crate.yaw), 0};

    const repl::ItemInstance crate_inst = items::to_instance(inventory_item_of_crate(crate), catalog);

    const bool actor_ok =
        a.obj.state.set(*cargo_schema, "AuthServerIDReplicated", repl::Value::u64(0)) &&
        a.obj.state.set(*cargo_schema, "RemoteRole", repl::Value::u64(1)) &&
        a.obj.state.set(*cargo_schema, "Role", repl::Value::u64(4)) &&
        a.obj.state.set(*cargo_schema, "CargoRecord", repl::Value::i64(crate.crate_record_id)) &&
        a.obj.state.set(*cargo_schema, "bCracked", repl::Value::boolean(false)) &&
        a.obj.state.set(*cargo_schema, "CrateItem", repl::Value(crate_inst)) &&
        a.obj.state.set(*cargo_schema, "LootComp", repl::Value(loot_guid)) &&
        a.obj.state.set(*cargo_schema, "LootStorage", repl::Value(storage_guid)) &&
        a.obj.state.set(*cargo_schema, "InteractableComponent", repl::Value(inter_guid)) &&
        a.obj.state.set(*cargo_schema, "Stats", repl::Value(stats_guid)) &&
        a.obj.state.set(*cargo_schema, "CharacterGuid.A", guid_word(crate_actor_guid.a)) &&
        a.obj.state.set(*cargo_schema, "CharacterGuid.B", guid_word(crate_actor_guid.b)) &&
        a.obj.state.set(*cargo_schema, "CharacterGuid.C", guid_word(crate_actor_guid.c)) &&
        a.obj.state.set(*cargo_schema, "CharacterGuid.D", guid_word(crate_actor_guid.d));
    if (!actor_ok) {
        error = "AAoCCargoActor refused one of its replicated properties";
        return std::nullopt;
    }

    a.subobjects.push_back(std::move(stats_sub));
    a.subobjects.push_back(std::move(storage_sub));
    a.subobjects.push_back(std::move(loot_sub));
    a.subobjects.push_back(std::move(inter_sub));
    return w;
}

bool set_cargo_public(repl::Actor& actor) {
    repl::Subobject* inter = find_subobject(actor, "UInteractableComponent");
    if (!inter || !inter->obj.schema) return false;
    repl::ArrayValue can_activate = build_can_activate(/*in0=*/true, /*in1=*/true);
    repl::ArrayValue states = build_input_states(kCrateInputPublic, {}, kCrateInputPublic);
    bool ok = inter->obj.state.set(*inter->obj.schema, "CanInputActivate", repl::Value(std::move(can_activate))) &&
              inter->obj.state.set(*inter->obj.schema, "CurrentInputStates", repl::Value(std::move(states)));
    if (const repl::Value* v = inter->obj.state.get(*inter->obj.schema, "InteractionInputData")) {
        if (const auto* arr = v->get_if<repl::ArrayValue>(); arr && arr->elements.size() >= 2) {
            repl::ArrayValue copy = *arr;
            populate_crowbar_input(copy.elements[1]);
            ok = ok && inter->obj.state.set(*inter->obj.schema, "InteractionInputData", repl::Value(std::move(copy)));
        }
    }
    return ok;
}

bool set_cargo_cracked(repl::Actor& actor, int top_rarity, bool has_equipment) {
    if (!actor.obj.schema) return false;
    if (!actor.obj.state.set(*actor.obj.schema, "bCracked", repl::Value::boolean(true))) return false;
    repl::Subobject* loot = find_subobject(actor, "ULootComponent");
    if (loot && loot->obj.schema) {
        if (!loot->obj.state.set(*loot->obj.schema, "bPublicLoot", repl::Value::boolean(true)) ||
            !loot->obj.state.set(*loot->obj.schema, "CosmeticData.TopRarity", repl::Value::u64(static_cast<uint64_t>(std::clamp(top_rarity, 0, 7)))) ||
            !loot->obj.state.set(*loot->obj.schema, "CosmeticData.bHasEquipment", repl::Value::boolean(has_equipment))) {
            return false;
        }
    }
    repl::Subobject* inter = find_subobject(actor, "UInteractableComponent");
    if (!inter || !inter->obj.schema) return false;
    repl::ArrayValue can_activate = build_can_activate(/*in0=*/true, /*in1=*/false);
    repl::ArrayValue states = build_input_states(kCrateInputPublic, {}, kCrateInputBusy);
    bool ok = inter->obj.state.set(*inter->obj.schema, "CanInputActivate", repl::Value(std::move(can_activate))) &&
              inter->obj.state.set(*inter->obj.schema, "CurrentInputStates", repl::Value(std::move(states)));
    if (const repl::Value* v = inter->obj.state.get(*inter->obj.schema, "InteractionInputData")) {
        if (const auto* arr = v->get_if<repl::ArrayValue>(); arr && !arr->elements.empty()) {
            repl::ArrayValue copy = *arr;
            repl::ElementState& in0 = copy.elements[0];
            in0.values.erase(1);    // clear stale pickup DisplayIcon.PackageName
            in0.values.erase(2);    // clear stale pickup DisplayIcon.AssetName
            in0.values[6] = repl::Value::i64(kPidCrateLootPile);
            in0.values.erase(9);    // clear stale pickup PointSpecificChannelAnimation.PackageName
            in0.values.erase(10);   // clear stale pickup PointSpecificChannelAnimation.AssetName
            in0.values[25] = repl::Value(repl::TextValue{});   // clear stale pickup FailMessage to FText::GetEmpty()
            // Clear Input 1 (crowbar break-open) so the UE5 interact loop keeps Input 0 loot prompt active when reopened.
            if (copy.elements.size() >= 2) {
                const bool had_in1_fail = copy.elements[1].values.count(25) != 0;
                copy.elements[1] = repl::ElementState{};
                if (had_in1_fail) {
                    copy.elements[1].values[25] = repl::Value(repl::TextValue{});   // FText::GetEmpty() for clean text delta
                }
            }
            ok = ok && inter->obj.state.set(*inter->obj.schema, "InteractionInputData", repl::Value(std::move(copy)));
        }
    }
    return ok;
}

bool update_cargo_loot_light(repl::Actor& actor, int top_rarity, bool has_equipment) {
    repl::Subobject* loot = find_subobject(actor, "ULootComponent");
    if (!loot || !loot->obj.schema) return false;
    return loot->obj.state.set(*loot->obj.schema, "CosmeticData.TopRarity", repl::Value::u64(static_cast<uint64_t>(std::clamp(top_rarity, 0, 7)))) &&
           loot->obj.state.set(*loot->obj.schema, "CosmeticData.bHasEquipment", repl::Value::boolean(has_equipment));
}

// ============================================================================
//  GroundCrates
// ============================================================================

GroundCrates::GroundCrates(ActorRegistry* registry, Minter mint, CatalogLookup catalog)
    : registry_(registry), mint_(std::move(mint)), catalog_(std::move(catalog)) {}

void GroundCrates::attach(CrateJobs* jobs, PositionSink* sink) {
    jobs_ = jobs;
    sink_ = sink;
    if (!jobs_ || !sink_) {
        expire_ticket_ = 0;
        reload_ticket_ = 0;
        reload_done_ = true;
    }
}

size_t GroundCrates::reload_from_sink(PositionSink* sink, int64_t now_ms) {
    if (!sink || !registry_) return 0;
    const svc::ListWorldCratesResult res = sink->list_world_crates(now_ms);
    if (res.status != svc::CallStatus::Ok) {
        if (res.status == svc::CallStatus::Unavailable || res.status == svc::CallStatus::Failed) {
            reload_done_ = false;
            next_reload_ms_ = now_ms;
            spdlog::warn("[crates] startup reload temporarily unavailable ({}: {}); will retry in background",
                         svc::call_status_name(res.status), res.reason);
        } else {
            reload_done_ = true;
            spdlog::warn("[crates] startup reload failed ({}: {}); starting with no persisted ground crates",
                         svc::call_status_name(res.status), res.reason);
        }
        return 0;
    }
    reload_done_ = true;
    size_t spawned = 0;
    for (const svc::WorldCrate& c : res.crates) {
        if (now_ms >= c.expires_at_ms) continue;
        if (by_guid_.count(c.crate_guid) != 0) continue;
        std::string err;
        if (spawn(c, now_ms, err) != 0) {
            ++spawned;
        } else {
            spdlog::warn("[crates] skipped persisted crate {}: {}", c.crate_guid, err);
        }
    }
    spdlog::info("[crates] reloaded {} ground crate(s) from database", spawned);
    return spawned;
}

uint64_t GroundCrates::spawn(const svc::WorldCrate& crate, int64_t now_ms, std::string& error) {
    error.clear();
    if (!registry_) {
        error = "no actor registry";
        return 0;
    }
    if (crate.crate_guid.empty()) {
        error = "empty crate_guid";
        return 0;
    }
    if (by_guid_.count(crate.crate_guid) != 0) {
        error = "crate_guid is already spawned";
        return 0;
    }
    auto actor = build_cargo_actor(crate, now_ms, mint_, error, catalog_ ? catalog_() : nullptr);
    if (!actor) return 0;
    const uint64_t actor_id = actor->id;
    const uint64_t inter_id = actor->npc.interact_component;
    FIntrepidNetworkGUID loot_storage_guid;
    if (const repl::Subobject* stor = find_subobject(actor->actor, "UItemStorageComponent")) {
        loot_storage_guid = stor->guid;
    }
    if (!registry_->add(std::move(*actor))) {
        error = "actor registry refused AAoCCargoActor";
        return 0;
    }
    GroundCrateEntry entry;
    entry.crate = crate;
    entry.actor_id = actor_id;
    entry.interactable_id = inter_id;
    entry.loot_storage_guid = loot_storage_guid;
    entry.public_flipped = (now_ms >= crate.public_at_ms) || !items::guid_of(crate.dropper_guid).has_value();
    by_guid_.emplace(crate.crate_guid, std::move(entry));
    by_actor_.emplace(actor_id, crate.crate_guid);
    return actor_id;
}

bool GroundCrates::despawn(const std::string& crate_guid) {
    const auto it = by_guid_.find(crate_guid);
    if (it == by_guid_.end()) return false;
    const uint64_t actor_id = it->second.actor_id;
    by_actor_.erase(actor_id);
    by_guid_.erase(it);
    if (registry_) registry_->remove(actor_id);
    return true;
}

const GroundCrateEntry* GroundCrates::find_by_actor(uint64_t actor_id) const {
    const auto it = by_actor_.find(actor_id);
    if (it == by_actor_.end()) return nullptr;
    return find_by_guid(it->second);
}

const GroundCrateEntry* GroundCrates::find_by_guid(const std::string& crate_guid) const {
    const auto it = by_guid_.find(crate_guid);
    return it == by_guid_.end() ? nullptr : &it->second;
}

bool GroundCrates::try_begin_claim(const std::string& crate_guid, const std::string& character_id) {
    const auto it = by_guid_.find(crate_guid);
    if (it == by_guid_.end() || it->second.claiming || it->second.cracked) return false;
    it->second.claiming = true;
    it->second.claiming_character_id = character_id;
    return true;
}

void GroundCrates::end_claim(const std::string& crate_guid, const std::string& character_id) {
    const auto it = by_guid_.find(crate_guid);
    if (it == by_guid_.end()) return;
    if (!character_id.empty() && it->second.claiming_character_id != character_id) return;
    it->second.claiming = false;
    it->second.claiming_character_id.clear();
}

bool GroundCrates::crack(const std::string& crate_guid, std::vector<CrackedLootStack> loot,
                         int top_rarity, bool has_equipment, int64_t loot_expires_at_ms) {
    const auto it = by_guid_.find(crate_guid);
    if (it == by_guid_.end() || it->second.cracked) return false;
    it->second.cracked = true;
    it->second.claiming = false;
    it->second.claiming_character_id.clear();
    it->second.public_flipped = true;
    it->second.loot = std::move(loot);
    it->second.loot_expires_at_ms = loot_expires_at_ms;
    if (registry_) {
        registry_->modify(it->second.actor_id, Change::State, [&](WorldActor& a) {
            a.npc.interact_def = kPidCrateLootPile;
            set_cargo_cracked(a.actor, top_rarity, has_equipment);
        });
    }
    return true;
}

const CrackedLootStack* GroundCrates::take_cracked_loot(uint64_t actor_id, size_t slot) {
    const auto ait = by_actor_.find(actor_id);
    if (ait == by_actor_.end()) return nullptr;
    const auto it = by_guid_.find(ait->second);
    if (it == by_guid_.end() || !it->second.cracked || slot >= it->second.loot.size()) return nullptr;
    CrackedLootStack& s = it->second.loot[slot];
    if (s.taken) return nullptr;
    s.taken = true;
    return &s;
}

bool GroundCrates::put_back_cracked_loot(uint64_t actor_id, size_t slot) {
    const auto ait = by_actor_.find(actor_id);
    if (ait == by_actor_.end()) return false;
    const auto it = by_guid_.find(ait->second);
    if (it == by_guid_.end() || !it->second.cracked || slot >= it->second.loot.size()) return false;
    it->second.loot[slot].taken = false;
    return true;
}

void GroundCrates::update_cracked_light(uint64_t actor_id, int top_rarity, bool has_equipment) {
    const auto ait = by_actor_.find(actor_id);
    if (ait == by_actor_.end() || !registry_) return;
    const auto it = by_guid_.find(ait->second);
    if (it == by_guid_.end() || !it->second.cracked) return;
    registry_->modify(actor_id, Change::State, [&](WorldActor& a) {
        update_cargo_loot_light(a.actor, top_rarity, has_equipment);
    });
}

void GroundCrates::local_set_personal_contents(const std::string& crate_guid, std::vector<svc::PersonalCrateContent> contents) {
    local_personal_crates_[crate_guid] = std::move(contents);
}

std::vector<svc::PersonalCrateContent> GroundCrates::local_get_personal_contents(const std::string& crate_guid) const {
    const auto it = local_personal_crates_.find(crate_guid);
    return it == local_personal_crates_.end() ? std::vector<svc::PersonalCrateContent>{} : it->second;
}

std::vector<svc::PersonalCrateContent> GroundCrates::local_take_personal_contents(const std::string& crate_guid) {
    const auto it = local_personal_crates_.find(crate_guid);
    if (it == local_personal_crates_.end()) return {};
    std::vector<svc::PersonalCrateContent> out = std::move(it->second);
    local_personal_crates_.erase(it);
    return out;
}

void GroundCrates::adopt_orphan(OrphanCrateOp op) {
    orphans_.push_back(std::move(op));
}

void GroundCrates::settle_orphans(int64_t now_ms) {
    if (orphans_.empty() || !jobs_) return;
    for (size_t i = 0; i < orphans_.size();) {
        CrateJobAnswer answer;
        if (!jobs_->take(orphans_[i].ticket, answer)) {
            ++i;
            continue;
        }
        OrphanCrateOp op = std::move(orphans_[i]);
        orphans_.erase(orphans_.begin() + static_cast<std::ptrdiff_t>(i));

        if (op.kind == CrateJobKind::Drop) {
            if (answer.status == svc::CallStatus::Ok) {
                if (by_guid_.count(op.crate.crate_guid) == 0 && now_ms < op.crate.expires_at_ms) {
                    std::string err;
                    if (spawn(op.crate, now_ms, err) == 0) {
                        spdlog::warn("[crates] orphan drop {} succeeded in database but actor did not spawn: {}", op.crate.crate_guid, err);
                    }
                }
                spdlog::info("[crates] settled orphan drop {} for character {} (replayed={})", op.crate.crate_guid, op.character_id, answer.replayed);
            } else if (!answer.undecided) {
                if (op.save_before_on_refusal && sink_) {
                    sink_->save_inventory(op.character_id, std::move(op.before_bags.items), std::move(op.before_bags.wallet),
                                          std::move(op.before_bags.jobs), std::move(op.before_bags.known_recipes),
                                          std::move(op.before_bags.warehouse), std::move(op.before_bags.effects));
                }
                spdlog::warn("[crates] orphan drop {} for character {} refused ({}: {})",
                             op.crate.crate_guid, op.character_id, svc::call_status_name(answer.status), answer.reason);
            } else {
                spdlog::critical("[crates] orphan drop {} for character {} ended undecided; leaving database untouched",
                                 op.crate.crate_guid, op.character_id);
            }
            jobs_->release(op.character_id);
            continue;
        }

        if (op.kind == CrateJobKind::PackPersonal || op.kind == CrateJobKind::UnpackPersonal) {
            if (answer.status != svc::CallStatus::Ok && !answer.undecided && op.save_before_on_refusal && sink_) {
                sink_->save_inventory(op.character_id, std::move(op.before_bags.items), std::move(op.before_bags.wallet),
                                      std::move(op.before_bags.jobs), std::move(op.before_bags.known_recipes),
                                      std::move(op.before_bags.warehouse), std::move(op.before_bags.effects));
            }
            jobs_->release(op.character_id);
            continue;
        }
        if (op.kind == CrateJobKind::Crack) {
            if (answer.status == svc::CallStatus::Ok && answer.crack_outcome == svc::WorldCrateCrackOutcome::Ok) {
                despawn(op.crate.crate_guid);
            } else {
                end_claim(op.crate.crate_guid, op.character_id);
                if (answer.status == svc::CallStatus::Ok &&
                    (answer.crack_outcome == svc::WorldCrateCrackOutcome::NotFound ||
                     answer.crack_outcome == svc::WorldCrateCrackOutcome::Expired)) {
                    despawn(op.crate.crate_guid);
                }
            }
            continue;
        }
        if (op.kind == CrateJobKind::FetchPersonal) {
            continue;
        }

        // Orphan Pickup
        if (answer.status == svc::CallStatus::Ok && answer.pickup_outcome == svc::WorldCratePickupOutcome::Ok) {
            despawn(op.crate.crate_guid);
            spdlog::info("[crates] settled orphan pickup {} for character {}", op.crate.crate_guid, op.character_id);
        } else if (answer.undecided) {
            end_claim(op.crate.crate_guid, op.character_id);
            spdlog::critical("[crates] orphan pickup {} for character {} ended undecided; leaving database untouched",
                             op.crate.crate_guid, op.character_id);
        } else {
            end_claim(op.crate.crate_guid, op.character_id);
            if (answer.status == svc::CallStatus::Ok &&
                (answer.pickup_outcome == svc::WorldCratePickupOutcome::NotFound ||
                 answer.pickup_outcome == svc::WorldCratePickupOutcome::Expired)) {
                despawn(op.crate.crate_guid);
            }
            if (op.save_before_on_refusal && sink_) {
                sink_->save_inventory(op.character_id, std::move(op.before_bags.items), std::move(op.before_bags.wallet),
                                      std::move(op.before_bags.jobs), std::move(op.before_bags.known_recipes),
                                      std::move(op.before_bags.warehouse), std::move(op.before_bags.effects));
            }
            spdlog::info("[crates] orphan pickup {} for character {} did not claim (status={}, outcome={})",
                         op.crate.crate_guid, op.character_id, svc::call_status_name(answer.status),
                         static_cast<int>(answer.pickup_outcome));
        }
        jobs_->release(op.character_id);
    }
}

void GroundCrates::settle_expire_job() {
    if (expire_ticket_ == 0 || !jobs_) return;
    CrateJobAnswer answer;
    if (!jobs_->take(expire_ticket_, answer)) return;
    expire_ticket_ = 0;
    if (answer.status != svc::CallStatus::Ok) {
        spdlog::warn("[crates] background expire sweep failed ({}: {})", svc::call_status_name(answer.status), answer.reason);
        return;
    }
    for (const std::string& guid : answer.expired_guids) {
        const auto it = by_guid_.find(guid);
        if (it != by_guid_.end() && !it->second.claiming) {
            despawn(guid);
            ++expired_count_;
        }
    }
}

void GroundCrates::settle_reload_job(int64_t now_ms) {
    if (reload_done_) return;
    if (!jobs_ || !sink_) return;
    if (reload_ticket_ != 0) {
        CrateJobAnswer answer;
        if (!jobs_->take(reload_ticket_, answer)) return;
        reload_ticket_ = 0;
        if (answer.status != svc::CallStatus::Ok) {
            next_reload_ms_ = now_ms + 5'000;
            spdlog::warn("[crates] background startup reload failed ({}: {}); retrying later",
                         svc::call_status_name(answer.status), answer.reason);
            return;
        }
        reload_done_ = true;
        size_t spawned = 0;
        for (const svc::WorldCrate& c : answer.reloaded_crates) {
            if (now_ms >= c.expires_at_ms) continue;
            if (by_guid_.count(c.crate_guid) != 0) continue;
            std::string err;
            if (spawn(c, now_ms, err) != 0) {
                ++spawned;
            } else {
                spdlog::warn("[crates] skipped persisted crate {}: {}", c.crate_guid, err);
            }
        }
        spdlog::info("[crates] background reload recovered {} ground crate(s) from database", spawned);
        return;
    }
    if (now_ms >= next_reload_ms_) {
        reload_ticket_ = jobs_->submit_reload(now_ms, sink_);
    }
}

void GroundCrates::tick(int64_t now_ms) {
    settle_orphans(now_ms);
    settle_reload_job(now_ms);
    settle_expire_job();

    std::vector<std::string> to_expire;
    std::vector<std::string> cracked_to_expire;
    for (auto& [guid, entry] : by_guid_) {
        if (entry.cracked) {
            if (entry.loot_expires_at_ms > 0 && now_ms >= entry.loot_expires_at_ms) {
                cracked_to_expire.push_back(guid);
            }
            continue;
        }
        if (!entry.public_flipped && now_ms >= entry.crate.public_at_ms) {
            if (registry_) {
                bool changed = false;
                registry_->modify(entry.actor_id, Change::State, [&](WorldActor& a) {
                    changed = set_cargo_public(a.actor);
                });
                if (changed) {
                    entry.public_flipped = true;
                    ++public_flips_;
                    spdlog::debug("[crates] crate {} (actor {}) dropper lock ended; now public", guid, entry.actor_id);
                }
            } else {
                entry.public_flipped = true;
            }
        }
        if (!entry.claiming && now_ms >= entry.crate.expires_at_ms) {
            to_expire.push_back(guid);
        }
    }

    for (const std::string& guid : cracked_to_expire) {
        if (despawn(guid)) {
            ++expired_count_;
            spdlog::info("[crates] cracked crate {} loot pile expired and despawned", guid);
        }
    }

    bool need_db_expire = false;
    for (const std::string& guid : to_expire) {
        if (despawn(guid)) {
            ++expired_count_;
            need_db_expire = true;
            spdlog::info("[crates] crate {} expired after 60 hours and despawned", guid);
        }
    }

    if (jobs_ && sink_ && expire_ticket_ == 0) {
        const bool periodic_due = !by_guid_.empty() && (last_expire_sweep_ms_ == 0 || now_ms - last_expire_sweep_ms_ >= kExpireSweepIntervalMs);
        if (need_db_expire || periodic_due) {
            last_expire_sweep_ms_ = now_ms;
            expire_ticket_ = jobs_->submit_expire(now_ms, sink_);
        }
    }
}

}  // namespace aoc::worldd::world
