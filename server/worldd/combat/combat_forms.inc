// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/combat_forms.inc
//
//  The changes of form a creature's state tree makes (combat/npc_form.h, and the `forms`, `leash` and `spawn_forms` columns of the creature table):
//
//    The Hoarder starts closed: untargetable, no nameplate.  When its fight begins its tree plays "Transit To Open" with IsClosed false, and when that is over it is targetable and shows its name.  On a
//    broken leash it walks home, plays "Transit To Close" with IsClosed true, and is untargetable with its nameplate hidden again.  While it is closed the world refuses every cast, auto-attack and hit
//    of a player on it (TargetInfo::targetable), as the clients are told it cannot be targeted (CombatInfo.bNotTargetable, UNPCInfo.bHideNameplate, CombatInfo.AnimBPValues).
//
//    The Animated Armor Blaster's ArcaneBlast puts its blast mode on it (an effect the clients are shown); on a broken leash its tree plays "Go To Normal Mode", whose hit takes the blast mode off and puts
//    the ambient effect on, before the creature walks home.
//
//  (included by combat_world.cpp)
// ============================================================================

bool CombatWorld::plays_form(const Npc& n, const abilities::AbilityDef& def) const {
    if (!n.anim) return false;
    const bool sets_a_form = std::any_of(n.anim->begin(), n.anim->end(), [&](const CreatureAbility& t) { return t.ability == def.row.guid && !t.forms.empty(); });
    return sets_a_form && is_form_move(def, catalog_, data_.ids().health);
}

namespace {

/// Whether a task of a tree is the move that opens a creature: one its tree plays when the fight begins (no fight task, no leash move) and that makes it targetable when it is over.
bool opens_the_creature(const CreatureAbility& t) {
    if (t.unknown || t.off || t.fight || !t.leash.empty()) return false;
    return std::any_of(t.forms.end.begin(), t.forms.end.end(), [](const FormSet& s) { return s.kind == FormSet::Kind::Targetable && s.flag; });
}

}  // namespace

std::vector<FormSet> CombatWorld::initial_form(const std::string& archetype) const {
    const std::vector<FormSet>* start = anim_ ? anim_->spawn_forms_of(archetype) : nullptr;
    if (!start) return {};
    const std::vector<CreatureAbility>* rows = anim_->abilities_of(archetype);
    const bool opens = rows && std::any_of(rows->begin(), rows->end(), opens_the_creature);
    std::vector<FormSet> out;
    for (const FormSet& s : *start) {
        if (!opens && s.kind != FormSet::Kind::Anim) continue;   // (a creature whose tree has no move that opens it is never left closed: nothing in the world would open it)
        out.push_back(s);
    }
    return out;
}

bool CombatWorld::npc_targetable(const world::WorldActor& a) const {
    if (const auto it = npcs_.find(a.id); it != npcs_.end()) return it->second->form.targetable;
    // a creature that is no combatant yet is in the form its tree starts it in: a closed Hoarder is no target before anyone has looked at it
    FormState form;
    form.apply(initial_form(a.npc.archetype));
    return form.targetable;
}

bool CombatWorld::targetable(uint64_t actor_id) const {
    const world::WorldActor* a = registry_.find(actor_id);
    return !a || a->kind != world::ActorKind::Npc || npc_targetable(*a);
}

FormState CombatWorld::form_of(uint64_t actor_id) const {
    const auto it = npcs_.find(actor_id);
    return it == npcs_.end() ? FormState{} : it->second->form;
}

void CombatWorld::apply_form(Npc& n, const std::vector<FormSet>& sets) {
    if (sets.empty() || n.dead) return;
    if (n.form.apply(sets)) write_form(registry_, n.actor_id, n.form);
}

void CombatWorld::start_form(Npc& n) {
    n.form = {};
    n.form_open = false;
    form_later_.erase(std::remove_if(form_later_.begin(), form_later_.end(), [&](const FormLater& f) { return f.npc == n.actor_id; }), form_later_.end());
    const std::vector<FormSet> start = initial_form(n.archetype);
    if (start.empty()) return;
    n.form.apply(start);
    write_form(registry_, n.actor_id, n.form);
}

void CombatWorld::schedule_form(Npc& n, double at, const std::vector<FormSet>* sets) {
    if (sets && !sets->empty()) form_later_.push_back({n.actor_id, at, sets});
}

void CombatWorld::advance_forms(double now) {
    for (size_t i = 0; i < form_later_.size();) {
        if (form_later_[i].at > now) {
            ++i;
            continue;
        }
        const FormLater due = form_later_[i];
        form_later_.erase(form_later_.begin() + static_cast<std::ptrdiff_t>(i));
        const auto it = npcs_.find(due.npc);
        if (it == npcs_.end()) continue;
        if (due.sets) apply_form(*it->second, *due.sets);
        // a creature the move stopped on its way home goes on when the move is over
        if (due.home && npcs_world_ && it->second->returning && !it->second->dead) npcs_world_->order_return_home(due.npc);
    }
}

bool CombatWorld::cast_form_row(Npc& n, const CreatureAbility& row, uint64_t target, double now) {
    const abilities::AbilityDef* def = catalog_.ability(row.ability);
    if (!def || !animates(n, *def) || n.dead) return false;
    PlayerPort* port = player(target);
    if (!port && !players_.empty()) port = players_.front();   // (the move names no target: any player's port will do to play it)
    if (!port) return false;
    Attack a;
    a.ability = def;
    a.task = &row;
    a.windup_ms = static_cast<int>(cfg_.default_windup * 1000);
    const size_t before = pending_.size();
    start_attack(n, port->actor_id(), now, &a);
    if (pending_.size() <= before || !pending_.back().animated || pending_.back().npc != n.actor_id) return false;
    n.hold_until = std::max(n.hold_until, n.next_attack_at);   // (the tree does nothing else while the state plays: the creature stands for the montage)
    return true;
}

const CreatureAbility* CombatWorld::form_row(const Npc& n, const char* leash) const {
    if (!n.anim) return nullptr;
    for (const CreatureAbility& t : *n.anim) {
        if (t.unknown || t.off || t.forms.empty()) continue;
        if (leash && std::string_view(leash) == "open") {
            if (opens_the_creature(t)) return &t;   // (the move that opens it)
            continue;
        }
        if (leash && t.leash == leash) return &t;
    }
    return nullptr;
}

void CombatWorld::begin_form_open(Npc& n, uint64_t target, double now) {
    if (n.form_open || n.dead) return;
    form_later_.erase(std::remove_if(form_later_.begin(), form_later_.end(), [&](const FormLater& f) { return f.npc == n.actor_id; }), form_later_.end());   // (a close that was still to finish is cancelled)
    n.form_open = true;
    const CreatureAbility* row = form_row(n, "open");
    if (row && cast_form_row(n, *row, target, now)) return;   // (its own sets follow: the start now, the end when the montage is over)
    // the tree has no move that opens it, or the move cannot play: it opens at once with the sets its states make, so that a creature that fights is never left a closed chest nobody can hit
    if (row) {
        apply_form(n, row->forms.start);
        apply_form(n, row->forms.end);
        return;
    }
    if (!n.form.targetable || !n.form.nameplate) {
        apply_form(n, {FormSet{FormSet::Kind::Targetable, std::string(), true, 0.0f}, FormSet{FormSet::Kind::Nameplate, std::string(), true, 0.0f}});
    }
}

void CombatWorld::play_leash_form(Npc& n, const char* when, double now) {
    if (n.dead) return;
    const CreatureAbility* row = form_row(n, when);
    if (!row) return;
    if (!cast_form_row(n, *row, 0, now)) {
        apply_form(n, row->forms.start);
        apply_form(n, row->forms.end);
        return;
    }
    // the move stops the creature for its montage: a creature on its way home goes on when it is over
    if (std::string_view(when) == "first") form_later_.push_back({n.actor_id, n.next_attack_at, nullptr, true});
}

void CombatWorld::close_form(Npc& n, double now) {
    // the creature is home: a tree that plays a move on the way back (the Hoarder's closing) plays it now, and every creature that started in a form is back in it when that is over
    const CreatureAbility* row = form_row(n, "home");
    n.form_open = false;
    form_later_.erase(std::remove_if(form_later_.begin(), form_later_.end(), [&](const FormLater& f) { return f.npc == n.actor_id; }), form_later_.end());
    if (row) {
        play_leash_form(n, "home", now);
        return;
    }
    if (!initial_form(n.archetype).empty()) start_form(n);
}

void CombatWorld::land_form_effects(Npc& n, const abilities::HitDef& hit, double now) {
    // takes off what the hit's removal list names, then puts on what it applies: both on the creature itself, as the clients see them (its CurrentEffects)
    if (!hit.remove_effects.empty()) {
        remove_effects_from_npc(n.actor_id, hit, now);
        for (auto it = n.own_effects.begin(); it != n.own_effects.end();) {
            const bool named = std::find(hit.remove_effects.begin(), hit.remove_effects.end(), it->first) != hit.remove_effects.end();
            it = named && n.starting_effects.count(it->first) == 0 ? n.own_effects.erase(it) : std::next(it);
        }
    }
}
