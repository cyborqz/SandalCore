// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/position_saver.cpp
//
//  See position_saver.h.
// ============================================================================
#include "session/position_saver.h"

#include <spdlog/spdlog.h>

#include <algorithm>

namespace aoc { namespace worldd {

namespace {

/// True when `progress` carries only the two friend lists and would leave every other part of the character alone (what save_friend_lists builds).
bool friend_lists_only(const svc::Progress& progress) {
    svc::Progress rest = progress;
    rest.replace_friends = false;
    rest.friends.clear();
    rest.replace_friend_requests = false;
    rest.friend_requests.clear();
    return rest == svc::Progress{};
}

}  // namespace

CharacterSaver::CharacterSaver(svc::CharacterApi& api, Config config) : api_(api), config_(config), thread_([this] { run(); }) {}

CharacterSaver::~CharacterSaver() {
    if (!flush(config_.destructor_wait)) {
        std::lock_guard<std::mutex> lock(mu_);
        spdlog::warn("[saver] stopping with {} character(s) not saved", order_.size() + (in_flight_ ? 1 : 0));
    }
    {
        std::lock_guard<std::mutex> lock(mu_);
        stop_ = true;
        abandon_ = true;
    }
    cv_.notify_all();
    idle_cv_.notify_all();
    thread_.join();
}

void CharacterSaver::save(const std::string& character_id, const svc::Position& position) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) return;
        const auto it = entries_.find(character_id);
        if (it != entries_.end()) {
            if (it->second.position) ++replaced_;   // latest wins, in the older entry's place
            it->second.position = position;
            it->second.position_attempts = 0;
        } else {
            if (entries_.size() >= config_.max_queued) {
                const std::string oldest = std::move(order_.front());
                order_.pop_front();
                entries_.erase(oldest);
                ++dropped_;
                spdlog::error("[saver] {} characters are waiting: the oldest ({}) is dropped", config_.max_queued, oldest);
            }
            order_.push_back(character_id);
            Entry e;
            e.position = position;
            entries_.emplace(character_id, std::move(e));
        }
    }
    cv_.notify_one();
}

void CharacterSaver::save_inventory(const std::string& character_id, std::vector<svc::InventoryItem> items) {
    save_inventory_entry(character_id, std::move(items), std::nullopt);
}

void CharacterSaver::save_inventory(const std::string& character_id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet) {
    save_inventory_entry(character_id, std::move(items), std::move(wallet));
}

void CharacterSaver::save_inventory(const std::string& character_id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs) {
    save_inventory_entry(character_id, std::move(items), std::move(wallet), std::move(jobs));
}

void CharacterSaver::save_inventory(const std::string& character_id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                    std::vector<int64_t> known_recipes) {
    save_inventory_entry(character_id, std::move(items), std::move(wallet), std::move(jobs), std::move(known_recipes));
}

void CharacterSaver::save_inventory(const std::string& character_id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                    std::vector<int64_t> known_recipes, std::vector<svc::WarehouseItem> warehouse) {
    save_inventory_entry(character_id, std::move(items), std::move(wallet), std::move(jobs), std::move(known_recipes), std::move(warehouse));
}

void CharacterSaver::save_inventory(const std::string& character_id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                    std::vector<int64_t> known_recipes, std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> effects) {
    save_inventory_entry(character_id, std::move(items), std::move(wallet), std::move(jobs), std::move(known_recipes), std::move(warehouse), std::move(effects));
}

void CharacterSaver::save_inventory_entry(const std::string& character_id, std::vector<svc::InventoryItem> items, std::optional<std::vector<svc::WalletEntry>> wallet,
                                          std::optional<std::vector<svc::ProcessingJob>> jobs, std::optional<std::vector<int64_t>> known_recipes,
                                          std::optional<std::vector<svc::WarehouseItem>> warehouse, std::optional<std::vector<svc::SavedEffect>> effects) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) return;
        const auto it = entries_.find(character_id);
        if (it != entries_.end()) {
            if (it->second.inventory) ++replaced_;
            it->second.inventory = std::move(items);
            it->second.wallet = std::move(wallet);
            it->second.jobs = std::move(jobs);
            it->second.known_recipes = std::move(known_recipes);
            it->second.warehouse = std::move(warehouse);
            if (effects) it->second.effects = std::move(effects);   // (a save that does not name the kept effects leaves the queued ones as they are: it never clears them)
            it->second.inventory_attempts = 0;
        } else {
            if (entries_.size() >= config_.max_queued) {
                const std::string oldest = std::move(order_.front());
                order_.pop_front();
                entries_.erase(oldest);
                ++dropped_;
                spdlog::error("[saver] {} characters are waiting: the oldest ({}) is dropped", config_.max_queued, oldest);
            }
            order_.push_back(character_id);
            Entry e;
            e.inventory = std::move(items);
            e.wallet = std::move(wallet);
            e.jobs = std::move(jobs);
            e.known_recipes = std::move(known_recipes);
            e.warehouse = std::move(warehouse);
            e.effects = std::move(effects);
            entries_.emplace(character_id, std::move(e));
        }
    }
    cv_.notify_one();
}
// [C O A + Cyb]

void CharacterSaver::save_progress(const std::string& character_id, svc::Progress progress) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) return;
        const auto it = entries_.find(character_id);
        if (it != entries_.end()) {
            // A friend-lists save that lands while a full progress waits is merged into it: the two lists are the newer state, the level, the experience and
            // the rest are the queued progress's, so neither save is lost (finding 3).
            if (it->second.progress && friend_lists_only(progress) && !friend_lists_only(*it->second.progress)) {
                if (progress.replace_friends) {
                    it->second.progress->replace_friends = true;
                    it->second.progress->friends = std::move(progress.friends);
                }
                if (progress.replace_friend_requests) {
                    it->second.progress->replace_friend_requests = true;
                    it->second.progress->friend_requests = std::move(progress.friend_requests);
                }
                it->second.progress_attempts = 0;
                ++replaced_;
            } else {
                if (it->second.progress) ++replaced_;
                it->second.progress = std::move(progress);
                it->second.progress_attempts = 0;
            }
        } else {
            if (entries_.size() >= config_.max_queued) {
                const std::string oldest = std::move(order_.front());
                order_.pop_front();
                entries_.erase(oldest);
                ++dropped_;
                spdlog::error("[saver] {} characters are waiting: the oldest ({}) is dropped", config_.max_queued, oldest);
            }
            order_.push_back(character_id);
            Entry e;
            e.progress = std::move(progress);
            entries_.emplace(character_id, std::move(e));
        }
    }
    cv_.notify_one();
}

namespace {
/// Social, step 9: the keys of the guild saves in the characters' queue.  A guild is not a character: its key starts with one of these, and no character id
/// can (a character id is 32 hex digits).
constexpr const char* kGuildKey = "guild:";
constexpr const char* kGuildCooldownKey = "cooldown:";

/// A guild save that takes the place of an older one of the same guild that the service has not seen (still waiting, or being tried again): the newer state, to be
/// written over the version the older save was to write over.  The service still holds that version (the older save never reached it), so the newer save's own
/// version, which counts the older one as written, would be refused as stale.  A create that an update replaces stays a create; a disband that replaces a create
/// leaves nothing to write (nullopt).
std::optional<svc::Guild> guild_save_over(const svc::Guild& older, svc::Guild newer) {
    if (newer.disband && older.version == 0) return std::nullopt;
    newer.version = older.version;
    return newer;
}
}  // namespace

void CharacterSaver::save_guild(const svc::Guild& guild) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) return;
        const std::string key = std::string(kGuildKey) + guild.id;
        const auto it = entries_.find(key);
        if (it != entries_.end()) {
            // the latest state of the guild is the one to write, over the version the waiting save was to write over (the version check is the service's)
            const std::optional<svc::Guild> merged = it->second.guild ? guild_save_over(*it->second.guild, guild) : std::optional<svc::Guild>(guild);
            ++replaced_;
            if (!merged) {   // made and done away with before the service saw it
                entries_.erase(it);
                order_.erase(std::remove(order_.begin(), order_.end(), key), order_.end());
                idle_cv_.notify_all();   // (a flush may be waiting for exactly this entry)
            } else {
                it->second.guild = *merged;
                it->second.guild_attempts = 0;
            }
        } else {
            if (entries_.size() >= config_.max_queued) {
                const std::string oldest = std::move(order_.front());
                order_.pop_front();
                entries_.erase(oldest);
                ++dropped_;
                spdlog::error("[saver] {} saves are waiting: the oldest ({}) is dropped", config_.max_queued, oldest);
            }
            order_.push_back(key);
            Entry e;
            e.guild = guild;
            entries_.emplace(key, std::move(e));
        }
    }
    cv_.notify_one();
}

void CharacterSaver::save_guild_cooldown(const std::string& character_id, int64_t until_ms) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) return;
        const std::string key = std::string(kGuildCooldownKey) + character_id;
        const auto it = entries_.find(key);
        if (it != entries_.end()) {
            it->second.guild_cooldown = std::make_pair(character_id, until_ms);
            it->second.guild_cooldown_attempts = 0;
            ++replaced_;
        } else {
            if (entries_.size() >= config_.max_queued) {
                const std::string oldest = std::move(order_.front());
                order_.pop_front();
                entries_.erase(oldest);
                ++dropped_;
                spdlog::error("[saver] {} saves are waiting: the oldest ({}) is dropped", config_.max_queued, oldest);
            }
            order_.push_back(key);
            Entry e;
            e.guild_cooldown = std::make_pair(character_id, until_ms);
            entries_.emplace(key, std::move(e));
        }
    }
    cv_.notify_one();
}

svc::CharacterApi::CommodityTurnInsResult CharacterSaver::load_commodity_turnins(int32_t window_days) {
    try {
        return api_.get_commodity_turnins(window_days, 0);
    } catch (const std::exception& e) {
        spdlog::error("[saver] reading commodity turn-ins threw {}", e.what());
        return {};
    }
}

void CharacterSaver::save_commodity_turnin(int64_t node_guid, int64_t item_record_id, int32_t delta) {
    if (node_guid <= 0 || item_record_id <= 0 || delta <= 0) return;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (stop_) return;
        const std::string key = "turnin:" + std::to_string(node_guid) + ":" + std::to_string(item_record_id);
        const auto it = entries_.find(key);
        if (it != entries_.end() && it->second.commodity_turnin) {
            it->second.commodity_turnin->delta += delta;
            it->second.commodity_turnin_attempts = 0;
        } else if (it != entries_.end()) {
            it->second.commodity_turnin = Entry::CommodityTurnIn{node_guid, item_record_id, delta};
            it->second.commodity_turnin_attempts = 0;
        } else {
            if (entries_.size() >= config_.max_queued) {
                const std::string oldest = std::move(order_.front());
                order_.pop_front();
                entries_.erase(oldest);
                ++dropped_;
                spdlog::error("[saver] {} saves are waiting: the oldest ({}) is dropped", config_.max_queued, oldest);
            }
            order_.push_back(key);
            Entry e;
            e.commodity_turnin = Entry::CommodityTurnIn{node_guid, item_record_id, delta};
            entries_.emplace(key, std::move(e));
        }
    }
    cv_.notify_one();
}

svc::CallStatus CharacterSaver::create_guild_now(const svc::Guild& guild) {
    try {
        return api_.save_guild(guild);
    } catch (const std::exception& e) {
        spdlog::error("[saver] creating the guild {} threw {}", guild.name, e.what());
    }
    return svc::CallStatus::Unavailable;
}

bool CharacterSaver::pending_ignored_names(const std::string& character_id, std::vector<std::string>& players, std::vector<std::string>& guilds) {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = entries_.find(character_id);
    if (it == entries_.end() || !it->second.progress || !it->second.progress->replace_ignored_names) return false;
    players = it->second.progress->ignored_character_names;
    guilds = it->second.progress->ignored_guild_names;
    return true;
}

bool CharacterSaver::pending_friends(const std::string& character_id, std::vector<svc::Friend>& friends, std::vector<svc::FriendRequest>& requests) {
    std::lock_guard<std::mutex> lock(mu_);
    const auto it = entries_.find(character_id);
    if (it == entries_.end() || !it->second.progress || !it->second.progress->replace_friends || !it->second.progress->replace_friend_requests) return false;
    friends = it->second.progress->friends;
    requests = it->second.progress->friend_requests;
    return true;
}

svc::CharacterResult CharacterSaver::character_by_name(const std::string& name) { return api_.get_character_by_name(name); }

svc::CharacterResult CharacterSaver::character_by_id(const std::string& id) {
    {
        // One path per character: the read waits until the progress this saver still holds for the character (queued, or in the worker now) is written, so a
        // change made from what it reads keeps what the change before it wrote (review finding 1).
        std::unique_lock<std::mutex> lock(mu_);
        idle_cv_.wait(lock, [this, &id] {
            if (in_flight_ && in_flight_progress_ && in_flight_character_ == id) return false;
            const auto it = entries_.find(id);
            return it == entries_.end() || !it->second.progress;
        });
    }
    return api_.get_character(id);
}

void CharacterSaver::save_friend_lists(const std::string& character_id, std::vector<svc::Friend> friends, std::vector<svc::FriendRequest> requests) {
    svc::Progress p;
    p.replace_friends = true;
    p.friends = std::move(friends);
    p.replace_friend_requests = true;
    p.friend_requests = std::move(requests);
    save_progress(character_id, std::move(p));
}

svc::MailsResult CharacterSaver::load_mails(const std::string& character_id) {
    try {
        return api_.load_mails(character_id);
    } catch (const std::exception& e) {
        spdlog::error("[saver] loading the mail of {} threw {}", character_id, e.what());
        return {};
    }
}

svc::MailSaveResult CharacterSaver::save_mail(const std::string& character_id, const svc::Mail& mail) {
    try {
        return api_.save_mail(character_id, mail);
    } catch (const std::exception& e) {
        spdlog::error("[saver] saving the mail {} of {} threw {}", mail.id, character_id, e.what());
        return {};
    }
}

svc::MailResult CharacterSaver::create_mail(const std::string& character_id, const svc::NewMail& mail) {
    try {
        return api_.create_mail(character_id, mail);
    } catch (const std::exception& e) {
        spdlog::error("[saver] creating the mail of {} threw {}", character_id, e.what());
        return {};
    }
}

bool CharacterSaver::claim_the_inventory_write(const std::string& character_id) {
    std::unique_lock<std::mutex> lock(mu_);
    if (stop_ || abandon_) return false;
    // only an inventory write of this character can overwrite the claim; a position or progress write does not wait
    idle_cv_.wait(lock, [this, &character_id] {
        return stop_ || abandon_ || !(in_flight_ && in_flight_inventory_ && in_flight_character_ == character_id);
    });
    if (stop_ || abandon_) return false;
    // the caller's bag is the newer one: a queued inventory of this character is dropped, so the worker cannot write it after this save
    const auto it = entries_.find(character_id);
    if (it != entries_.end()) {
        it->second.inventory.reset();
        it->second.wallet.reset();
        it->second.jobs.reset();
        it->second.known_recipes.reset();
        it->second.warehouse.reset();
        it->second.effects.reset();
        it->second.inventory_attempts = 0;
    }
    return true;
}

bool CharacterSaver::drain_the_inventory_write(const std::string& character_id) {
    std::unique_lock<std::mutex> lock(mu_);
    if (stop_ || abandon_) return false;
    // Wait until any in-flight or queued SaveInventory for this character finishes on the saver thread,
    // so Postgres reflects the latest pre-op inventory (e.g., an earlier Equipment slot 53 removal)
    // and no queued SaveInventory is dropped if the crate RPC is refused.
    idle_cv_.wait(lock, [this, &character_id] {
        if (stop_ || abandon_) return true;
        if (in_flight_ && in_flight_inventory_ && in_flight_character_ == character_id) return false;
        const auto it = entries_.find(character_id);
        return it == entries_.end() || !it->second.inventory;
    });
    return !(stop_ || abandon_);
}

bool CharacterSaver::drain_guild_war_prereqs(const std::string& character_id,
                                             const std::string& declaring_guild_id,
                                             const std::string& target_guild_id) {
    const std::string ka = declaring_guild_id.empty() ? std::string() : (std::string(kGuildKey) + declaring_guild_id);
    const std::string kb = target_guild_id.empty() ? std::string() : (std::string(kGuildKey) + target_guild_id);
    std::unique_lock<std::mutex> lock(mu_);
    if (stop_ || abandon_) return false;
    idle_cv_.wait(lock, [this, &character_id, &ka, &kb] {
        if (stop_ || abandon_) return true;
        if (in_flight_) {
            if (in_flight_inventory_ && in_flight_character_ == character_id) return false;
            if ((!ka.empty() && in_flight_character_ == ka) || (!kb.empty() && in_flight_character_ == kb)) return false;
        }
        const auto cit = entries_.find(character_id);
        if (cit != entries_.end() && cit->second.inventory) return false;
        if (!ka.empty()) {
            const auto git = entries_.find(ka);
            if (git != entries_.end() && git->second.guild) return false;
        }
        if (!kb.empty()) {
            const auto git = entries_.find(kb);
            if (git != entries_.end() && git->second.guild) return false;
        }
        return true;
    });
    return !(stop_ || abandon_);
}

bool CharacterSaver::claim_two_inventory_writes(const std::string& a, const std::string& b) {
    std::unique_lock<std::mutex> lock(mu_);
    if (stop_ || abandon_) return false;
    idle_cv_.wait(lock, [this, &a, &b] {
        return stop_ || abandon_ ||
               !(in_flight_ && in_flight_inventory_ && (in_flight_character_ == a || in_flight_character_ == b));
    });
    if (stop_ || abandon_) return false;
    auto drop_queued = [this](const std::string& id) {
        const auto it = entries_.find(id);
        if (it == entries_.end()) return;
        it->second.inventory.reset();
        it->second.wallet.reset();
        it->second.jobs.reset();
        it->second.known_recipes.reset();
        it->second.warehouse.reset();
        it->second.effects.reset();
        it->second.inventory_attempts = 0;
    };
    drop_queued(a);
    drop_queued(b);
    return true;
}

svc::CommitTradeResult CharacterSaver::commit_player_trade_now(const svc::CommitTradeRequest& request) {
    svc::CommitTradeResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!claim_two_inventory_writes(request.side_a.character_id, request.side_b.character_id)) return result;
    try {
        result = api_.commit_player_trade(request);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            inventories_saved_ += 2;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] player trade {} ({}, {}) threw {}", request.trade_id,
                      request.side_a.character_id, request.side_b.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::DropWorldCrateResult CharacterSaver::drop_world_crate_now(const svc::DropWorldCrateRequest& request) {
    svc::DropWorldCrateResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!drain_the_inventory_write(request.character_id)) return result;
    try {
        result = api_.drop_world_crate(request);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] ground crate drop {} ({}) threw {}", request.crate.crate_guid, request.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::PickupWorldCrateResult CharacterSaver::pickup_world_crate_now(const svc::PickupWorldCrateRequest& request) {
    svc::PickupWorldCrateResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!drain_the_inventory_write(request.character_id)) return result;
    try {
        result = api_.pickup_world_crate(request);
        if (result.status == svc::CallStatus::Ok && result.outcome == svc::WorldCratePickupOutcome::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] ground crate pickup {} ({}) threw {}", request.crate_guid, request.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::ListWorldCratesResult CharacterSaver::list_world_crates(int64_t now_ms) {
    try {
        return api_.list_world_crates(now_ms);
    } catch (const std::exception& e) {
        spdlog::error("[saver] listing world crates threw {}", e.what());
        return {};
    }
}

svc::ExpireWorldCratesResult CharacterSaver::expire_world_crates_now(int64_t now_ms) {
    try {
        return api_.expire_world_crates(now_ms);
    } catch (const std::exception& e) {
        spdlog::error("[saver] expiring world crates threw {}", e.what());
        svc::ExpireWorldCratesResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::FetchPersonalCrateResult CharacterSaver::fetch_personal_crate_now(const std::string& crate_guid) {
    try {
        return api_.fetch_personal_crate(crate_guid);
    } catch (const std::exception& e) {
        spdlog::error("[saver] fetching personal crate {} threw {}", crate_guid, e.what());
        svc::FetchPersonalCrateResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::PackPersonalCrateResult CharacterSaver::pack_personal_crate_now(const svc::PackPersonalCrateRequest& request) {
    svc::PackPersonalCrateResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!drain_the_inventory_write(request.character_id)) return result;
    try {
        result = api_.pack_personal_crate(request);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] personal crate pack {} ({}) threw {}", request.crate_guid, request.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::UnpackPersonalCrateResult CharacterSaver::unpack_personal_crate_now(const svc::UnpackPersonalCrateRequest& request) {
    svc::UnpackPersonalCrateResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!drain_the_inventory_write(request.character_id)) return result;
    try {
        result = api_.unpack_personal_crate(request);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] personal crate unpack {} ({}) threw {}", request.crate_guid, request.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::CrackWorldCrateResult CharacterSaver::crack_world_crate_now(const svc::CrackWorldCrateRequest& request) {
    try {
        return api_.crack_world_crate(request);
    } catch (const std::exception& e) {
        spdlog::error("[saver] cracking world crate {} threw {}", request.crate_guid, e.what());
        svc::CrackWorldCrateResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::DeclareGuildWarResult CharacterSaver::declare_guild_war_now(const svc::DeclareGuildWarRequest& request) {
    svc::DeclareGuildWarResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!drain_guild_war_prereqs(request.character_id, request.war.declaring_guild_id, request.war.target_guild_id)) return result;
    try {
        result = api_.declare_guild_war(request);
        if (result.status == svc::CallStatus::Ok && request.update_inventory) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] guild war declare {} ({}) threw {}", request.war.war_guid, request.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::UpdateGuildWarStateResult CharacterSaver::update_guild_war_state_now(const svc::UpdateGuildWarStateRequest& request) {
    try {
        return api_.update_guild_war_state(request);
    } catch (const std::exception& e) {
        spdlog::error("[saver] guild war state {} threw {}", request.war_guid, e.what());
        svc::UpdateGuildWarStateResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::FlushGuildWarStatsResult CharacterSaver::flush_guild_war_stats_now(const svc::FlushGuildWarStatsRequest& request) {
    try {
        return api_.flush_guild_war_stats(request);
    } catch (const std::exception& e) {
        spdlog::error("[saver] guild war stats {} threw {}", request.war_guid, e.what());
        svc::FlushGuildWarStatsResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::FinishGuildWarResult CharacterSaver::finish_guild_war_now(const svc::FinishGuildWarRequest& request) {
    try {
        return api_.finish_guild_war(request);
    } catch (const std::exception& e) {
        spdlog::error("[saver] guild war finish {} threw {}", request.war_guid, e.what());
        svc::FinishGuildWarResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::ListGuildWarsResult CharacterSaver::list_guild_wars(int64_t now_ms, int64_t charge_recovery_ms,
                                                         const std::string& guild_id, bool include_history) {
    try {
        return api_.list_guild_wars(now_ms, charge_recovery_ms, guild_id, include_history);
    } catch (const std::exception& e) {
        spdlog::error("[saver] listing guild wars threw {}", e.what());
        svc::ListGuildWarsResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::ListGuildWarHistoryResult CharacterSaver::list_guild_war_history_now(const svc::ListGuildWarHistoryRequest& request) {
    try {
        return api_.list_guild_war_history(request);
    } catch (const std::exception& e) {
        spdlog::error("[saver] listing guild war history threw {}", e.what());
        svc::ListGuildWarHistoryResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::GetGuildWarPlayerStatsResult CharacterSaver::get_guild_war_player_stats_now(const std::string& war_guid, const std::string& character_id) {
    try {
        return api_.get_guild_war_player_stats(war_guid, character_id);
    } catch (const std::exception& e) {
        spdlog::error("[saver] getting guild war player stats ({}, {}) threw {}", war_guid, character_id, e.what());
        svc::GetGuildWarPlayerStatsResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::ListGuildOrgWarStatsResult CharacterSaver::list_guild_org_war_stats_now(int32_t war_type, int32_t limit) {
    try {
        return api_.list_guild_org_war_stats(war_type, limit);
    } catch (const std::exception& e) {
        spdlog::error("[saver] listing guild org war stats threw {}", e.what());
        svc::ListGuildOrgWarStatsResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::RemoveGuildWarChargesResult CharacterSaver::remove_guild_war_charges_now(const svc::RemoveGuildWarChargesRequest& request) {
    try {
        return api_.remove_guild_war_charges(request);
    } catch (const std::exception& e) {
        spdlog::error("[saver] removing guild war charges threw {}", e.what());
        svc::RemoveGuildWarChargesResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::MailClaimResult CharacterSaver::claim_mail_items(const std::string& character_id, const std::vector<svc::MailClaim>& claims, std::vector<svc::InventoryItem> items,
                                                      std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> known_recipes,
                                                      std::vector<svc::WarehouseItem> warehouse) {
    return claim_mail(character_id, claims, {}, std::move(items), std::move(wallet), std::move(jobs), std::move(known_recipes), std::move(warehouse));
}

svc::MailClaimResult CharacterSaver::claim_mail(const std::string& character_id, const std::vector<svc::MailClaim>& claims, const std::vector<svc::MoneyClaim>& money_mails,
                                                std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                                std::vector<int64_t> known_recipes, std::vector<svc::WarehouseItem> warehouse) {
    svc::MailClaimResult result;
    result.status = svc::CallStatus::Unavailable;
    if (!claim_the_inventory_write(character_id)) return result;
    try {
        result = api_.claim_mail(character_id, claims, money_mails, items, wallet, jobs, known_recipes, warehouse);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] the mail claim of {} threw {}", character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        return result;
    }
}

bool CharacterSaver::claim_character_writes(const std::string& character_id, bool bags, bool progress) {
    std::unique_lock<std::mutex> lock(mu_);
    if (stop_ || abandon_) return false;
    // a write of the kinds the call replaces that is running now finishes first (the whole entry's flags stay set until it is done)
    idle_cv_.wait(lock, [this, &character_id, bags, progress] {
        return stop_ || abandon_ || !(in_flight_ && in_flight_character_ == character_id && ((bags && in_flight_inventory_) || (progress && in_flight_progress_)));
    });
    if (stop_ || abandon_) return false;
    // the call's data is the newer: the queued older saves of those kinds are dropped, so the worker cannot write them after the commit
    const auto it = entries_.find(character_id);
    if (it != entries_.end()) {
        if (bags) {
            it->second.inventory.reset();
            it->second.wallet.reset();
            it->second.jobs.reset();
            it->second.known_recipes.reset();
            it->second.warehouse.reset();
            it->second.inventory_attempts = 0;
        }
        if (progress) {
            it->second.progress.reset();
            it->second.progress_attempts = 0;
        }
    }
    return true;
}

bool CharacterSaver::character_busy(const std::string& character_id) const {
    std::lock_guard<std::mutex> lock(mu_);
    if (abandon_) return false;
    return (in_flight_ && in_flight_character_ == character_id) || entries_.count(character_id) != 0;
}

svc::MarketListingsResult CharacterSaver::list_market_listings() {
    try {
        return api_.list_market_listings();
    } catch (const std::exception& e) {
        spdlog::error("[saver] reading the market listings threw {}", e.what());
        return {};
    }
}

svc::MarketSaveResult CharacterSaver::save_inventory_and_listing_now(const std::string& character_id, std::vector<svc::InventoryItem> items,
                                                                     std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                                                     std::vector<int64_t> known_recipes, std::vector<svc::WarehouseItem> warehouse,
                                                                     const svc::MarketListing& listing) {
    if (!claim_the_inventory_write(character_id)) return svc::MarketSaveResult{svc::CallStatus::Unavailable, "the saver is stopping"};
    try {
        const svc::MarketSaveResult result = api_.save_inventory_and_listing(character_id, items, wallet, jobs, known_recipes, warehouse, listing);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] the market listing save of {} threw {}", character_id, e.what());
        return svc::MarketSaveResult{svc::CallStatus::Unavailable, "the call threw"};
    }
}

svc::CitizenshipSaveResult CharacterSaver::save_inventory_and_citizenship_now(const std::string& character_id, std::vector<svc::InventoryItem> items,
                                                                              std::vector<svc::WalletEntry> wallet, std::vector<svc::ProcessingJob> jobs,
                                                                              std::vector<int64_t> known_recipes, std::vector<svc::WarehouseItem> warehouse,
                                                                              const svc::Citizenship& citizenship) {
    if (!claim_the_inventory_write(character_id)) return svc::CitizenshipSaveResult{svc::CallStatus::Unavailable, "the saver is stopping"};
    try {
        const svc::CitizenshipSaveResult result = api_.save_inventory_and_citizenship(character_id, items, wallet, jobs, known_recipes, warehouse, citizenship);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] the citizenship save of {} threw {}", character_id, e.what());
        return svc::CitizenshipSaveResult{svc::CallStatus::Unavailable, "the call threw"};
    }
}

svc::QuestSaveResult CharacterSaver::save_inventory_and_quests_now(const std::string& character_id, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                                                                   std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> known_recipes, std::vector<svc::WarehouseItem> warehouse,
                                                                   const svc::QuestXp* xp, const svc::SavedQuestLog& log, const svc::QuestSaveExtra* extra) {
    svc::QuestSaveResult stopping;
    stopping.status = svc::CallStatus::Unavailable;
    stopping.reason = "the saver is stopping";
    // the call writes the whole bags and the level and experience row: a running write of those kinds ends first, and the queued older ones are dropped (the session writes its progress
    // again after the call, as it does after a node action's)
    if (!claim_character_writes(character_id, /*bags=*/true, /*progress=*/xp != nullptr)) return stopping;
    try {
        const svc::QuestSaveResult result = api_.save_inventory_and_quests(character_id, items, wallet, jobs, known_recipes, warehouse, xp, log, extra);
        if (result.status == svc::CallStatus::Ok) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] the quest save of {} threw {}", character_id, e.what());
        svc::QuestSaveResult threw;
        threw.status = svc::CallStatus::Unavailable;
        threw.reason = "the call threw";
        return threw;
    }
}

svc::BuyResult CharacterSaver::buy_listing_now(const svc::BuyRequest& request) {
    svc::BuyResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!claim_the_inventory_write(request.character_id)) return result;
    try {
        result = api_.buy_listing(request);
        if (result.status == svc::CallStatus::Ok && svc::market_outcome_stored(result.outcome)) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] the market purchase of {} threw {}", request.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::RemoveResult CharacterSaver::remove_listing_now(const svc::RemoveRequest& request) {
    svc::RemoveResult result;
    result.status = svc::CallStatus::Unavailable;
    result.reason = "the saver is stopping";
    if (!claim_the_inventory_write(request.character_id)) return result;
    try {
        result = api_.remove_listing(request);
        if (result.status == svc::CallStatus::Ok && svc::market_outcome_stored(result.outcome)) {
            std::lock_guard<std::mutex> lock(mu_);
            ++inventories_saved_;
        }
        return result;
    } catch (const std::exception& e) {
        spdlog::error("[saver] the market removal of {} threw {}", request.character_id, e.what());
        result = {};
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::ExpireResult CharacterSaver::expire_listing_now(const std::string& listing_id, const std::string& item_name) {
    try {
        return api_.expire_listing(listing_id, item_name);
    } catch (const std::exception& e) {
        spdlog::error("[saver] the market expiry of listing {} threw {}", listing_id, e.what());
        svc::ExpireResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

svc::StorefrontResult CharacterSaver::set_storefront_now(const svc::StorefrontRequest& request) {
    try {
        return api_.set_storefront(request);
    } catch (const std::exception& e) {
        spdlog::error("[saver] the storefront description of {} at node {} threw {}", request.character_id, request.node, e.what());
        svc::StorefrontResult result;
        result.status = svc::CallStatus::Unavailable;
        result.reason = "the call threw";
        return result;
    }
}

bool CharacterSaver::flush(std::chrono::milliseconds max_wait) {
    std::unique_lock<std::mutex> lock(mu_);
    return idle_cv_.wait_for(lock, max_wait, [this] { return (order_.empty() && !in_flight_) || abandon_; }) && order_.empty() && !in_flight_;
}

size_t CharacterSaver::saved() const { std::lock_guard<std::mutex> l(mu_); return saved_; }
size_t CharacterSaver::inventories_saved() const { std::lock_guard<std::mutex> l(mu_); return inventories_saved_; }
size_t CharacterSaver::progress_saved() const { std::lock_guard<std::mutex> l(mu_); return progress_saved_; }
size_t CharacterSaver::failed() const { std::lock_guard<std::mutex> l(mu_); return failed_; }
size_t CharacterSaver::dropped() const { std::lock_guard<std::mutex> l(mu_); return dropped_; }
size_t CharacterSaver::replaced() const { std::lock_guard<std::mutex> l(mu_); return replaced_; }
size_t CharacterSaver::queued() const { std::lock_guard<std::mutex> l(mu_); return order_.size(); }

void CharacterSaver::run() {
    std::unique_lock<std::mutex> lock(mu_);
    for (;;) {
        cv_.wait(lock, [this] { return stop_ || !order_.empty(); });
        if (abandon_ || order_.empty()) return;   // stopping: with nothing left, or left behind on purpose
        const std::string id = std::move(order_.front());
        order_.pop_front();
        const auto it = entries_.find(id);
        Entry entry = std::move(it->second);
        entries_.erase(it);
        in_flight_ = true;
        in_flight_character_ = id;
        in_flight_progress_ = entry.progress.has_value();
        in_flight_inventory_ = entry.inventory.has_value();
        lock.unlock();
        svc::CallStatus position_status = svc::CallStatus::Ok, inventory_status = svc::CallStatus::Ok, progress_status = svc::CallStatus::Ok;
        if (entry.position) {
            position_status = svc::CallStatus::Failed;
            try {
                position_status = api_.save_position(id, *entry.position);
            } catch (const std::exception& e) {
                spdlog::error("[saver] saving the position of {} threw {}", id, e.what());
            }
        }
        if (entry.progress) {
            progress_status = svc::CallStatus::Failed;
            try {
                progress_status = api_.save_progress(id, *entry.progress);
            } catch (const std::exception& e) {
                spdlog::error("[saver] saving the progress of {} threw {}", id, e.what());
            }
        }
        if (entry.inventory) {
            inventory_status = svc::CallStatus::Failed;
            try {
                inventory_status = entry.wallet && entry.jobs && entry.known_recipes && entry.warehouse && entry.effects ? api_.save_inventory(id, *entry.inventory, *entry.wallet, *entry.jobs, *entry.known_recipes, *entry.warehouse, *entry.effects)
                                   : entry.wallet && entry.jobs && entry.known_recipes && entry.warehouse ? api_.save_inventory(id, *entry.inventory, *entry.wallet, *entry.jobs, *entry.known_recipes, *entry.warehouse)
                                   : entry.wallet && entry.jobs && entry.known_recipes ? api_.save_inventory(id, *entry.inventory, *entry.wallet, *entry.jobs, *entry.known_recipes)
                                   : entry.wallet && entry.jobs   ? api_.save_inventory(id, *entry.inventory, *entry.wallet, *entry.jobs)
                                   : entry.wallet              ? api_.save_inventory(id, *entry.inventory, *entry.wallet)
                                                               : api_.save_inventory(id, *entry.inventory);
            } catch (const std::exception& e) {
                spdlog::error("[saver] saving the inventory of {} threw {}", id, e.what());
            }
        }
        svc::CallStatus guild_status = svc::CallStatus::Ok, cooldown_status = svc::CallStatus::Ok, turnin_status = svc::CallStatus::Ok;
        if (entry.guild) {
            guild_status = svc::CallStatus::Failed;
            try {
                guild_status = api_.save_guild(*entry.guild);
            } catch (const std::exception& e) {
                spdlog::error("[saver] saving the guild {} threw {}", entry.guild->name, e.what());
            }
        }
        if (entry.guild_cooldown) {
            cooldown_status = svc::CallStatus::Failed;
            try {
                cooldown_status = api_.save_guild_cooldown(entry.guild_cooldown->first, entry.guild_cooldown->second);
            } catch (const std::exception& e) {
                spdlog::error("[saver] saving the guild cooldown of {} threw {}", entry.guild_cooldown->first, e.what());
            }
        }
        int32_t sent_turnin = 0;
        if (entry.commodity_turnin) {
            constexpr int32_t kMaxTurnInChunk = 1000;
            turnin_status = svc::CallStatus::Ok;
            while (entry.commodity_turnin->delta > 0) {
                const int32_t chunk = std::min(entry.commodity_turnin->delta, kMaxTurnInChunk);
                turnin_status = svc::CallStatus::Failed;
                try {
                    turnin_status = api_.record_commodity_turnin(entry.commodity_turnin->node_guid, entry.commodity_turnin->item_record_id, chunk).status;
                } catch (const std::exception& e) {
                    spdlog::error("[saver] recording commodity turn-in (node {}, item {}) threw {}", entry.commodity_turnin->node_guid, entry.commodity_turnin->item_record_id, e.what());
                }
                if (turnin_status != svc::CallStatus::Ok) break;
                entry.commodity_turnin->delta -= chunk;
                sent_turnin += chunk;
            }
        }
        lock.lock();
        // in_flight_ stays set through the pause before a retry: flush() must not report an empty queue while one is due
        bool retry_position = false, retry_inventory = false, retry_progress = false, retry_guild = false, retry_cooldown = false, retry_turnin = false;
        if (entry.commodity_turnin) {
            switch (turnin_status) {
                case svc::CallStatus::Ok:
                    spdlog::debug("[saver] commodity turn-in saved (node {}, item {}, +{})", entry.commodity_turnin->node_guid, entry.commodity_turnin->item_record_id, sent_turnin);
                    break;
                case svc::CallStatus::Unavailable:
                    if (++entry.commodity_turnin_attempts < config_.max_attempts && !stop_) {
                        spdlog::warn("[saver] commodity turn-in (node {}, item {}): service unavailable, try {} of {}", entry.commodity_turnin->node_guid,
                                     entry.commodity_turnin->item_record_id, entry.commodity_turnin_attempts + 1, config_.max_attempts);
                        retry_turnin = true;
                        break;
                    }
                    [[fallthrough]];
                default:
                    ++failed_;
                    spdlog::error("[saver] commodity turn-in (node {}, item {}) could not be saved ({}): given up", entry.commodity_turnin->node_guid,
                                  entry.commodity_turnin->item_record_id, svc::call_status_name(turnin_status));
                    break;
            }
        }
        if (entry.guild) {
            switch (guild_status) {
                case svc::CallStatus::Ok:
                    spdlog::debug("[saver] guild {} ({}): saved, version {}", entry.guild->name, entry.guild->id, entry.guild->version);
                    break;
                case svc::CallStatus::Unavailable:
                    if (++entry.guild_attempts < config_.max_attempts && !stop_) {
                        spdlog::warn("[saver] guild {}: the character service is unavailable: guild try {} of {}", entry.guild->name, entry.guild_attempts + 1,
                                     config_.max_attempts);
                        retry_guild = true;
                        break;
                    }
                    [[fallthrough]];
                default:
                    ++failed_;
                    spdlog::error("[saver] guild {}: the guild could not be saved ({}): given up", entry.guild->name, svc::call_status_name(guild_status));
                    break;
            }
        }
        if (entry.guild_cooldown) {
            switch (cooldown_status) {
                case svc::CallStatus::Ok:
                    spdlog::debug("[saver] {}: guild cooldown saved ({})", entry.guild_cooldown->first, entry.guild_cooldown->second);
                    break;
                case svc::CallStatus::Unavailable:
                    if (++entry.guild_cooldown_attempts < config_.max_attempts && !stop_) {
                        spdlog::warn("[saver] {}: the character service is unavailable: guild cooldown try {} of {}", entry.guild_cooldown->first,
                                     entry.guild_cooldown_attempts + 1, config_.max_attempts);
                        retry_cooldown = true;
                        break;
                    }
                    [[fallthrough]];
                default:
                    ++failed_;
                    spdlog::error("[saver] {}: the guild cooldown could not be saved ({}): given up", entry.guild_cooldown->first,
                                  svc::call_status_name(cooldown_status));
                    break;
            }
        }
        if (entry.position) {
            switch (position_status) {
                case svc::CallStatus::Ok:
                    ++saved_;
                    spdlog::debug("[saver] {}: position saved ({:.1f}, {:.1f}, {:.1f}) cm, yaw {:.1f}", id, entry.position->x, entry.position->y,
                                  entry.position->z, entry.position->yaw);
                    break;
                case svc::CallStatus::Unavailable:
                    if (++entry.position_attempts < config_.max_attempts && !stop_) {
                        spdlog::warn("[saver] {}: the character service is unavailable: position try {} of {}", id, entry.position_attempts + 1,
                                     config_.max_attempts);
                        retry_position = true;
                        break;
                    }
                    [[fallthrough]];
                default:
                    ++failed_;
                    spdlog::error("[saver] {}: the position could not be saved ({}): given up", id, svc::call_status_name(position_status));
                    break;
            }
        }
        if (entry.progress) {
            switch (progress_status) {
                case svc::CallStatus::Ok:
                    ++progress_saved_;
                    spdlog::debug("[saver] {}: progress saved (level {}, class {}, {} XP row(s))", id, entry.progress->level, entry.progress->class_id,
                                  entry.progress->experience.size());
                    break;
                case svc::CallStatus::Unavailable:
                    if (++entry.progress_attempts < config_.max_attempts && !stop_) {
                        spdlog::warn("[saver] {}: the character service is unavailable: progress try {} of {}", id, entry.progress_attempts + 1,
                                     config_.max_attempts);
                        retry_progress = true;
                        break;
                    }
                    [[fallthrough]];
                default:
                    ++failed_;
                    spdlog::error("[saver] {}: the progress (level {}, class {}) could not be saved ({}): given up", id, entry.progress->level,
                                  entry.progress->class_id, svc::call_status_name(progress_status));
                    break;
            }
        }
        if (entry.inventory) {
            switch (inventory_status) {
                case svc::CallStatus::Ok:
                    ++inventories_saved_;
                    spdlog::debug("[saver] {}: inventory saved ({} items)", id, entry.inventory->size());
                    break;
                case svc::CallStatus::Unavailable:
                    if (++entry.inventory_attempts < config_.max_attempts && !stop_) {
                        spdlog::warn("[saver] {}: the character service is unavailable: inventory try {} of {}", id, entry.inventory_attempts + 1,
                                     config_.max_attempts);
                        retry_inventory = true;
                        break;
                    }
                    [[fallthrough]];
                default:
                    ++failed_;
                    spdlog::error("[saver] {}: the inventory ({} items) could not be saved ({}): given up", id, entry.inventory->size(),
                                  svc::call_status_name(inventory_status));
                    break;
            }
        }
        if (retry_position || retry_inventory || retry_progress || retry_guild || retry_cooldown || retry_turnin) {
            // try again after a pause, unless a newer save came in meanwhile (that one is tried instead): each part on its own
            const int attempts = std::max({retry_position ? entry.position_attempts : 0, retry_inventory ? entry.inventory_attempts : 0,
                                           retry_progress ? entry.progress_attempts : 0, retry_guild ? entry.guild_attempts : 0,
                                           retry_cooldown ? entry.guild_cooldown_attempts : 0, retry_turnin ? entry.commodity_turnin_attempts : 0});
            cv_.wait_for(lock, config_.retry_delay * attempts, [this] { return abandon_; });
            if (!abandon_) {
                Entry again;
                if (retry_position) {
                    again.position = entry.position;
                    again.position_attempts = entry.position_attempts;
                }
                if (retry_inventory) {
                    again.inventory = std::move(entry.inventory);
                    again.wallet = std::move(entry.wallet);
                    again.jobs = std::move(entry.jobs);                  // (a retried save keeps everything its call carried)
                    again.known_recipes = std::move(entry.known_recipes);
                    again.warehouse = std::move(entry.warehouse);
                    again.effects = std::move(entry.effects);
                    again.inventory_attempts = entry.inventory_attempts;
                }
                if (retry_progress) {
                    again.progress = std::move(entry.progress);
                    again.progress_attempts = entry.progress_attempts;
                }
                if (retry_guild) {
                    again.guild = std::move(entry.guild);
                    again.guild_attempts = entry.guild_attempts;
                }
                if (retry_cooldown) {
                    again.guild_cooldown = std::move(entry.guild_cooldown);
                    again.guild_cooldown_attempts = entry.guild_cooldown_attempts;
                }
                if (retry_turnin) {
                    again.commodity_turnin = entry.commodity_turnin;
                    again.commodity_turnin_attempts = entry.commodity_turnin_attempts;
                }
                const auto newer = entries_.find(id);
                if (newer == entries_.end()) {
                    order_.push_front(id);
                    entries_.emplace(id, std::move(again));
                } else {
                    if (!newer->second.position && again.position) {
                        newer->second.position = again.position;
                        newer->second.position_attempts = again.position_attempts;
                    }
                    if (!newer->second.inventory && again.inventory) {
                        newer->second.inventory = std::move(again.inventory);
                        newer->second.wallet = std::move(again.wallet);
                        newer->second.jobs = std::move(again.jobs);
                        newer->second.known_recipes = std::move(again.known_recipes);
                        newer->second.warehouse = std::move(again.warehouse);
                        newer->second.effects = std::move(again.effects);
                        newer->second.inventory_attempts = again.inventory_attempts;
                    }
                    if (!newer->second.progress && again.progress) {
                        newer->second.progress = std::move(again.progress);
                        newer->second.progress_attempts = again.progress_attempts;
                    }
                    if (again.guild) {
                        if (!newer->second.guild) {
                            newer->second.guild = std::move(again.guild);
                            newer->second.guild_attempts = again.guild_attempts;
                        } else {   // a newer save of the guild came in while the retry waited: it writes over the version the retried one was to write over
                            newer->second.guild = guild_save_over(*again.guild, *newer->second.guild);
                        }
                    }
                    if (!newer->second.guild_cooldown && again.guild_cooldown) {
                        newer->second.guild_cooldown = std::move(again.guild_cooldown);
                        newer->second.guild_cooldown_attempts = again.guild_cooldown_attempts;
                    }
                    if (again.commodity_turnin) {
                        if (!newer->second.commodity_turnin) {
                            newer->second.commodity_turnin = again.commodity_turnin;
                            newer->second.commodity_turnin_attempts = again.commodity_turnin_attempts;
                        } else {
                            newer->second.commodity_turnin->delta += again.commodity_turnin->delta;
                        }
                    }
                }
            }
        }
        in_flight_ = false;
        in_flight_character_.clear();
        in_flight_progress_ = false;
        in_flight_inventory_ = false;
        idle_cv_.notify_all();
    }
}

}}  // namespace aoc::worldd
