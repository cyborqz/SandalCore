// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_emotes.cpp
//
//  The emote commands: /sit, /wave and the rest of the game's emote list (step 5 of the social track).
//
//  The client sends ServerPlayEmote(EmoteName) with the typed word and no slash.  The word is looked up in the game's list (content/emote_commands.h) without regard to case:
//    - a word that is not on the list is refused, the refusal is logged and the client is sent nothing;
//    - /sit is the Rest (General_Rest, a toggle).  The first one sits the character down through the ability runtime (session/abilities.h): the ability item with the Rest montage and, two
//      seconds on, the Resting effect.  A second /sit, while the Rest runs, ends it and plays the montage's end section (SitEnd).  In combat, on a mount or dead the character does not sit: the
//      refusal is logged.  A Rest that runs can always be ended;
//    - every other word plays its ability through the generic ability runtime (session/ability_pipeline.h), which applies the record's cooldown and cost (Emote_Wave: a one-second
//      cooldown and one charge, no Mana or Stamina).  An ability the content tables do not hold is logged and nothing is played.
//  A refusal sends the client nothing: it starts no instance of its own for an emote, so there is none for a ClientEndAbility to end (TriggerInfo::by_server).
//  Calls over the budget (kEmoteBurst, then one every kEmoteInterval) are dropped and counted.
//
//  The other players see this player's abilities (emotes, Sprint, Dodge, combat casts, swings, combos, channels, fishing and mount summons).  The pawn they are shown
//  (session/player_presence.cpp) has an AbilityComponent (bootstrap/observer_actor.cpp) starting with the emote records; active ability items of this player's own pawn are tracked via
//  apply_ability_change -> note_shown_abilities, and run_shown_abilities brings the shown pawn in line once a tick (in tick_logic, before the view passes read the registry), dynamically
//  adding any required ability records to ReplicatedRecordsToLoad in the same state update as ReplicatedActiveAbilities and attaching the active montages' exports.
// ============================================================================
#include "session/player_session.h"

#include "bootstrap/constants.h"
#include "content/content_db.h"
#include "content/emote_commands.h"
#include "protocol/repl/rpc_fields.h"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc { namespace worldd {

namespace repl = ::aoc::protocol::repl;

namespace {

/// The word as the log shows it: printable ASCII only (anything else is a question mark) and at most 40 characters, so that a hostile client's word is not copied whole into the log.
std::string shown(const std::string& word) {
    constexpr size_t kMaxShown = 40;
    std::string out;
    for (size_t i = 0; i < word.size() && i < kMaxShown; ++i) {
        const unsigned char c = static_cast<unsigned char>(word[i]);
        out += (c >= 32 && c < 127) ? static_cast<char>(c) : '?';
    }
    if (word.size() > kMaxShown) out += "...";
    return out;
}

}  // namespace

void PlayerSession::emote_refusal(const std::string& word, const char* why) {
    ++emotes_refused_;
    spdlog::log(level_for(emote_refusals_logged_), "[emote] {}: \"{}\" is refused: {}", name(), shown(word), why);
}

void PlayerSession::on_play_emote(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    if (!within_budget(emote_budget_, "ServerPlayEmote", now)) {
        ++emotes_dropped_;
        return;
    }
    if (!rpc.call.decoded) {
        ++emotes_refused_;
        if (++emote_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[emote] {}: a ServerPlayEmote does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    const repl::Value* value = repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "EmoteName");
    const std::string* text = value ? value->get_if<std::string>() : nullptr;
    const std::string word = text ? *text : std::string();
    if (try_surrender_war_command(conn, word, now)) return;
    const content::EmoteCommand* emote = content::find_emote_command(word);
    if (!emote) {
        ++emotes_refused_;
        spdlog::log(level_for(emote_refusals_logged_), "[emote] {}: \"{}\" is not an emote: nothing is played", name(), shown(word));
        return;
    }
    if (dead_) return emote_refusal(word, "the character is dead");
    if (emote->ability == content::kGuidRest) return emote_sit(conn, word, now);
    emote_play(conn, emote->ability, std::string(emote->name), word, now);
}

void PlayerSession::emote_sit(Connection& conn, const std::string& word, Clock::time_point now) {
    AbilityRuntime* runtime = ability_runtime(now);
    if (!runtime) return emote_refusal(word, "abilities are not running for this session");
    cancel_gather(&conn, "a sit was asked for");   // (the same channel cancel an ordinary ability trigger does)
    cancel_crate_pickup(&conn, "a sit was asked for");
    const double sec = ability_seconds(now);
    if (runtime->resting()) {   // a second /sit: the character stands up
        runtime->end_rest(sec);
        ++emotes_played_;
        spdlog::log(level_for(emote_logged_), "[emote] {}: \"{}\" ends the Rest", name(), shown(word));
        take_ability_events();
        flush_abilities(conn);
        return;
    }
    TriggerInfo ask;
    ask.by_server = true;
    const Refusal ran = runtime->trigger(content::kGuidRest, next_emote_instance(), sec, ask);
    take_ability_events();
    if (ran != Refusal::None) {
        emote_refusal(word, refusal_name(ran));
    } else {
        ++emotes_played_;
        spdlog::log(level_for(emote_logged_), "[emote] {}: \"{}\" sits the character down", name(), shown(word));
    }
    flush_abilities(conn);
}

void PlayerSession::emote_play(Connection& conn, int64_t ability, const std::string& ability_name, const std::string& word, Clock::time_point now) {
    AbilityRuntime* runtime = ability_runtime(now);
    if (!runtime || !pipeline_) return emote_refusal(word, "the generic ability runtime is not running for this session");
    if (!pipeline_->handles(ability)) {
        ++emotes_refused_;
        spdlog::log(level_for(emote_refusals_logged_), "[emote] {}: \"{}\" is the game's emote {}, but the content tables hold no ability for it: nothing is played", name(), shown(word),
                    ability_name);
        return;
    }
    const abilities::AbilityDef* def = world_ && world_->ability_catalog() ? world_->ability_catalog()->ability(ability) : nullptr;
    if (mounted() && def && !def->row.usable_while_mounted) return emote_refusal(word, "the character is on a mount");
    TriggerInfo ask;
    ask.by_server = true;
    const Refusal ran = pipeline_->trigger(ability, next_emote_instance(), ability_seconds(now), ask);
    if (ran == Refusal::None) {
        ++emotes_played_;
        spdlog::log(level_for(emote_logged_), "[emote] {}: \"{}\" plays {}", name(), shown(word), ability_name);
    } else {
        ++emotes_refused_;   // (the pipeline's refusal event says why: take_ability_events logs it)
    }
    take_ability_events();
    flush_abilities(conn);
}

// ---- the abilities the other players see --------------------------------------------------------------------------------------------------------------------------

namespace {

bool same_f32(float a, float b) {
    return std::bit_cast<uint32_t>(a) == std::bit_cast<uint32_t>(b);
}

bool same_f64(double a, double b) {
    return std::bit_cast<uint64_t>(a) == std::bit_cast<uint64_t>(b);
}

bool same_transforms(const std::vector<repl::Vec3d>& a, const std::vector<repl::Vec3d>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (!same_f64(a[i].x, b[i].x) || !same_f64(a[i].y, b[i].y) || !same_f64(a[i].z, b[i].z)) return false;
    }
    return true;
}

/// Whether two items are shown to the other players alike: every mirrored field (bit-exact for floats so subtle changes are never missed).
bool shown_alike(const bootstrap::ActiveAbilityItem& a, const bootstrap::ActiveAbilityItem& b) {
    return a.ability_guid == b.ability_guid && a.server_instance_id == b.server_instance_id && a.targets_self == b.targets_self &&
           a.target_objects == b.target_objects && a.target_actors == b.target_actors && same_transforms(a.target_transforms, b.target_transforms) &&
           a.pvp_force == b.pvp_force && same_f32(a.cast_duration, b.cast_duration) && a.montage_path == b.montage_path &&
           a.montage_guid == b.montage_guid && a.montage_group == b.montage_group && same_f32(a.play_rate, b.play_rate) &&
           same_f32(a.montage_position, b.montage_position) && a.may_jump_to_position == b.may_jump_to_position &&
           a.branch_predicted == b.branch_predicted && a.animation_counter == b.animation_counter && a.mesh_yaw == b.mesh_yaw;
}

/// The montage of an item with its export: uses explicit/known retail NetGUIDs first, falling back to a deterministic path-derived NetGUID for unrecorded asset paths so observers can resolve every montage.
std::optional<bootstrap::MontageRef> montage_of(const bootstrap::ActiveAbilityItem& a) {
    if (a.montage_path.empty()) return std::nullopt;
    if (a.montage_guid != 0) return bootstrap::montage_for(a.montage_path, a.montage_guid);
    if (const auto known = bootstrap::montage_for(a.montage_path)) return known;
    const uint64_t synthesized = bootstrap::montage_id_for(a.montage_path);
    return synthesized != 0 ? bootstrap::montage_for(a.montage_path, synthesized) : std::nullopt;
}

/// The AbilityComponent of an actor of the registry, or null.
repl::Subobject* ability_component_of(world::WorldActor& a) {
    for (repl::Subobject& s : a.actor.subobjects) {
        if (s.obj.schema && std::string(s.obj.schema->name) == "UAoCAbilityComponent") return &s;
    }
    return nullptr;
}

/// Copies the exact ReplicatedRecordsToLoad element for `ability_guid` from the owner's pawn when present, else constructs one with kTypeAbilityRecord.
repl::ElementState record_element_for(const repl::Actor& owner_pawn, const protocol::emit::FIntrepidNetworkGUID& ability_comp_guid, int64_t ability_guid) {
    if (const repl::Subobject* owner_comp = owner_pawn.find(ability_comp_guid); owner_comp && owner_comp->obj.schema) {
        if (const repl::Value* v = owner_comp->obj.state.get(*owner_comp->obj.schema, "ReplicatedRecordsToLoad")) {
            if (const auto* list = v->get_if<repl::ArrayValue>()) {
                for (const repl::ElementState& e : list->elements) {
                    const auto it = e.values.find(1);
                    if (it != e.values.end() && it->second.get_if<int64_t>() && *it->second.get_if<int64_t>() == ability_guid) return e;
                }
            }
        }
    }
    repl::ElementState e;
    e.values[1] = repl::Value::i64(ability_guid);
    e.values[2] = repl::Value::i64(content::kTypeAbilityRecord);
    e.values[3] = repl::Value(repl::NameValue::hardcoded_name(0));
    return e;
}

/// Ensures every ability GUID in `ability_guids` is listed in the observer AbilityComponent's ReplicatedRecordsToLoad (deduplicated and bounded to `max_dynamic` non-emote entries).
bool ensure_shown_records(repl::Subobject& comp, const repl::Actor& owner_pawn, const protocol::emit::FIntrepidNetworkGUID& owner_ability_guid,
                          const std::vector<int64_t>& ability_guids, size_t max_dynamic) {
    if (!comp.obj.schema || ability_guids.empty()) return true;
    const auto& cls = *comp.obj.schema;
    repl::ArrayValue records;
    if (const repl::Value* cur = comp.obj.state.get(cls, "ReplicatedRecordsToLoad")) {
        if (const auto* arr = cur->get_if<repl::ArrayValue>()) records = *arr;
    }
    std::set<int64_t> present;
    size_t dynamic_count = 0;
    for (const repl::ElementState& e : records.elements) {
        const auto it = e.values.find(1);
        const int64_t* g = it == e.values.end() ? nullptr : it->second.get_if<int64_t>();
        if (!g) continue;
        if (present.insert(*g).second && !content::is_emote_ability(*g)) ++dynamic_count;
    }
    bool changed = false;
    for (const int64_t guid : ability_guids) {
        if (guid == 0 || present.count(guid) != 0) continue;
        const bool is_emote = content::is_emote_ability(guid);
        if (!is_emote && dynamic_count >= max_dynamic) continue;
        records.elements.push_back(record_element_for(owner_pawn, owner_ability_guid, guid));
        present.insert(guid);
        if (!is_emote) ++dynamic_count;
        changed = true;
    }
    if (!changed) return true;
    return comp.obj.state.set(cls, "ReplicatedRecordsToLoad", repl::Value(std::move(records)));
}

/// An element of ReplicatedActiveAbilities as another player's client is shown it: all 17 handles of the item, mirroring self/target 3-word GUIDs, target transforms, PvP force flag, and naming the shown pawn as Instigator.
repl::ElementState shown_item_state(const bootstrap::ActiveAbilityItem& a, const protocol::emit::FIntrepidNetworkGUID& pawn,
                                    const protocol::emit::FIntrepidNetworkGUID& self_cylinder, const protocol::emit::FIntrepidNetworkGUID& montage) {
    repl::ElementState es;
    auto& v = es.values;
    v[1] = repl::Value::i64(a.ability_guid);
    v[2] = repl::Value::i64(a.server_instance_id);
    repl::ArrayValue targets;
    if (a.targets_self && self_cylinder.is_valid()) {
        repl::ElementState t;
        t.values[1] = repl::Value(self_cylinder);
        targets.elements.push_back(std::move(t));
    }
    for (const protocol::emit::FIntrepidNetworkGUID& g : a.target_objects) {
        if (!g.is_valid()) continue;
        repl::ElementState t;
        t.values[1] = repl::Value(g);
        targets.elements.push_back(std::move(t));
    }
    v[3] = repl::Value(std::move(targets));
    repl::ArrayValue transforms;
    for (const repl::Vec3d& p : a.target_transforms) {
        repl::ElementState tt;
        tt.values[1] = repl::Value(repl::Quat{0.0, 0.0, 0.0});
        tt.values[2] = repl::Value(p);
        tt.values[3] = repl::Value(repl::Vec3d{1.0, 1.0, 1.0});
        transforms.elements.push_back(std::move(tt));
    }
    v[4] = repl::Value(std::move(transforms));
    v[5] = repl::Value::boolean(a.pvp_force); // bPvpForceFlag
    v[6] = repl::Value::i64(0);               // ReplicatedProgressInfo.NumDisruptiveHits
    v[7] = repl::Value::f32(0);               // .TotalDisruptionSeconds
    v[8] = repl::Value::f32(a.cast_duration); // .CastDuration
    v[9] = repl::Value::boolean(a.branch_predicted);
    v[10] = repl::Value(repl::NameValue::plain(a.montage_group));
    v[11] = repl::Value(montage);
    v[12] = repl::Value::f32(a.play_rate);
    v[13] = repl::Value::f32(a.montage_position);
    v[14] = repl::Value::boolean(a.may_jump_to_position);
    v[15] = repl::Value::i64(a.animation_counter);
    v[16] = repl::Value::u64(a.mesh_yaw);
    v[17] = repl::Value(pawn);
    return es;
}

}  // namespace

bool PlayerSession::apply_ability_change(const bootstrap::AbilityChange& change) {
    if (!pb_.apply_ability_change(change)) return false;
    if (!change.abilities_removed.empty() || !change.abilities_added.empty() || !change.abilities_changed.empty()) {
        note_shown_abilities(change);
    }
    return true;
}

void PlayerSession::note_shown_abilities(const bootstrap::AbilityChange& change) {
    bool touched = false;
    for (const int64_t instance : change.abilities_removed) touched = shown_abilities_.erase(instance) > 0 || touched;
    for (const bootstrap::ActiveAbilityItem& a : change.abilities_added) {
        shown_abilities_[a.server_instance_id] = a;
        touched = true;
    }
    for (const bootstrap::ActiveAbilityItem& a : change.abilities_changed) {
        const auto it = shown_abilities_.find(a.server_instance_id);
        if (it == shown_abilities_.end()) continue;
        it->second = a;
        touched = true;
    }
    if (touched) shown_abilities_dirty_ = true;
}

void PlayerSession::run_shown_abilities(Connection& conn, Clock::time_point now) {
    (void)conn;
    if (!shown_abilities_dirty_ || !registry_ || world_pawn_ == 0) return;   // (before the pawn the others are shown is in the world, the items wait here)
    shown_abilities_dirty_ = false;
    std::vector<int64_t> gone, changed, fresh;   // the instances to take off the shown pawn, to change on it, and to put on it
    for (const auto& [instance, shown] : shown_abilities_seen_) {
        const auto held = shown_abilities_.find(instance);
        if (held == shown_abilities_.end()) gone.push_back(instance);
        else if (!shown_alike(shown.item, held->second)) changed.push_back(instance);
    }
    for (const auto& [instance, item] : shown_abilities_) {
        if (!shown_abilities_seen_.count(instance)) fresh.push_back(instance);
    }
    if (gone.empty() && changed.empty() && fresh.empty()) return;
    std::vector<int64_t> fresh_guids;
    fresh_guids.reserve(fresh.size());
    for (const int64_t instance : fresh) fresh_guids.push_back(shown_abilities_.at(instance).ability_guid);
    bool failed = false;
    const bool done = registry_->modify(world_pawn_, world::Change::State, [&](world::WorldActor& actor) {
        repl::Subobject* comp = ability_component_of(actor);
        repl::FastArrayState* array = comp ? comp->obj.arrays.get(*comp->obj.schema, "ReplicatedActiveAbilities") : nullptr;
        if (!comp || !array) {
            failed = true;
            return;
        }
        // Ensure required ability records are present in ReplicatedRecordsToLoad in the same state update before updating ReplicatedActiveAbilities.
        if (!ensure_shown_records(*comp, pb_.pawn(), pb_.setup().guids.ability, fresh_guids, kMaxShownDynamicRecords)) {
            failed = true;
        }
        const protocol::emit::FIntrepidNetworkGUID pawn = actor.actor.guid;
        const protocol::emit::FIntrepidNetworkGUID self_cylinder = pb_.setup().guids.collision_cylinder;
        const auto guid_of = [](const bootstrap::ActiveAbilityItem& item) {
            const auto montage = montage_of(item);
            return montage ? montage->guid : protocol::emit::FIntrepidNetworkGUID{};
        };
        const auto erase_clock = [&](int32_t element) {
            auto& clocks = actor.player.active_montages;
            clocks.erase(std::remove_if(clocks.begin(), clocks.end(), [element](const world::PlayerInfo::ActiveMontageClock& c) { return c.element == element; }), clocks.end());
        };
        const auto set_clock = [&](int32_t element, const bootstrap::ActiveAbilityItem& item) {
            if (!montage_of(item)) {
                erase_clock(element);
                return;
            }
            for (world::PlayerInfo::ActiveMontageClock& c : actor.player.active_montages) {
                if (c.element == element) {
                    c.base_position = item.montage_position;
                    c.play_rate = item.play_rate;
                    c.cast_duration = item.cast_duration;
                    c.started = now;
                    return;
                }
            }
            actor.player.active_montages.push_back({element, item.montage_position, item.play_rate, item.cast_duration, now});
        };
        // Prune previously retired (Montage == 0) elements right as a new ability starts; elements retired on this tick are appended below so a same-tick stop is never collapsed into a delete.
        if (!fresh.empty() && !shown_abilities_retired_.empty()) {
            for (const int32_t element : shown_abilities_retired_) {
                array->remove(element);
                array->mark_array_dirty();
                erase_clock(element);
            }
            shown_abilities_retired_.clear();
        }
        for (const int64_t instance : gone) {
            const ShownAbility& shown = shown_abilities_seen_.at(instance);
            if (!montage_of(shown.item).has_value()) {
                array->remove(shown.element);
                array->mark_array_dirty();   // (a removal moves the array's key by two, as the owner's pawn does)
                erase_clock(shown.element);
                shown_abilities_seen_.erase(instance);
                continue;
            }
            // If a fresh ability on this same tick plays a live montage in the same MontageGroup, remove the old element directly rather than emitting a same-delta Montage=0 change for that group.
            bootstrap::ActiveAbilityItem* replacement = nullptr;
            for (const int64_t next_id : fresh) {
                bootstrap::ActiveAbilityItem& next = shown_abilities_.at(next_id);
                if (next.montage_group == shown.item.montage_group && montage_of(next).has_value()) {
                    replacement = &next;
                    break;
                }
            }
            if (replacement) {
                if (replacement->ability_guid == shown.item.ability_guid && replacement->animation_counter == shown.item.animation_counter) {
                    replacement->animation_counter = shown.item.animation_counter + 1;
                }
                array->remove(shown.element);
                array->mark_array_dirty();
                erase_clock(shown.element);
                shown_abilities_seen_.erase(instance);
            } else {
                // Stop a still-playing ability on observers with an in-place Montage=0 change and incremented AnimationCounter, then keep its element retired until a later tick adds a fresh ability.
                bootstrap::ActiveAbilityItem cleared = shown.item;
                cleared.montage_path.clear();
                cleared.montage_guid = 0;
                cleared.branch_predicted = false;
                cleared.targets_self = false;
                cleared.target_objects.clear();
                cleared.target_actors.clear();
                cleared.target_transforms.clear();
                cleared.animation_counter = shown.item.animation_counter + 1;
                if (array->change(shown.element, shown_item_state(cleared, pawn, self_cylinder, protocol::emit::FIntrepidNetworkGUID{}))) {
                    erase_clock(shown.element);
                    shown_abilities_retired_.push_back(shown.element);
                    shown_abilities_seen_.erase(instance);
                } else {
                    failed = true;
                }
            }
        }
        for (const int64_t instance : changed) {
            ShownAbility& shown = shown_abilities_seen_.at(instance);
            bootstrap::ActiveAbilityItem& item = shown_abilities_.at(instance);
            if (montage_of(shown.item).has_value() && !montage_of(item).has_value() && item.animation_counter == shown.item.animation_counter) {
                item.animation_counter = shown.item.animation_counter + 1;
            }
            const bootstrap::ActiveAbilityItem prev = shown.item;
            if (array->change(shown.element, shown_item_state(item, pawn, self_cylinder, guid_of(item)))) {
                shown.item = item;
                if (!montage_of(item)) {
                    erase_clock(shown.element);
                } else if (prev.montage_path != item.montage_path || prev.montage_guid != item.montage_guid ||
                           !same_f32(prev.montage_position, item.montage_position) || !same_f32(prev.play_rate, item.play_rate) ||
                           prev.animation_counter != item.animation_counter) {
                    set_clock(shown.element, item);
                }
            } else {
                failed = true;
            }
        }
        for (const int64_t instance : fresh) {
            const bootstrap::ActiveAbilityItem& item = shown_abilities_.at(instance);
            const auto element = array->add(shown_item_state(item, pawn, self_cylinder, guid_of(item)));
            if (element) {
                shown_abilities_seen_[instance] = ShownAbility{*element, item};
                set_clock(*element, item);
            } else {
                failed = true;
            }
        }
        // The active montages' and target cylinders' exports ride with the AbilityComponent's block until each connection has acknowledged them.
        // Items whose montage has been cleared carry no exports so retired items never retain stale target or montage exports.
        actor.ability_exports.clear();
        std::set<uint64_t> named_montages;
        std::set<uint64_t> named_targets;
        for (const auto& [instance, shown] : shown_abilities_seen_) {
            const auto montage = montage_of(shown.item);
            if (!montage) continue;
            if (named_montages.insert(montage->guid.ObjectId).second) actor.ability_exports.push_back(montage->chain);
            if (shown.item.targets_self && pawn.is_valid() && self_cylinder.is_valid() && named_targets.insert(self_cylinder.ObjectId).second) {
                actor.ability_exports.push_back(bootstrap::PlayerBootstrap::npc_component_export(pawn, self_cylinder));
            }
            for (size_t i = 0; i < shown.item.target_objects.size() && i < shown.item.target_actors.size(); ++i) {
                const auto& t_actor = shown.item.target_actors[i];
                const auto& t_comp = shown.item.target_objects[i];
                if (t_actor.is_valid() && t_comp.is_valid() && named_targets.insert(t_comp.ObjectId).second) {
                    actor.ability_exports.push_back(bootstrap::PlayerBootstrap::npc_component_export(t_actor, t_comp));
                }
            }
        }
    });
    if (!done || failed) {
        if (++emote_shown_failures_ <= kLoggedPerKind) {
            spdlog::warn("[abilities] {}: the pawn the other players are shown does not take the ability items ({}): they do not see this player's abilities", name(),
                         done ? "an item or record does not fit" : "the pawn is not in the world");
        }
    }
}

/// The client call of the emote feature: ServerPlayEmote, a call of the PlayerController (session/rpc_table.h).
void PlayerSession::register_emotes_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerPlayEmote", [](PlayerSession& s, const RpcContext& c) { s.on_play_emote(c.conn, c.rpc, c.now); });
}

}}  // namespace aoc::worldd
