// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_sport.cpp  (sport fishing)
//
//  The player's side of sport fishing; the world's (the ground, the fish) is sportfish/world.h, the timeline of a cast and its fight sportfish/line.h.
//
//    the ground    while the player stands inside the ground's capsule his pawn's CurrentFishingGrounds names the ground actor (once his client has it); leaving empties it
//    the chum      Economy_SportFishingChum, an item use: inside an unchummed ground with no fish on his line, one chum of the stack is used and the ground is chummed for everyone
//    the cast      Economy_SportFishingCast: a lure in slot 74 and a rod in slot 35 worn, inside a chummed ground, no fish on the line, a target 900 to 2000 cm away on water: his
//                  bIsSportFishing is set, the ability's item and cooldown are written and the effect FISH_Player_IsFishing is on him.  Moving ends it
//    the bite      the line's (sportfish/line.h): the fish is made (species and size by the lure's weights, length and weight inside the species' ranges), opened to him alone, hooked in the
//                  ground, and the hook experience is paid.  SportFishingData.HookedFish names the fish
//    the fight     the fish's moves are its FISH_Problem_* effects, each tick of one puts a stack of FISH_Strain on the player; at the limit the line snaps.  Nothing answers in this slice
//    the end       a snap, leaving the ground, the ground's end, death, logout: HookedFish and bIsSportFishing clear in one update, the strain and FISH_Player_IsFishing go, the fish is
//                  taken out of the world, and one lure of slot 74 is used unless the keep roll (0.001 x Fishing level) saves it.  A cast no fish took ends with no lure used
//
//  Every chum, cast, bite and end is logged with the words of the data.  The lines start with "[sportfish]".
// ============================================================================
#include "session/player_session.h"

#include "bootstrap/constants.h"
#include "combat/npc_replicator.h"
#include "gather/rules.h"
#include "session/player_session_util.h"

#include <spdlog/fmt/fmt.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;

namespace {

constexpr size_t kSportLogged = 400;
constexpr size_t kRecentSportIds = 16;
constexpr double kCastMinCm = 900.0, kCastMaxCm = 2000.0;   // the cast's water target (the data's AreaTargetMinRange and AreaTargetRange)
constexpr double kSportDriftCm = 150.0;                      // CancelOnMove: the player stands where he cast
constexpr double kMoveGraceSeconds = 0.11;                   // the branch is tested from the montage's first moment on (the basic cast's 0.11 s)
constexpr double kChumItemSeconds = 4.0;                     // [modelled] how long the chum's ability item stays on the pawn

/// The index a draw `u` (in [0, 1)) picks over the weights; the first when they all are 0.
size_t pick(const double* weights, size_t n, double u) {
    double sum = 0;
    for (size_t i = 0; i < n; ++i) sum += std::max(0.0, weights[i]);
    if (!(sum > 0)) return 0;
    double r = u * sum;
    for (size_t i = 0; i < n; ++i) {
        const double w = std::max(0.0, weights[i]);
        if (r < w) return i;
        r -= w;
    }
    return n - 1;
}

}  // namespace

bool PlayerSession::sport_takes_trigger(Connection& conn, int64_t ability, int32_t client_instance, const std::optional<nav::Vec3>& place, int32_t item_slot, uint32_t item_location,
                                        Clock::time_point now) {
    if (ability != sportfish::kGuidSportCast && ability != sportfish::kGuidSportChum) return false;
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    AbilityRuntime* runtime = ability_runtime(now);
    if (!sw || !runtime || !world_->fishing()) return false;   // the world has no sport fishing: the generic runtime's, as before
    if (std::find(sport_recent_.begin(), sport_recent_.end(), client_instance) != sport_recent_.end()) {
        spdlog::debug("[sportfish] {}: the trigger of instance {} came twice: dropped", name(), client_instance);
        return true;
    }
    if (!sport_first_call_logged_) {   // the ground's open has no recording behind it: this line says whether the client took it (its first chum or cast came, with the ground sent or not)
        sport_first_call_logged_ = true;
        const sportfish::Ground* g = sw->ground();
        const char* held = !g ? "no ground is up" : (view_ && view_->state_of(g->actor) == world::ClientState::None ? "the ground's open was NOT sent to this client" : "the ground's open was sent to this client");
        spdlog::info("[sportfish] {}: his client's first {} came ({}); his CurrentFishingGrounds {} the ground", name(), ability == sportfish::kGuidSportChum ? "chum" : "sport cast", held,
                     sport_grounds_shown_.empty() ? "does not name" : "names");
    }
    sport_recent_.push_back(client_instance);
    while (sport_recent_.size() > kRecentSportIds) sport_recent_.pop_front();
    if (ability == sportfish::kGuidSportChum) return sport_chum(conn, client_instance, item_slot, item_location, now);
    return sport_cast(conn, client_instance, place, now);
}

bool PlayerSession::sport_chum(Connection& conn, int32_t client_instance, int32_t item_slot, uint32_t item_location, Clock::time_point now) {
    sportfish::SportWorld* sw = world_->sport();
    AbilityRuntime* runtime = ability_runtime(now);
    const double sec = ability_seconds(now);
    const auto refuse = [&](const char* kind, const std::string& why) {
        ++sport_refused_;
        spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the chum is refused ({}): {}", name(), kind, why);
        end_instance(conn, client_instance, false);
        return true;
    };
    if (dead_) return refuse("dead", "the character is dead");
    if (sec < sport_chum_cooldown_until_) return refuse("cooldown", "the chum's cooldown has not ended");
    if (sport_ && sport_->hooked) return refuse("hooked", "a fish is on the line");
    const sportfish::Ground* ground = sw->ground();
    const GoodPosition at = checker_.good();
    if (!ground || !sportfish::SportWorld::contains(*ground, at.x, at.y, at.z - PlayerWorld::kCapsuleHalfHeightCm)) return refuse("outside", "the player is in no fishing ground");
    if (ground->chummed) return refuse("chummed", "the ground is chummed already");
    const auto container = container_of_location(static_cast<uint8_t>(item_location));
    if (item_slot < 0 || !container || *container != svc::ItemContainer::Backpack) return refuse("no item", "the use names no bag slot");
    const svc::InventoryItem* item = inventory_.at(*container, item_slot);
    if (!item || item->quantity < 1) return refuse("no item", "the bag slot holds no chum");
    if (!sw->data().is_chum(item->item_record_id)) return refuse("not chum", "the item in the bag slot is not chum");
    if (trade_commit_pending()) return refuse("trade", "a trade is being saved");
    // one chum: the ground first (one caller wins), then the item
    if (!sw->chum(sec)) return refuse("chummed", "the ground was chummed by another player first");
    const std::string chum_guid = item->instance_guid;
    const int64_t chum_record = item->item_record_id;
    items::Outcome taken = inventory_.use_up(*container, item_slot, chum_guid, 1);
    if (!taken.ok) {   // (cannot happen after the checks above: the slot was read this tick)
        spdlog::error("[sportfish] {}: the chum is not taken from the bag after the ground was chummed: {}", name(), taken.refusal);
        return refuse("no item", taken.refusal);
    }
    ++sport_chums_;
    apply_outcome(conn, taken, "a chum", false);
    const double synced = bootstrap::effect_clock(pb_.setup().world_time + sec);
    const auto* def = world_->ability_catalog() ? world_->ability_catalog()->ability(sportfish::kGuidSportChum) : nullptr;
    bootstrap::AbilityChange c;
    if (sport_chum_item_ >= 0) c.abilities_removed.push_back(sport_chum_item_);
    bootstrap::ActiveAbilityItem item_wire;
    item_wire.ability_guid = sportfish::kGuidSportChum;
    item_wire.server_instance_id = runtime->allocate_instance_id();
    if (def) {
        for (const content::MontageRow& m : def->montages) {
            if (m.anim_index != 0) continue;
            item_wire.montage_path = m.soft_path;
            item_wire.montage_guid = m.net_guid ? *m.net_guid : 0;
            break;
        }
    }
    item_wire.montage_group = "DefaultGroup";
    item_wire.play_rate = 1.0f;
    item_wire.animation_counter = 1;
    c.abilities_added.push_back(item_wire);
    double cooldown = 1.0;
    if (def) {
        if (const content::ExprRow* e = world_->ability_catalog()->expr(def->row.cooldown_expr)) cooldown = std::atof(e->text.c_str());
        if (!(cooldown > 0)) cooldown = 1.0;
    }
    bootstrap::CooldownItem cd;
    cd.ability_guid = sportfish::kGuidSportChum;
    cd.triggered = true;
    cd.initial_cooldown = static_cast<float>(cooldown);
    cd.start_time = synced;
    cd.end_time = synced + cooldown;
    cd.charges = 0;
    c.cooldowns_set.push_back(cd);
    sport_chum_cooldown_until_ = sec + cooldown;
    sport_chum_item_ = item_wire.server_instance_id;
    sport_timers_.push_back({sec + cooldown, 1, 0});
    sport_timers_.push_back({sec + kChumItemSeconds, 2, item_wire.server_instance_id});
    fishing_apply(conn, c, "the chum's item and cooldown");
    const svc::InventoryItem* left = inventory_.at(*container, item_slot);
    std::string chum_name = "?";
    if (world_->content()) {
        std::string e;
        if (const auto r = world_->content()->item(chum_record, e)) chum_name = r->name;
    }
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: throws chum ({}) into the fishing ground {}: it is chummed for everyone until it ends; {} chum left in the stack", name(), chum_name,
                ground->actor, left && left->item_record_id == chum_record ? left->quantity : 0);
    return true;
}

bool PlayerSession::sport_cast(Connection& conn, int32_t client_instance, const std::optional<nav::Vec3>& place, Clock::time_point now) {
    sportfish::SportWorld* sw = world_->sport();
    const fishing::Fishing* wf = world_->fishing();
    AbilityRuntime* runtime = ability_runtime(now);
    const double sec = ability_seconds(now);
    const auto refuse = [&](const char* kind, const std::string& why) {
        ++sport_refused_;
        spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the cast is refused ({}): {}", name(), kind, why);
        end_instance(conn, client_instance, false);
        return true;
    };
    if (dead_) return refuse("dead", "the character is dead");
    if (mounted()) return refuse("mounted", "the character is on a mount");
    if (std::find(known_.begin(), known_.end(), sportfish::kGuidSportCast) == known_.end() && std::find(known_.begin(), known_.end(), fishing::kGuidFishingCast) == known_.end()) {
        return refuse("not known", "the character knows neither the sport nor the plain fishing cast");
    }
    if (sec < sport_cast_cooldown_until_) return refuse("cooldown", "the cast's cooldown has not ended");
    if (sport_) return refuse(sport_->hooked ? "hooked" : "casting", sport_->hooked ? "a fish is on the line" : "a line is out");
    gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
    if (!g || &wf->gathering() != g) return refuse("no gathering", "this world does not harvest");
    const svc::InventoryItem* rod = inventory_.at(svc::ItemContainer::Equipment, items::equip::FishingRod);
    if (!rod) return refuse("no rod", "nothing is worn in the fishing rod slot");
    const svc::InventoryItem* lure = inventory_.at(svc::ItemContainer::Equipment, items::equip::FishingLure);
    if (!lure) return refuse("no lure", "nothing is worn in the fishing lure slot");
    const sportfish::Lure* lure_data = sw->data().lure(lure->item_record_id);
    if (!lure_data) return refuse("not a lure", "the item in the lure slot is no sport lure");
    const content::GatherDefRow* def = wf->default_def();
    if (!def) return refuse("no fishing data", "the gathering tables have no fishing interaction");
    gather::ToolInfo tool;
    tool.worn = true;
    tool.tool = g->tool(rod->item_record_id);
    tool.durability = rod->durability;
    const gather::Verdict verdict = gather::check_requirements(*def, professions_, tool, stats_ && stats_->in_combat());
    if (!verdict.ok()) return refuse(gather::refusal_name(verdict.why), verdict.text);
    if (!(rod->durability > 0)) return refuse("rod broken", "the rod has no durability left");
    const GoodPosition at = checker_.good();
    const double feet = at.z - PlayerWorld::kCapsuleHalfHeightCm;
    const sportfish::Ground* ground = sw->ground();
    if (!ground || !sportfish::SportWorld::contains(*ground, at.x, at.y, feet)) return refuse("outside", "the player is in no fishing ground");
    if (!ground->chummed) return refuse("not chummed", "the fishing ground has no chum in it");
    if (!place) return refuse("no target", "the cast names no target point");
    const double reach = std::hypot(place->x - at.x, place->y - at.y);
    if (reach < kCastMinCm || reach > kCastMaxCm) return refuse("range", fmt::format("the target is {:.0f} cm away (900 to 2000 allowed)", reach));
    const auto water = wf->water().at(place->x, place->y);
    if (!water) return refuse("not water", fmt::format("the target ({:.0f}, {:.0f}) is not fishable water", place->x, place->y));
    if (trade_commit_pending()) return refuse("trade", "a trade is being saved");

    // accepted
    sportfish::LineConfig lc;
    lc.hook_rate = lure_data->hook_rate;
    lc.move_seconds = sw->data().problem_seconds;
    lc.tick_seconds = sw->data().problem_tick;
    lc.strain_limit = sw->data().strain_limit;
    SportRun run{sportfish::Line(sec, lc)};
    run.client_id = client_instance;
    run.cast_x = place->x;
    run.cast_y = place->y;
    run.cast_z = water->surface_z;
    run.start_x = at.x;
    run.start_y = at.y;
    run.ground_generation = sw->generation();
    run.rod_guid = rod->instance_guid;
    run.lure_guid = lure->instance_guid;
    run.lure_record = lure->item_record_id;
    run.lure = lure_data;
    const double synced = bootstrap::effect_clock(pb_.setup().world_time + sec);
    const auto* adef = world_->ability_catalog() ? world_->ability_catalog()->ability(sportfish::kGuidSportCast) : nullptr;
    bootstrap::AbilityChange c;
    if (sport_cast_item_ >= 0) c.abilities_removed.push_back(sport_cast_item_);
    run.instance = runtime->allocate_instance_id();
    run.fishing_effect = runtime->allocate_effect_id();
    bootstrap::ActiveAbilityItem item_wire;
    item_wire.ability_guid = sportfish::kGuidSportCast;
    item_wire.server_instance_id = run.instance;
    if (adef) {
        for (const content::MontageRow& m : adef->montages) {
            if (m.anim_index != 0) continue;
            item_wire.montage_path = m.soft_path;
            item_wire.montage_guid = m.net_guid ? *m.net_guid : 0;
            break;
        }
    }
    item_wire.montage_group = "DefaultGroup";
    item_wire.play_rate = 1.0f;
    item_wire.branch_predicted = true;
    item_wire.animation_counter = ++run.animation_counter;
    c.abilities_added.push_back(item_wire);
    double cooldown = wf->config().timing.cooldown;
    if (adef) {
        if (const content::ExprRow* e = world_->ability_catalog()->expr(adef->row.cooldown_expr)) cooldown = std::atof(e->text.c_str());
        if (!(cooldown > 0)) cooldown = 1.0;
    }
    bootstrap::CooldownItem cd;
    cd.ability_guid = sportfish::kGuidSportCast;
    cd.triggered = true;
    cd.initial_cooldown = static_cast<float>(cooldown);
    cd.start_time = synced;
    cd.end_time = synced + cooldown;
    cd.charges = 0;
    c.cooldowns_set.push_back(cd);
    bootstrap::EffectItem fishing_effect;
    fishing_effect.effect_id = run.fishing_effect;
    fishing_effect.effect_guid = sportfish::kGuidIsFishing;
    fishing_effect.start_time = synced;
    fishing_effect.duration = AbilityRuntime::kInfiniteDuration;
    fishing_effect.stacks = 1;
    c.effects_added.push_back(fishing_effect);
    sport_cast_cooldown_until_ = sec + cooldown;
    sport_timers_.push_back({sec + cooldown, 0, 0});
    sport_cast_item_ = run.instance;
    sport_.emplace(std::move(run));
    ++sport_casts_;
    break_stealth_for_action(conn, now);
    fishing_apply(conn, c, "the sport cast's item, cooldown and effect");
    sync_sport_pawn(conn, now);   // bIsSportFishing = 1
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: casts into the fishing ground {} with {} ({:.0f} cm away on {}), hook rate {:.2f} a second after 6 s; {} hooked in it so far", name(), ground->actor,
                lure_data->name, reach, wf->water().info(water->body).actor, lure_data->hook_rate, ground->hooked);
    return true;
}

void PlayerSession::sport_strain_to(Connection& conn, Clock::time_point now, int strain, double synced) {
    AbilityRuntime* runtime = ability_runtime(now);
    if (!runtime) return;
    bootstrap::AbilityChange c;
    bootstrap::EffectItem e;
    e.effect_guid = sportfish::kGuidStrain;
    e.start_time = synced;
    e.duration = AbilityRuntime::kInfiniteDuration;
    e.stacks = strain;
    if (sport_->strain_effect < 0) {
        sport_->strain_effect = runtime->allocate_effect_id();
        e.effect_id = sport_->strain_effect;
        c.effects_added.push_back(e);
    } else {
        e.effect_id = sport_->strain_effect;
        c.effects_changed.push_back(e);
    }
    fishing_apply(conn, c, "the line's strain");
}

void PlayerSession::run_sport(Connection& conn, Clock::time_point now) {
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    if (!sw) return;
    const double sec = ability_seconds(now);
    // the timers: the cooldowns end and the chum's item goes
    for (size_t i = 0; i < sport_timers_.size();) {
        if (sport_timers_[i].due > sec) {
            ++i;
            continue;
        }
        const SportTimer t = sport_timers_[i];
        sport_timers_.erase(sport_timers_.begin() + static_cast<std::ptrdiff_t>(i));
        bootstrap::AbilityChange c;
        if (t.kind == 0) c.cooldowns_removed.push_back(sportfish::kGuidSportCast);
        else if (t.kind == 1) c.cooldowns_removed.push_back(sportfish::kGuidSportChum);
        else if (t.kind == 2 && t.id == sport_chum_item_) {
            c.abilities_removed.push_back(t.id);
            sport_chum_item_ = -1;
        }
        if (!c.empty()) fishing_apply(conn, c, "a sport fishing timer");
    }
    if (sport_) {
        const GoodPosition at = checker_.good();
        const double feet = at.z - PlayerWorld::kCapsuleHalfHeightCm;
        const sportfish::Ground* ground = sw->ground();
        // the ends that are not the line's own
        const char* stop = nullptr;
        if (dead_) stop = "the player died";
        else if (sw->generation() != sport_->ground_generation || !ground) stop = ground ? "the ground is a new one" : "the ground ended";
        else if (!sportfish::SportWorld::contains(*ground, at.x, at.y, feet)) stop = "the player left the ground";
        else if (!sport_->hooked && sec >= sport_->line.cast_at() + kMoveGraceSeconds && (mounted() || ability_runtime(now)->moving(sec) || std::hypot(at.x - sport_->start_x, at.y - sport_->start_y) > kSportDriftCm)) stop = "the player moved";
        else if (!sport_->hooked) {
            const svc::InventoryItem* rod = inventory_.at(svc::ItemContainer::Equipment, items::equip::FishingRod);
            const svc::InventoryItem* lure = inventory_.at(svc::ItemContainer::Equipment, items::equip::FishingLure);
            if (!rod || rod->instance_guid != sport_->rod_guid || !(rod->durability > 0)) stop = "the rod is gone or broken";
            else if (!lure || lure->instance_guid != sport_->lure_guid) stop = "the lure is gone";
        }
        if (stop) {
            sport_end(conn, now, stop, false);
        } else {
            gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
            stats::SplitMix fallback;
            stats::SplitMix& rng = g ? g->rng() : fallback;
            for (const sportfish::LineEvent& e : sport_->line.advance(sec, rng)) {
                if (!sport_) break;
                const double synced = bootstrap::effect_clock(pb_.setup().world_time + sec);
                switch (e.step) {
                    case sportfish::LineStep::Bite:
                        sport_bite(conn, now);
                        break;
                    case sportfish::LineStep::TimedOut:
                        sport_end(conn, now, "no fish took the lure in time", false);
                        break;
                    case sportfish::LineStep::MoveStart: {
                        const sportfish::Move& m = sportfish::kMoves[e.move];
                        std::vector<combat::EffectItemWrite> added;
                        combat::EffectItemWrite w;
                        w.item.effect_id = 10 + e.move;
                        w.item.effect_guid = m.problem;
                        w.item.start_time = synced;
                        w.item.duration = static_cast<float>(sw->data().problem_seconds);
                        w.item.tick_time = static_cast<float>(sw->data().problem_tick);
                        w.item.stacks = 1;
                        added.push_back(w);
                        sport_->fish_move_effect = w.item.effect_id;
                        combat::write_effect_items(*registry_, sport_->fish_actor, sport_->fish_effect_ids, {}, added, {});
                        spdlog::debug("[sportfish] {}: the fish starts to {}", name(), m.name);
                        break;
                    }
                    case sportfish::LineStep::MoveEnd:
                        if (sport_->fish_move_effect >= 0) {
                            combat::write_effect_items(*registry_, sport_->fish_actor, sport_->fish_effect_ids, {sport_->fish_move_effect}, {}, {});
                            sport_->fish_move_effect = -1;
                        }
                        break;
                    case sportfish::LineStep::Strain:
                        sport_strain_to(conn, now, e.strain, synced);
                        break;
                    case sportfish::LineStep::Snap:
                        sport_end(conn, now, "the line snapped", true);
                        break;
                }
            }
        }
    }
    sync_sport_pawn(conn, now);
}

void PlayerSession::sport_bite(Connection& conn, Clock::time_point now) {
    sportfish::SportWorld* sw = world_->sport();
    gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
    stats::SplitMix fallback;
    stats::SplitMix& rng = g ? g->rng() : fallback;
    const double sec = ability_seconds(now);
    const sportfish::Data& d = sw->data();
    SportRun& run = *sport_;
    const size_t species = pick(run.lure->species, 4, rng.rand_double());
    const size_t size = pick(run.lure->size, sportfish::kSizes, rng.rand_double());
    const sportfish::SizeRange& range = d.species[species].ranges[size];
    run.species = static_cast<int>(species);
    run.size = static_cast<int>(size);
    run.length = range.min_length + rng.rand_double() * (range.max_length - range.min_length);
    run.weight = range.min_weight + rng.rand_double() * (range.max_weight - range.min_weight);
    sportfish::FishSpec spec;
    spec.species = run.species;
    spec.size = static_cast<sportfish::Size>(size);
    spec.length = run.length;
    spec.weight = run.weight;
    spec.x = run.cast_x;
    spec.y = run.cast_y;
    spec.z = run.cast_z;
    spec.yaw_degrees = std::fmod(std::atan2(run.cast_y - run.start_y, run.cast_x - run.start_x) * 180.0 / 3.14159265358979 + 180.0, 360.0);
    spec.owner = static_cast<uint64_t>(pb_.setup().player_id);
    std::string error;
    const auto fish = sw->spawn_fish(spec, sec, error);
    if (!fish) {
        spdlog::warn("[sportfish] {}: a fish bit but cannot be opened: {}; the line ends", name(), error);
        sport_end(conn, now, "the fish could not be made", false);
        return;
    }
    run.hooked = true;
    run.fish_actor = fish->actor;
    run.fish_guid = fish->guid;
    ++sport_bites_;
    const int hooked = sw->note_hook(sec);
    // FISH_BrinyBattle at the fish's spawn
    {
        const double synced = bootstrap::effect_clock(pb_.setup().world_time + sec);
        combat::EffectItemWrite w;
        w.item.effect_id = 1;
        w.item.effect_guid = sportfish::kGuidBrinyBattle;
        w.item.start_time = synced;
        w.item.duration = AbilityRuntime::kInfiniteDuration;
        w.item.stacks = 1;
        combat::write_effect_items(*registry_, run.fish_actor, run.fish_effect_ids, {}, {w}, {});
    }
    const sportfish::SizeStats& st = d.sizes[size];
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: a fish bites {:.1f} s after the cast: {} ({}), {:.1f} long, {:.1f} heavy, {:.0f} health; {} fish hooked in ground {} now", name(), sec - run.line.cast_at(),
                d.species[species].leaf, sportfish::kSizeNames[size], run.length, run.weight, st.health, hooked, sw->ground() ? sw->ground()->actor : 0);
    grant_profession_xp(conn, now, d.fishing, st.hook_xp, "a sport fish hooked");
}

void PlayerSession::grant_profession_xp(Connection& conn, Clock::time_point now, int64_t profession, int64_t amount, const char* why) {
    (void)now;
    if (!professions_.valid() || amount <= 0) return;
    professions::Professions after = professions_;
    after.add_xp(profession, amount);
    const std::vector<professions::Change> changes = set_professions(after);
    if (changes.empty()) return;
    const int64_t total = progress_.xp, debt = progress_.debt;
    const std::vector<ProfessionWire> wire = profession_wire(changes);
    queue("XPTracker", [total, debt, wire](bootstrap::PlayerBootstrap& pb) -> std::optional<bootstrap::Send> {
        if (!pb.set_progress(total, debt)) return std::nullopt;
        for (const ProfessionWire& w : wire) {
            if (!pb.set_profession(w.leveling_type, w.xp, w.certification)) return std::nullopt;
        }
        return pb.leveling_update();
    }, conn, /*must_build=*/true);
    queue_profession_level_ups(conn, changes);
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: {} Fishing experience for {}", name(), amount, why);
}

void PlayerSession::sport_end(Connection& conn, Clock::time_point now, const char* why, bool snap) {
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    if (!sport_) return;
    SportRun run = std::move(*sport_);
    sport_.reset();
    ++sport_ended_;
    if (snap) ++sport_snaps_;
    run.line.end();
    const double sec = ability_seconds(now);
    bool used_lure = false, kept_lure = false;
    int fishing_level = professions_.valid() ? professions_.level(sportfish::kGuidFishingProfession) : 0;
    if (run.hooked) {
        // one lure is used at every end of a fight, unless the keep roll saves it (0.001 x Fishing level)
        gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
        stats::SplitMix fallback;
        stats::SplitMix& rng = g ? g->rng() : fallback;
        const double keep = 0.001 * fishing_level;
        if (rng.rand_double() < keep) {
            kept_lure = true;
        } else {
            const svc::InventoryItem* lure = inventory_.at(svc::ItemContainer::Equipment, items::equip::FishingLure);
            if (lure && lure->instance_guid == run.lure_guid) {
                items::Outcome taken = inventory_.use_up(svc::ItemContainer::Equipment, items::equip::FishingLure, lure->instance_guid, 1);
                if (taken.ok) {
                    used_lure = true;
                    apply_outcome(conn, taken, "a lure used", false);
                }
            }
        }
        if (sw) sw->despawn_fish(run.fish_actor);
    }
    // the effects and the ability item of the cast go; the strain with them
    bootstrap::AbilityChange c;
    if (run.strain_effect >= 0) c.effects_removed.push_back(run.strain_effect);
    if (run.fishing_effect >= 0) c.effects_removed.push_back(run.fishing_effect);
    if (run.instance >= 0) c.abilities_removed.push_back(run.instance);
    if (sport_cast_item_ == run.instance) sport_cast_item_ = -1;
    fishing_apply(conn, c, "the sport cast ends");
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the line ends: {}; {}; strain {}; {}", name(), why, run.hooked ? "a fish was on it" : "no fish took the lure",
                run.hooked ? run.line.strain() : 0, run.hooked ? (used_lure ? "one lure is used" : (kept_lure ? "the keep roll saves the lure" : "the lure is not in the slot any more")) : "no lure is used");
    (void)sec;
    sync_sport_pawn(conn, now);   // HookedFish and bIsSportFishing clear together
}

void PlayerSession::end_sport(const char* why) {
    if (!sport_) return;
    // the session ends: the fight ends like any other (the lure is used before the inventory is handed over); nothing can be sent to a client that is gone
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    SportRun run = std::move(*sport_);
    sport_.reset();
    ++sport_ended_;
    bool used = false;
    if (run.hooked) {
        gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
        stats::SplitMix fallback;
        stats::SplitMix& rng = g ? g->rng() : fallback;
        const int level = professions_.valid() ? professions_.level(sportfish::kGuidFishingProfession) : 0;
        if (!(rng.rand_double() < 0.001 * level)) {
            const svc::InventoryItem* lure = inventory_.at(svc::ItemContainer::Equipment, items::equip::FishingLure);
            if (lure && lure->instance_guid == run.lure_guid) {
                const items::Outcome taken = inventory_.use_up(svc::ItemContainer::Equipment, items::equip::FishingLure, lure->instance_guid, 1);
                if (taken.ok) {
                    used = true;
                    inventory_dirty_ = true;
                    inventory_changed_ = true;
                }
            }
        }
        if (sw) sw->despawn_fish(run.fish_actor);
    }
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the line ends: {}; {}; {}", name(), why, run.hooked ? "a fish was on it" : "no fish took the lure",
                run.hooked ? (used ? "one lure is used" : "no lure is used") : "no lure is used");
}

void PlayerSession::sync_sport_pawn(Connection& conn, Clock::time_point now) {
    (void)now;
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    if (!sw || !view_) return;
    // CurrentFishingGrounds: the ground whose capsule holds the player, once his client has its actor
    std::vector<protocol::emit::FIntrepidNetworkGUID> grounds;
    const sportfish::Ground* ground = sw->ground();
    if (ground && !dead_) {
        const GoodPosition at = checker_.good();
        if (sportfish::SportWorld::contains(*ground, at.x, at.y, at.z - PlayerWorld::kCapsuleHalfHeightCm) && view_->state_of(ground->actor) == world::ClientState::Awake) grounds.push_back(ground->guid);
    }
    // SportFishingData: the fish on the line once his client has its actor, and whether he is sport fishing; both in one update
    protocol::emit::FIntrepidNetworkGUID hooked;
    const bool fishing_now = sport_.has_value();
    if (sport_ && sport_->hooked && view_->state_of(sport_->fish_actor) == world::ClientState::Awake) hooked = sport_->fish_guid;
    const bool grounds_differ = grounds != sport_grounds_shown_;
    const bool data_differ = !sport_shown_known_ ? (fishing_now || !(hooked == protocol::emit::FIntrepidNetworkGUID{})) : (hooked != sport_hooked_shown_ || fishing_now != sport_fishing_shown_);
    bool changed = false;
    if (grounds_differ) {
        if (pb_.set_fishing_grounds(grounds)) {
            if (!grounds.empty()) {
                spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: stands in the fishing ground {}: his CurrentFishingGrounds names it", name(), ground->actor);
            } else {
                spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: is out of the fishing ground: his CurrentFishingGrounds is empty", name());
            }
            sport_grounds_shown_ = grounds;
            changed = true;
        }
    }
    if (data_differ) {
        if (pb_.set_sport_fishing(hooked, fishing_now)) {
            sport_hooked_shown_ = hooked;
            sport_fishing_shown_ = fishing_now;
            sport_shown_known_ = true;
            changed = true;
        }
    }
    if (changed) queue("pawn state", [](bootstrap::PlayerBootstrap& pb) { return pb.pawn_state_update("sport fishing"); }, conn, /*must_build=*/false);
}

}}  // namespace aoc::worldd
