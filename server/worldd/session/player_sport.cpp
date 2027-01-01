// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_sport.cpp  (sport fishing)
//
//  The player's side of sport fishing; the world's (the ground, the fish) is sportfish/world.h, the timeline of a cast and its fight sportfish/line.h.
//
//    the grounds   while the player stands inside a ground's capsule his pawn's CurrentFishingGrounds names that ground's actor (once his client has it); leaving empties it.  Two grounds
//                  stand at once (sportfish/world.h): every chum, cast, fish and end below is of the one ground he stands in
//    the chum      Economy_SportFishingChum, an item use: inside an unchummed ground with no fish on his line, one chum of the stack is used and the ground is chummed for everyone
//    the cast      Economy_SportFishingCast: a lure in slot 74 and a rod in slot 35 worn, inside a chummed ground, no fish on the line, a target 900 to 2000 cm away on water (the client's own
//                  3D distance from the pawn's centre, with 50 cm of slack at both ends for the position's lag): his bIsSportFishing is set, the ability's item and cooldown are written and the
//                  effect FISH_Player_IsFishing is on him.  The ability's item stays on the pawn until the fight ends (the client's IsFishing has it in use as its second route).  Moving ends it
//    the bite      the line's (sportfish/line.h): the fish is made (species and size by the lure's weights, length and weight inside the species' ranges), opened to him alone with its ActiveFisher
//                  naming his pawn, hooked in the ground, and the hook experience is paid.  SportFishingData.HookedFish names the fish once his client has it open: the client shows its Fishing
//                  action bar only while he is fishing AND has a fish hooked, and one log line per bite says what was sent.  As retail does at every bite, the cast's ability item is sent again with
//                  the Hooked montage about 60 ms after HookedFish and without a montage about 1.0 s after it (the timers 4 and 5; nothing for an item that has gone), and the five fight abilities are
//                  placed on the Fishing bar (bank 19) and sent in one payload, as retail's HookFish does
//    the fight     the fish's moves are its FISH_Problem_* effects, each tick of one puts a stack of FISH_Strain on the player; at the limit the line snaps
//    the answers   the five FISHING_PLAYER_* abilities (and Release): the first answer to a move that is going on counts, the rest of that move's and every one in the fish's stun do nothing.
//                  A right one (the data's pairs) ends the move, takes strain off the line, stuns the fish and takes the answer's damage (x kScaledHealthK) off its Health, which regenerates as the
//                  data says; a wrong one adds the fish's size in strain.  The fish's Health at 0 is a landing.  A tick that snaps the line at or before the answer's time is the snap
//    the landing   the end below, with the fish kept as a catch: 125 Fishing experience, and the fish is a corpse of the aftermath (combat/aftermath.h land_catch) its fisher alone may loot; its
//                  crate goes to the cargo slot on his back, one at a time
//    the end       a snap, a release, leaving the ground, the ground's end, death, logout: HookedFish and bIsSportFishing clear in one update, the strain and FISH_Player_IsFishing go, the fish is
//                  taken out of the world (a landed one stays as the catch), and one lure of slot 74 is used unless the keep roll (0.001 x Fishing level) saves it.  A cast no fish took ends with no lure used
//
//  Every chum, cast, bite and end is logged with the words of the data.  The lines start with "[sportfish]".
// ============================================================================
#include "session/player_session.h"

#include "bootstrap/constants.h"
#include "combat/aftermath.h"
#include "combat/npc_replicator.h"
#include "gather/rules.h"
#include "session/player_session_util.h"
#include "spawns/extra_schemas.h"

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
constexpr double kCastSlackCm = 50.0;                        // [modelled] the client measures with no tolerance, from its own position: this much at both ends keeps the position's lag out of the refusals
constexpr double kSportDriftCm = 150.0;                      // CancelOnMove: the player stands where he cast
constexpr double kMoveGraceSeconds = 0.11;                   // the branch is tested from the montage's first moment on (the basic cast's 0.11 s)
constexpr double kChumItemSeconds = 4.0;                     // [modelled] how long the chum's ability item stays on the pawn
constexpr double kAnswerItemSeconds = 1.5;                   // [modelled] how long an answer's ability item (its montage) stays on the pawn
constexpr double kHealthWriteSeconds = 0.5;                  // the fish's Health stat is written to the registry this often while it regenerates
constexpr int64_t kEffectCautious = 20;                      // the key of the fish's FISH_Cautious in its own effect array (the moves' are 10 to 14, the strain's none)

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

/// Formats a fish length (cm) or weight (kg) as a plain numeric string (no units) for FItemInstance::CustomData
/// so both client tooltips (@this.FishWeight@kg / @this.FishLength@cm) and numeric parsing agree cleanly.
std::string format_fish_measure(double v) {
    if (!std::isfinite(v) || v < 0.0) v = 0.0;
    std::string s = fmt::format("{:.2f}", v);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s.empty() ? std::string("0") : s;
}

}  // namespace

bool PlayerSession::sport_takes_trigger(Connection& conn, int64_t ability, int32_t client_instance, const std::optional<nav::Vec3>& place, int32_t item_slot, uint32_t item_location,
                                        Clock::time_point now) {
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    const sportfish::Answer* answer = sw ? sw->data().answer(ability) : nullptr;
    const bool release = ability == sportfish::kGuidRelease;
    if (ability != sportfish::kGuidSportCast && ability != sportfish::kGuidSportChum && !answer && !(release && sw)) return false;
    AbilityRuntime* runtime = ability_runtime(now);
    if (!sw || !runtime || !world_->fishing()) return false;   // the world has no sport fishing: the generic runtime's, as before
    if (std::find(sport_recent_.begin(), sport_recent_.end(), client_instance) != sport_recent_.end()) {
        spdlog::debug("[sportfish] {}: the trigger of instance {} came twice: dropped", name(), client_instance);
        return true;
    }
    if (answer || release) {   // an answer to the fish's move (its first call is not the ground's proof: the cast came before)
        if (std::find(sport_recent_.begin(), sport_recent_.end(), client_instance) != sport_recent_.end()) return true;
        sport_recent_.push_back(client_instance);
        while (sport_recent_.size() > kRecentSportIds) sport_recent_.pop_front();
        return release ? sport_release(conn, client_instance, now) : sport_answer(conn, *answer, client_instance, now);
    }
    if (!sport_first_call_logged_) {   // the ground's open has no recording behind it: this line says whether the client took it (its first chum or cast came, with the ground sent or not)
        sport_first_call_logged_ = true;
        const sportfish::Ground* g = sport_ground_here(*sw);
        const char* held = !g ? "he stands in no fishing ground" : (view_ && view_->state_of(g->actor) == world::ClientState::None ? "the ground's open was NOT sent to this client" : "the ground's open was sent to this client");
        spdlog::info("[sportfish] {}: his client's first {} came ({}); his CurrentFishingGrounds {} the ground", name(), ability == sportfish::kGuidSportChum ? "chum" : "sport cast", held,
                     sport_grounds_shown_.empty() ? "does not name" : "names");
    }
    sport_recent_.push_back(client_instance);
    while (sport_recent_.size() > kRecentSportIds) sport_recent_.pop_front();
    if (ability == sportfish::kGuidSportChum) return sport_chum(conn, client_instance, item_slot, item_location, now);
    return sport_cast(conn, client_instance, place, now);
}

const sportfish::Ground* PlayerSession::sport_ground_here(const sportfish::SportWorld& sw) {
    const GoodPosition at = checker_.good();
    return sw.ground_at(at.x, at.y, at.z - PlayerWorld::kCapsuleHalfHeightCm);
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
    const sportfish::Ground* ground = sport_ground_here(*sw);
    if (!ground) return refuse("outside", "the player is in no fishing ground");
    if (ground->chummed) return refuse("chummed", "the ground is chummed already");
    const auto container = container_of_location(static_cast<uint8_t>(item_location));
    if (item_slot < 0 || !container || *container != svc::ItemContainer::Backpack) return refuse("no item", "the use names no bag slot");
    const svc::InventoryItem* item = inventory_.at(*container, item_slot);
    if (!item || item->quantity < 1) return refuse("no item", "the bag slot holds no chum");
    if (!sw->data().is_chum(item->item_record_id)) return refuse("not chum", "the item in the bag slot is not chum");
    if (bags_commit_pending()) return refuse("bags", bags_committing_reason());   // (a trade or a crate drop or pick-up is being saved)
    // one chum: the ground first (one caller wins), then the item
    const uint64_t ground_actor = ground->actor;
    if (!sw->chum(ground_actor, sec)) return refuse("chummed", "the ground was chummed by another player first");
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
                ground_actor, left && left->item_record_id == chum_record ? left->quantity : 0);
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
    if (fishing_active()) return refuse("plain cast", "a plain fishing cast runs");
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
    const sportfish::Ground* ground = sport_ground_here(*sw);
    if (!ground) return refuse("outside", "the player is in no fishing ground");
    if (!ground->chummed) return refuse("not chummed", "the fishing ground has no chum in it");
    if (!place) return refuse("no target", "the cast names no target point");
    if (!std::isfinite(place->x) || !std::isfinite(place->y)) return refuse("range", "the target is no point");
    const auto water = wf->water().at(place->x, place->y);
    if (!water) return refuse("not water", fmt::format("the target ({:.0f}, {:.0f}) is not fishable water", place->x, place->y));
    // the client's own measure (TryGetTargetingLocationClamped): the 3D distance from its root component, the capsule's centre, which is the point `checker_.good()` holds, to the target point.  The target is
    // on the water: its height is the water's surface (a client's own target is there), never the z the client sends, which a forged call could use to pull a near target into the window (contract A11)
    const double along = std::hypot(place->x - at.x, place->y - at.y);
    const double up = water->surface_z - at.z;
    const double reach = std::sqrt(along * along + up * up);
    if (!(reach >= kCastMinCm - kCastSlackCm && reach <= kCastMaxCm + kCastSlackCm)) {
        return refuse("range", fmt::format("the target is {:.0f} cm away in 3D ({:.0f} cm along the ground, {:+.0f} cm up from the pawn's centre to the water's surface; {:.0f} to {:.0f} allowed)", reach, along, up,
                                           kCastMinCm - kCastSlackCm, kCastMaxCm + kCastSlackCm));
    }
    if (bags_commit_pending()) return refuse("bags", bags_committing_reason());   // (a trade or a crate drop or pick-up is being saved)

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
    run.ground_actor = ground->actor;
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
    item_wire.own_target_transforms = true;   // A14: retail's cast item (and the bite's two updates of it) hold the point aimed at: x and y as the client sent them, z the water's surface measured to
    item_wire.target_transforms.push_back(repl::Vec3d{place->x, place->y, water->surface_z});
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
    if (!runtime || !sport_) return;
    bootstrap::AbilityChange c;
    if (strain <= 0) {   // every stack is off: the effect goes
        if (sport_->strain_effect < 0) return;
        c.effects_removed.push_back(sport_->strain_effect);
        sport_->strain_effect = -1;
        fishing_apply(conn, c, "the line's strain is off");
        return;
    }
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
        if (t.kind == 4 || t.kind == 5) {   // the bite's two updates of the cast's item
            sport_bite_item(conn, now, t.kind == 4 ? 1 : 2, t.id);
            continue;
        }
        bootstrap::AbilityChange c;
        if (t.kind == 0) c.cooldowns_removed.push_back(sportfish::kGuidSportCast);
        else if (t.kind == 1) c.cooldowns_removed.push_back(sportfish::kGuidSportChum);
        else if (t.kind == 2 && t.id == sport_chum_item_) {
            c.abilities_removed.push_back(t.id);
            sport_chum_item_ = -1;
        } else if (t.kind == 3) {
            c.abilities_removed.push_back(t.id);
        }
        if (!c.empty()) fishing_apply(conn, c, "a sport fishing timer");
    }
    if (sport_) {
        const GoodPosition at = checker_.good();
        const double feet = at.z - PlayerWorld::kCapsuleHalfHeightCm;
        const sportfish::Ground* ground = sw->find_ground(sport_->ground_actor);   // the ground he cast in (a new one in its place has an actor of its own)
        // the ends that are not the line's own
        const char* stop = nullptr;
        if (dead_) stop = "the player died";
        else if (!ground) stop = "the ground ended";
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
            sport_advance(conn, now);
            if (sport_ && sport_->hooked) sport_health_tick(sec, false);
        }
    }
    sync_sport_pawn(conn, now);
    sport_catch_distance(sec);
}

void PlayerSession::sport_catch_distance(double sec) {
    if (sport_last_catch_ == 0 || sec < sport_distance_at_) return;
    const combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    const combat::Corpse* corpse = after ? after->corpse_of(sport_last_catch_) : nullptr;
    const world::WorldActor* fish = registry_ ? registry_->find(sport_last_catch_) : nullptr;
    if (!corpse || !corpse->parts || corpse->remaining() == 0 || !fish) {
        sport_distance_at_ = 0;
        return;
    }
    sport_distance_at_ = sec + 1.0;
    const GoodPosition me = checker_.good();
    const double across = std::hypot(fish->x - me.x, fish->y - me.y);
    spdlog::log(level_for(sport_distance_logged_, kSportDistanceLogged), "[sportfish] {}: his catch (actor {}) is {:.0f} cm away in 3D ({:.0f} across), his movement mode {}, loot open", name(), sport_last_catch_,
                std::hypot(across, fish->z - me.z), across, move_mode_name(me.movement_mode));
}

void PlayerSession::sport_advance(Connection& conn, Clock::time_point now) {
    if (!sport_) return;
    gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
    stats::SplitMix fallback;
    stats::SplitMix& rng = g ? g->rng() : fallback;
    sport_apply(conn, now, sport_->line.advance(ability_seconds(now), rng));
}

void PlayerSession::sport_apply(Connection& conn, Clock::time_point now, const std::vector<sportfish::LineEvent>& events) {
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    if (!sw) return;
    const double sec = ability_seconds(now);
    for (const sportfish::LineEvent& e : events) {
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
                std::vector<int64_t> gone;
                if (sport_->cautious_effect >= 0) {   // the stun is over as the next move starts
                    gone.push_back(sport_->cautious_effect);
                    sport_->cautious_effect = -1;
                }
                combat::write_effect_items(*registry_, sport_->fish_actor, sport_->fish_effect_ids, gone, added, {});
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

void PlayerSession::sport_health_tick(double sec, bool force) {
    if (!sport_ || !sport_->hooked || !registry_) return;
    SportRun& run = *sport_;
    run.fight.regen(sec);
    const double shown = std::floor(run.fight.health());
    if (!force && (sec - run.health_written_at < kHealthWriteSeconds || shown == run.health_written)) return;
    run.health_written_at = sec;
    run.health_written = shown;
    combat::write_stat(*registry_, run.fish_actor, content::kGuidHealth, static_cast<float>(run.fight.health()));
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
    spec.fisher = pb_.setup().guids.pawn;   // ActiveFisher: the pawn that hooked it (the client's OnRep_ActiveFisher acts when the fisher is the local player)
    std::string error;
    const auto fish = sw->spawn_fish(spec, error);
    if (!fish) {
        spdlog::warn("[sportfish] {}: a fish bit but cannot be opened: {}; the line ends", name(), error);
        sport_end(conn, now, "the fish could not be made", false);
        return;
    }
    run.hooked = true;
    run.fish_actor = fish->actor;
    run.fish_guid = fish->guid;
    run.fought_from = sec;
    run.fight = sportfish::Fight(d.sizes[size].health, d.sizes[size].regen, sec);
    run.health_written_at = sec;
    run.health_written = std::floor(d.sizes[size].health);
    ++sport_bites_;
    const int hooked = sw->note_hook(run.ground_actor);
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
                d.species[species].leaf, sportfish::kSizeNames[size], run.length, run.weight, st.health, hooked, run.ground_actor);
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

void PlayerSession::sport_end(Connection& conn, Clock::time_point now, const char* why, bool snap, bool landed) {
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    if (!sport_) return;
    SportRun run = std::move(*sport_);
    sport_.reset();
    ++sport_ended_;
    sport_timers_.erase(std::remove_if(sport_timers_.begin(), sport_timers_.end(), [&](const SportTimer& t) { return (t.kind == 4 || t.kind == 5) && t.id == run.instance; }), sport_timers_.end());   // (the item goes: no update for it)
    if (snap) ++sport_snaps_;
    if (landed) ++sport_landed_;
    run.line.end();
    bool catch_made = false;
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
        if (landed) {
            catch_made = sport_catch(conn, now, run.fish_actor, run.species, run.size, run.length, run.weight);
            sport_last_catch_ = catch_made ? run.fish_actor : 0;
        }
        if (sw && !catch_made) sw->despawn_fish(run.fish_actor);
    }
    // the effects and the ability item of the cast go; the strain with them
    bootstrap::AbilityChange c;
    if (run.strain_effect >= 0) c.effects_removed.push_back(run.strain_effect);
    if (run.fishing_effect >= 0) c.effects_removed.push_back(run.fishing_effect);
    if (run.instance >= 0) c.abilities_removed.push_back(run.instance);
    if (sport_cast_item_ == run.instance) sport_cast_item_ = -1;
    fishing_apply(conn, c, "the sport cast ends");
    if (landed && sw) {
        const sportfish::Data& d = sw->data();
        // where the fish and the fisher are, how far apart (3D and across) and the fisher's movement mode
        std::string where = "the fish is not in the world";
        if (const world::WorldActor* fish = registry_ ? registry_->find(run.fish_actor) : nullptr) {
            const GoodPosition me = checker_.good();
            const double across = std::hypot(fish->x - me.x, fish->y - me.y);
            where = fmt::format("the fish at ({:.0f}, {:.0f}, {:.0f}), the fisher at ({:.0f}, {:.0f}, {:.0f}), {:.0f} cm apart in 3D ({:.0f} across), his movement mode {}", fish->x, fish->y, fish->z, me.x, me.y, me.z,
                                std::hypot(across, fish->z - me.z), across, move_mode_name(me.movement_mode));
        }
        spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: LANDS a {} {} ({:.1f} long, {:.1f} heavy) after {:.1f} s: {} right answers, {} wrong, the fish's health 0; {}; {}; {}", name(), sportfish::kSizeNames[run.size],
                    d.species[static_cast<size_t>(run.species)].leaf, run.length, run.weight, sec - run.fought_from, run.answers_right, run.answers_wrong,
                    used_lure ? "one lure is used" : (kept_lure ? "the keep roll saves the lure" : "the lure is not in the slot any more"), catch_made ? "the catch is lootable for him" : "no catch could be made", where);
    } else {
        spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the line ends: {}; {}; strain {}; {}", name(), why, run.hooked ? "a fish was on it" : "no fish took the lure",
                    run.hooked ? run.line.strain() : 0, run.hooked ? (used_lure ? "one lure is used" : (kept_lure ? "the keep roll saves the lure" : "the lure is not in the slot any more")) : "no lure is used");
    }
    if (run.hooked && !run.hooked_sent) {
        spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the fish was never open on his client while it was on his line: SportFishingData.HookedFish was never sent for it", name());
    }
    sync_sport_pawn(conn, now);   // HookedFish and bIsSportFishing clear together
    if (landed && sw) grant_profession_xp(conn, now, sw->data().fishing, sw->data().catch_xp, "a sport fish landed");
}

bool PlayerSession::sport_locks_slot(svc::ItemContainer container, int slot) const {
    return sport_.has_value() && container == svc::ItemContainer::Equipment && (slot == items::equip::FishingRod || slot == items::equip::FishingLure);
}

bool PlayerSession::sport_release(Connection& conn, int32_t client_instance, Clock::time_point now) {
    if (dead_ || !sport_ || !sport_->hooked) {
        ++sport_refused_;
        spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the release is refused: {}", name(), dead_ ? "the character is dead" : "no fish is on the line");
        end_instance(conn, client_instance, false);
        return true;
    }
    sport_end(conn, now, "the player let the fish go", false);
    end_instance(conn, client_instance, false);
    return true;
}

bool PlayerSession::sport_answer(Connection& conn, const sportfish::Answer& answer, int32_t client_instance, Clock::time_point now) {
    sportfish::SportWorld* sw = world_->sport();
    AbilityRuntime* runtime = ability_runtime(now);
    const double sec = ability_seconds(now);
    const auto refuse = [&](const char* kind, const std::string& why) {   // (a refused answer costs nothing and does nothing: the client's own animation is ended)
        ++sport_refused_;
        spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the answer {} counts for nothing ({}): {}", name(), answer.name, kind, why);
        end_instance(conn, client_instance, false);
        return true;
    };
    if (dead_) return refuse("dead", "the character is dead");
    if (!sport_ || !sport_->hooked) return refuse("no fish", "no fish is on the line");
    sport_advance(conn, now);   // the ticks due before the answer count before it: a snap at or before its time is the snap, and the answer finds no line
    if (!sport_ || !sport_->hooked) return refuse("no fish", "the line ended before the answer");
    SportRun& run = *sport_;
    if (!run.line.move_active()) return refuse("stunned", "the fish is in its stun and starts no move");
    if (run.answered_move == run.line.move_serial()) return refuse("answered", "this move was answered already");
    run.answered_move = run.line.move_serial();
    const sportfish::Data& d = sw->data();
    const bool right = answer.move == run.line.move();
    // the answer's ability item: the montage plays on the pawn
    {
        const auto* def = world_->ability_catalog() ? world_->ability_catalog()->ability(answer.ability) : nullptr;
        bootstrap::AbilityChange c;
        bootstrap::ActiveAbilityItem item_wire;
        item_wire.ability_guid = answer.ability;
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
        sport_timers_.push_back({sec + kAnswerItemSeconds, 3, item_wire.server_instance_id});
        fishing_apply(conn, c, "an answer's item");
    }
    if (!right) {
        ++run.answers_wrong;
        ++sport_wrong_;
        spdlog::debug("[sportfish] {}: {} answers the fish's {} wrong: +{} strain", name(), answer.name, sportfish::kMoves[run.line.move()].name, d.strain_added[run.size]);
        sport_apply(conn, now, run.line.answer_wrong(sec, d.strain_added[run.size]));
        return true;
    }
    ++run.answers_right;
    ++sport_right_;
    const int level = professions_.valid() ? professions_.level(sportfish::kGuidFishingProfession) : 0;
    const double power = d.power(level, *run.lure);
    run.fight.regen(sec);
    const double damage = sportfish::answer_damage(answer, power);
    run.fight.hurt(damage);
    spdlog::debug("[sportfish] {}: {} answers the fish's {} right: {:.0f} off its health, {:.0f} of {:.0f} left, {} strain off", name(), answer.name, sportfish::kMoves[run.line.move()].name, damage, run.fight.health(),
                  run.fight.max_health(), answer.strain_removed[run.size]);
    sport_apply(conn, now, run.line.answer_right(sec, answer.strain_removed[run.size]));   // the move ends, the strain goes down
    if (!sport_) return true;
    // the fish is stunned: FISH_Cautious on it until its next move starts
    if (!run.fight.landed()) {
        const double synced = bootstrap::effect_clock(pb_.setup().world_time + sec);
        combat::EffectItemWrite w;
        w.item.effect_id = kEffectCautious;
        w.item.effect_guid = sportfish::kGuidCautious;
        w.item.start_time = synced;
        w.item.duration = static_cast<float>(d.stun_seconds);
        w.item.stacks = 1;
        combat::write_effect_items(*registry_, run.fish_actor, run.fish_effect_ids, {}, {w}, {});
        run.cautious_effect = kEffectCautious;
    }
    sport_health_tick(sec, true);   // the health bar follows the hit at once
    if (run.fight.landed()) sport_end(conn, now, "the fish was landed", false, /*landed=*/true);
    return true;
}

bool PlayerSession::sport_catch(Connection& conn, Clock::time_point now, uint64_t fish_actor, int species, int size, double length, double weight) {
    (void)conn;
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    combat::Aftermath* after = npc_world_ ? npc_world_->aftermath() : nullptr;
    if (!sw || !after || !after->config().enabled || !registry_ || species < 0 || size < 0 || size >= sportfish::kSizes) return false;
    const sportfish::Species& sp = sw->data().species[static_cast<size_t>(species)];
    const int64_t table = sp.kill_table[size];
    std::string why;
    std::optional<combat::RewardBook> book = world_->reward_book_of({table}, why);
    std::unique_ptr<stats::CharacterStats::Evaluation> run = book ? gather_run(why) : nullptr;
    if (!book || !run) {
        spdlog::warn("[sportfish] {}: the kill table {} of the catch cannot be rolled: {}", name(), table, why);
        return false;
    }
    gather::Gathering* g = npc_world_ ? npc_world_->gathering() : nullptr;
    stats::SplitMix fallback;
    combat::RollContext ctx;
    ctx.npc = run.get();
    ctx.player_level = progress_.level;
    ctx.loot_max_level = progress_.level;
    ctx.avg_luck = combat::luck_of(*run);   // (a catch is for the one angler: his Luck)
    ctx.rng = g ? &g->rng() : &fallback;
    const combat::Rolled rolled = book->roll({table}, ctx);
    const std::string length_text = format_fish_measure(length);
    const std::string weight_text = format_fish_measure(weight);
    std::vector<combat::LootStack> stacks;
    for (const std::vector<combat::RolledItem>* list : {&rolled.loot, &rolled.direct}) {
        for (const combat::RolledItem& it : *list) {
            combat::LootStack s;
            s.item = it.item;
            s.variation = it.variation;
            s.quantity = it.quantity;
            s.quality = it.quality > 0 ? std::clamp(it.quality, items::kMinQuality, items::kMaxQuality) : std::max(1, world_->item_quality(it.item));
            s.custom_data.push_back({svc::kCustomDataFishLength, length_text});
            s.custom_data.push_back({svc::kCustomDataFishWeight, weight_text});
            if (s.quantity > 0) stacks.push_back(std::move(s));
        }
    }
    const repl::GuidValue me{pb_.setup().character_guid[0], pb_.setup().character_guid[1], pb_.setup().character_guid[2], pb_.setup().character_guid[3]};
    const std::string label = std::string(sportfish::kSizeNames[size]) + " " + sp.leaf;
    std::string error;
    if (!after->land_catch(fish_actor, label, std::move(stacks), pb_.setup().guids.pawn.ObjectId, me, npc_world_->world_clock(), error)) {
        spdlog::warn("[sportfish] {}: the {} cannot be kept as a catch: {}", name(), label, error);
        return false;
    }
    sw->release_fish(fish_actor);
    (void)now;
    return true;
}

void PlayerSession::sport_fill_fishing_bar(Connection& conn) {
    const sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    repl::ActionbarPayload payload;   // bAutoGranted false: the entries are placed for the character, not granted
    std::string placed, kept, full;
    const auto add = [](std::string& list, const std::string& what) { list += (list.empty() ? "" : ", ") + what; };
    for (const int64_t ability : sportfish::kFightBarAbilities) {
        const sportfish::Answer* answer = sw ? sw->data().answer(ability) : nullptr;
        const std::string label = answer ? answer->name : std::to_string(ability);
        if (const auto at = bar_.find_ability(ability)) {
            add(kept, fmt::format("{} (bank {} slot {})", label, at->first, at->second));
        } else if (const auto slot = bar_.place_ability(repl::ActionbarBank::Fishing, ability)) {
            payload.slots.push_back(*slot);
            add(placed, fmt::format("{} (bank {} slot {})", label, slot->bank_index, slot->slot_index));
        } else {
            add(full, label);
        }
    }
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the bite fills the fishing bar: {}{}{}{}{}", name(), placed.empty() ? "nothing is placed" : "placed " + placed,
                kept.empty() ? "" : std::string("; already on the bar: ") + kept, full.empty() ? "" : std::string("; no room for: ") + full, payload.slots.empty() ? "; nothing is sent" : "; one payload is sent",
                book_ ? "" : " (no talent book: the bar is not stored)");
    if (payload.slots.empty()) return;
    queue("ClientReceiveActionbarSlotPayload", [payload](bootstrap::PlayerBootstrap& pb) { return pb.action_bar(payload); }, conn, /*must_build=*/true);
    progress_changed_ = true;
    hand_over_progress("the fishing bar");   // the bar's own save path: the placed slots are stored with the character
}

void PlayerSession::sport_bite_item(Connection& conn, Clock::time_point now, int step, int64_t instance) {
    const auto shown = shown_abilities_.find(instance);
    if (!sport_ || !sport_->hooked || sport_->instance != instance || shown == shown_abilities_.end()) {   // the fight is over or the item is off the pawn: a change for it would be refused, and a refusal turns the abilities off
        spdlog::debug("[sportfish] {}: the bite's cast item update {} of 2 is dropped: the fight is over", name(), step);
        return;
    }
    SportRun& run = *sport_;
    bootstrap::ActiveAbilityItem item = shown->second;   // the item as the pawn has it: its ability, instance, group, rate, flags and targets stay as they are
    item.montage_path = step == 1 ? std::string(sportfish::kHookedMontagePath) : std::string();
    item.montage_guid = step == 1 ? sportfish::kHookedMontageGuid : 0;
    item.montage_position = 0.0f;
    item.may_jump_to_position = true;
    item.animation_counter = ++run.animation_counter;
    bootstrap::AbilityChange c;
    c.abilities_changed.push_back(item);
    if (!fishing_apply(conn, c, step == 1 ? "the bite's first update of the cast's item" : "the bite's second update of the cast's item")) return;
    const double sec = ability_seconds(now);
    spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the bite's cast item update {} of 2 is sent, {:.0f} ms after HookedFish: instance {}, Montage {}, bMayJumpToPosition 1, AnimationCounter {}", name(), step,
                (sec - run.hooked_sent_at) * 1000.0, instance, step == 1 ? "CM_M_ABLT_SportFishingHooked_Montage (17991671230647245825)" : "none", item.animation_counter);
}

bool PlayerSession::sport_expects_hit(int64_t ability, int64_t hit) {
    if (!sport_ || ability != sportfish::kGuidSportCast || hit != sportfish::kGuidHitIsFishing) return false;
    ++sport_hit_requests_;
    if (!sport_->hit_logged) {
        sport_->hit_logged = true;
        spdlog::debug("[sportfish] {}: the client asks for the cast's own hit (FISH_Hit_IsFishing): expected, and answered with nothing as the retail server does", name());
    }
    return true;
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
    sportfish::SportWorld* sw = world_ ? world_->sport() : nullptr;
    if (!sw || !view_) return;
    // CurrentFishingGrounds: the ground whose capsule holds the player, once his client has its actor
    std::vector<protocol::emit::FIntrepidNetworkGUID> grounds;
    uint64_t ground_actor = 0;
    if (!dead_) {
        const GoodPosition at = checker_.good();
        for (const sportfish::Ground& g : sw->grounds()) {
            if (!sportfish::SportWorld::contains(g, at.x, at.y, at.z - PlayerWorld::kCapsuleHalfHeightCm) || view_->state_of(g.actor) != world::ClientState::Awake) continue;
            grounds.push_back(g.guid);
            ground_actor = g.actor;
        }
    }
    // SportFishingData: the fish on the line once his client has its actor, and whether he is sport fishing; both in one update
    protocol::emit::FIntrepidNetworkGUID hooked;
    const bool fishing_now = sport_.has_value();
    if (sport_ && sport_->hooked && view_->state_of(sport_->fish_actor) == world::ClientState::Awake) hooked = sport_->fish_guid;
    const bool grounds_differ = grounds != sport_grounds_shown_;
    const bool data_differ = !sport_shown_known_ ? (fishing_now || !(hooked == protocol::emit::FIntrepidNetworkGUID{})) : (hooked != sport_hooked_shown_ || fishing_now != sport_fishing_shown_);
    bool changed = false, bite_sent = false;
    if (grounds_differ) {
        if (pb_.set_fishing_grounds(grounds)) {
            if (!grounds.empty()) {
                spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: stands in the fishing ground {}: his CurrentFishingGrounds names it", name(), ground_actor);
            } else {
                spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: is out of the fishing ground: his CurrentFishingGrounds is empty", name());
            }
            sport_grounds_shown_ = grounds;
            changed = true;
        }
    }
    if (data_differ) {
        if (pb_.set_sport_fishing(hooked, fishing_now)) {
            if (sport_ && !(hooked == protocol::emit::FIntrepidNetworkGUID{}) && !(hooked == sport_hooked_shown_)) {   // the bite reaches his client: one line says what was sent
                sport_->hooked_sent = true;
                bite_sent = true;
                const double sent_at = ability_seconds(now);
                sport_->hooked_sent_at = sent_at;
                sport_timers_.push_back({sent_at + sportfish::kBiteItemFirstSeconds, 4, sport_->instance});   // the bite's two updates of the cast's item, timed from HookedFish
                sport_timers_.push_back({sent_at + sportfish::kBiteItemSecondSeconds, 5, sport_->instance});
                const world::WorldActor* fish = registry_ ? registry_->find(sport_->fish_actor) : nullptr;
                const repl::Value* named = fish && fish->actor.obj.schema ? fish->actor.obj.state.get(spawns::sport_fish_schema(), "ActiveFisher") : nullptr;
                const auto* fisher = named ? named->get_if<protocol::emit::FIntrepidNetworkGUID>() : nullptr;
                const std::string who = !fisher || fisher->ObjectId == 0 ? std::string("ActiveFisher of the fish is not set")
                                                                           : fmt::format("ActiveFisher of the fish {} (object {})", fisher->ObjectId == pb_.setup().guids.pawn.ObjectId ? "is his pawn" : "is NOT his pawn", fisher->ObjectId);
                spdlog::log(level_for(sport_logged_, kSportLogged), "[sportfish] {}: the bite is sent to his client: {}, SportFishingData.HookedFish names the fish (object {}), bIsSportFishing is {}, the cast's ability item (instance {}) {}",
                            name(), who, hooked.ObjectId, fishing_now ? 1 : 0, sport_->instance, shown_abilities_.count(sport_->instance) != 0 ? "is still on the pawn" : "is NOT on the pawn");
            }
            sport_hooked_shown_ = hooked;
            sport_fishing_shown_ = fishing_now;
            sport_shown_known_ = true;
            changed = true;
        }
    }
    if (changed) queue("pawn state", [](bootstrap::PlayerBootstrap& pb) { return pb.pawn_state_update("sport fishing"); }, conn, /*must_build=*/false);
    if (bite_sent) sport_fill_fishing_bar(conn);   // retail's HookFish fills the Fishing bar as it sets HookedFish: its payload follows the update
}

}}  // namespace aoc::worldd
