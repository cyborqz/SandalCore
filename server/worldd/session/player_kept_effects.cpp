// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_kept_effects.cpp  (buffs that stay through a logout, migration 0038)
//
//  A food, a drink, an elixir or a scroll gives a buff, and the game's data marks which effects survive a logout (persists_relog: 222 of the 1,528 effect records; every potion buff
//  is not among them).  A logout or a restart keeps exactly those: the session hands them to the saver with the items (SaveInventory with replace_effects, in the same transaction),
//  and the next login puts them back.
//
//  What is kept of each: the record, the stacks, the end as a time on the wall clock (so the buff runs down while the player is away: the retail client's own time left is its
//  start plus its duration minus now, and its start is the same before and after a logout), the full duration (the length the client's bar shows), when its next tick was due, the
//  mods the session worked out for one stack at the item's quality (the item is used up, so they cannot be worked out again), and the item and its quality for the ticks that read
//  its stat block.  A time on the pipeline's own clock is never kept: that clock starts again with the world.
//
//  At the login the loaded rows wait until the ability pipeline starts (its first tick); it puts back the ones that have not ended, as one change, so the first CurrentEffects update
//  of the session carries them and the stats are worked out once with them in.  A buff that ended while the player was away is dropped without a message.  Until the pipeline has
//  put them back, a save carries the loaded rows as they were (a session that ends before its first tick must not erase what the character kept).
//
//  Only effects the character's own action put on are kept; the ones that belong to a creature's or another player's hit, a looping ability or a lingering zone end with their cause.
//  Infinite effects (rank passives, the crate) are rebuilt at the login as they always were and are not kept.
// ============================================================================
#include "session/player_session.h"

#include "content/content_db.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace aoc { namespace worldd {

namespace {

/// The limits of the character service's rules, so that a save of ours can never be refused for them (a refusal would hold back the items saved with it).
constexpr size_t kMaxKeptMods = 64;
constexpr int64_t kMaxKeptDurationMs = 10'000'000'000ll;
constexpr int64_t kMaxKeptTickMs = 86'400'000ll;

int64_t to_ms(double seconds) { return static_cast<int64_t>(std::llround(seconds * 1000.0)); }

}  // namespace

std::vector<svc::SavedEffect> PlayerSession::effects_for_save() const {
    const int64_t now_ms = wall_ms();
    std::vector<svc::SavedEffect> out;
    if (!pipeline_ || !effects_restored_) {
        // the pipeline has not put the login's buffs back (the session is younger than its first tick, or abilities are off): what the login loaded stays, minus what ended
        for (const svc::SavedEffect& e : saved_effects_) {
            if (e.end_ms > now_ms) out.push_back(e);
        }
        return out;
    }
    for (const AbilityPipeline::KeptEffect& k : pipeline_->kept_effects()) {
        if (!std::isfinite(k.remaining) || !std::isfinite(k.duration) || !(k.remaining > 0) || !(k.duration > 0)) continue;
        svc::SavedEffect e;
        e.effect_guid = k.effect;
        e.stacks = std::clamp(k.stacks, 1, 4096);
        e.duration_ms = std::clamp<int64_t>(to_ms(k.duration), 1, kMaxKeptDurationMs);
        e.end_ms = now_ms + std::clamp<int64_t>(to_ms(k.remaining), 1, e.duration_ms);
        if (k.next_tick && std::isfinite(*k.next_tick)) e.next_tick_ms = std::clamp<int64_t>(to_ms(*k.next_tick), 0, kMaxKeptTickMs);
        for (const stats::EffectMod& m : k.mods) {
            if (m.stat <= 0 || !std::isfinite(m.value) || e.mods.size() >= kMaxKeptMods) continue;
            e.mods.push_back({m.stat, m.value});
        }
        if (k.item && k.item->record > 0) {
            e.item_record_id = k.item->record;
            e.item_quality = std::clamp(k.item->quality, 1, 200);
        }
        e.pvp_force = k.pvp_force;
        out.push_back(std::move(e));
    }
    return out;
}

bool PlayerSession::effects_unsaved() const {
    if (!pipeline_ || !effects_restored_) return false;   // (the loaded rows are on the service already)
    return !effects_saved_sig_ || *effects_saved_sig_ != pipeline_->kept_signature();
}

bool PlayerSession::effects_to_settle() const {
    if (!pipeline_ || !effects_restored_) return false;   // (until the pipeline starts, what the service holds is what the login loaded: nothing here changed it)
    return effects_stored_ || !pipeline_->kept_effects().empty();
}

void PlayerSession::restore_kept_effects(Clock::time_point now) {
    if (!pipeline_ || effects_restored_) return;
    effects_restored_ = true;
    std::vector<svc::SavedEffect> loaded = std::move(saved_effects_);
    saved_effects_.clear();
    if (!loaded.empty()) effects_stored_ = true;   // (the service holds these rows, ended or not, until a save replaces them)
    if (loaded.empty()) {
        effects_saved_sig_ = pipeline_->kept_signature();
        return;
    }
    pipeline_->tick(ability_seconds(now));   // (the pipeline's clock is the session's now: the time left counts from here)
    const int64_t now_ms = wall_ms();
    const content::ContentDb* db = world_ ? world_->content() : nullptr;
    std::vector<AbilityPipeline::KeptEffect> kept;
    size_t ended = 0;
    for (const svc::SavedEffect& s : loaded) {
        if (s.end_ms <= now_ms) {   // it ended while the player was away: gone, without a message
            ++ended;
            continue;
        }
        AbilityPipeline::KeptEffect k;
        k.effect = s.effect_guid;
        k.stacks = s.stacks;
        k.remaining = static_cast<double>(s.end_ms - now_ms) / 1000.0;
        k.duration = static_cast<double>(s.duration_ms) / 1000.0;
        if (s.next_tick_ms) k.next_tick = static_cast<double>(*s.next_tick_ms) / 1000.0;
        for (const svc::SavedEffectMod& m : s.mods) k.mods.push_back({m.stat_guid, m.value});
        if (s.item_record_id > 0) {
            std::string error;
            const int64_t ability = db ? db->consumable_ability(s.item_record_id, error) : 0;
            const std::shared_ptr<ItemCast> cast = item_cast_of(s.item_record_id, ability, std::max(1, s.item_quality));
            cast->consumes = false;   // (never paid for: no stack holds it)
            k.item = cast;
        }
        k.pvp_force = s.pvp_force;
        kept.push_back(std::move(k));
    }
    const size_t offered = kept.size();
    const size_t put_back = pipeline_->restore_effects(std::move(kept));
    effects_saved_sig_ = pipeline_->kept_signature();
    spdlog::info("[session] {}: {} buff(s) kept through the logout: {} put back, {} ended while away, {} not put back", name(), loaded.size(), put_back, ended, offered - put_back);
}

}}  // namespace aoc::worldd
