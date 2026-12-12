// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/combat_forms_tests.inc
//
//  Registered tests of test_worldd_combat: the changes of form a creature's state tree makes, on the real rows.
//
//  The Hoarder is a closed chest (CombatInfo.bNotTargetable, UNPCInfo.bHideNameplate, no animation values: the retail open the project holds is that) until its fight begins: its tree plays "Transit To Open"
//  with IsClosed false, and when the 1.0 s montage is over it is targetable and shows its name.  On a broken leash it walks home, plays "Transit To Close" with IsClosed true, and is closed again.  The
//  world refuses every cast, auto-attack and hit of a player on it while it is closed.  The Animated Armor Blaster's ArcaneBlast puts its blast mode on it (BlastMode true, the effect shown to the clients);
//  on a broken leash its tree plays "Go To Normal Mode": BlastMode false, and its hit takes the blast mode off and puts the ambient effect on.  The Hoarder's closing up in the middle of a fight (its
//  Recovery states) is held: its rows say why.
//  (included by test_worldd_combat's camps unit after the camp tests, which define the Scene; every test registers itself, see tests/README.md)
// ============================================================================

#define FORM_CHECK(cond, msg) do { \
    if (cond) { std::printf("  [ok ] %s\n", msg); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", msg); std::fflush(stdout); ++g_fail; } \
} while (0)
#define FORM_CHECKF(cond, ...) do { \
    char form_line[1024]; \
    std::snprintf(form_line, sizeof form_line, __VA_ARGS__); \
    if (cond) { std::printf("  [ok ] %s\n", form_line); std::fflush(stdout); ++g_pass; } \
    else { std::printf("  [FAIL] %s\n", form_line); std::fflush(stdout); ++g_fail; } \
} while (0)

namespace creature_forms {

namespace repl = aoc::protocol::repl;
using camp_fighters::Scene;
using camp_fighters::kDt;

constexpr int64_t kOpen = 6064628782404599808ll;                 // Hoarder_TransitToOpen
constexpr int64_t kClose = 6064628782410760193ll;                // Hoarder_TransitToClose
constexpr int64_t kCloseRecovery = 6064628782444380162ll;        // Hoarder_TransitToClose_Recovery (its own effect: the Recovery)
constexpr int64_t kOpenRemoveRecovery = 6064628894441930752ll;   // Hoarder_TransitToOpen_RemoveRecovery (its hit takes the Recovery off)
constexpr int64_t kRecoveryEffect = 6064628782446542852ll;       // Hoarder_Recovery: 20 s, a Tick hit every second that heals its holder
constexpr int64_t kGoToNormal = 6064630881844133892ll;           // AnimatedArmor_Blaster_GoToNormalMode
constexpr int64_t kArcaneBlast = 6064630876866084982ll;          // AnimatedArmor_Blaster_ArcaneBlast
constexpr int64_t kBlastMode = 6064630881779646466ll;            // AnimatedArmor_Blaster_BlastMode (infinite, hidden)
constexpr int64_t kAmbient = 6064631272240971776ll;              // AnimatedArmor_Ambient (infinite, hidden)
constexpr int64_t kSklarishaBury = 6064633136201925582ll;        // Sklarisha_Nymph_TransformBury (a spawn: out of this slice)

using Rows = std::vector<combat::CreatureAbility>;

/// The rows of `ability` in a tree, by the test the caller gives.
inline std::vector<const combat::CreatureAbility*> rows_of(const Rows* rows, int64_t ability) {
    std::vector<const combat::CreatureAbility*> out;
    if (rows) {
        for (const combat::CreatureAbility& t : *rows) {
            if (t.ability == ability) out.push_back(&t);
        }
    }
    return out;
}

inline std::string text_of(const std::vector<combat::FormSet>& sets) {
    std::string out;
    for (const combat::FormSet& s : sets) {
        out += (out.empty() ? "" : ";");
        out += s.kind == combat::FormSet::Kind::Anim ? "anim." + s.key : s.kind == combat::FormSet::Kind::Targetable ? "targetable" : "nameplate";
        out += s.flag ? "=1" : "=0";
    }
    return out;
}

/// What an update to a client says of a creature's form: the flags and the animation values in the CombatInfo and the creature's UNPCInfo it holds.
struct FormUpdate {
    bool                        combat_block = false, info_block = false;
    std::optional<bool>         not_targetable, hide_nameplate;
    bool                        anim_sent = false;
    struct Element {
        std::optional<std::string> key;
        std::optional<bool>        flag;
        std::optional<float>       number;
    };
    std::vector<Element>        anim;   // the elements of the update's AnimBPValues, with the fields the update lists of each (a later update lists only what changed), in order
    size_t                      anim_count = 0;
    size_t                      bits = 0;         // the bits of the CombatInfo's block
};

/// Takes the update the world has pending for `actor` (the way a client's view would) and says what it holds of the form.
inline FormUpdate form_in_update(world::WorldActor& actor, repl::ActorShadow& shadow) {
    FormUpdate out;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_update_blocks(actor.actor, shadow, blocks)) return out;
    for (const repl::ContentBlock& b : blocks) {
        if (!b.sub || !b.sub->obj.schema) continue;
        const std::string cls = b.sub->obj.schema->name;
        if (cls != "UNPCCombatInfo" && cls != "UNPCInfo") continue;
        const aoc::protocol::schema::ClassSchema& schema = *b.sub->obj.schema;
        const auto state = repl::load_object_state(schema, b.payload.data(), b.payload.bit_pos(), b.has_rep_layout);
        if (!state) continue;
        const auto flag = [&](const char* path) -> std::optional<bool> {
            const repl::Value* v = schema.command(path) ? state->state.get(schema, path) : nullptr;
            const bool* b2 = v ? v->get_if<bool>() : nullptr;
            return b2 ? std::optional<bool>(*b2) : std::nullopt;
        };
        if (cls == "UNPCInfo") {
            out.info_block = true;
            if (const auto v = flag("bHideNameplate")) out.hide_nameplate = v;
            continue;
        }
        out.combat_block = true;
        out.bits = b.payload.bit_pos();
        if (const auto v = flag("bNotTargetable")) out.not_targetable = v;
        const repl::Value* held = schema.command("AnimBPValues") ? state->state.get(schema, "AnimBPValues") : nullptr;
        const repl::ArrayValue* values = held ? held->get_if<repl::ArrayValue>() : nullptr;
        if (!values) continue;
        out.anim_sent = true;
        out.anim_count = values->elements.size();
        for (const repl::ElementState& e : values->elements) {
            FormUpdate::Element v;
            if (const auto k = e.values.find(1); k != e.values.end()) {
                if (const std::string* text = k->second.get_if<std::string>()) v.key = *text;
            }
            if (const auto k = e.values.find(2); k != e.values.end()) {
                if (const bool* b3 = k->second.get_if<bool>()) v.flag = *b3;
            }
            if (const auto k = e.values.find(3); k != e.values.end()) {
                if (const float* f3 = k->second.get_if<float>()) v.number = *f3;
            }
            out.anim.push_back(std::move(v));
        }
    }
    return out;
}

inline combat::FormState form_of_actor(Scene& s, uint64_t id) {
    combat::FormState out;
    if (const world::WorldActor* a = s.w.registry.find(id)) combat::read_form(*a, out);
    return out;
}

/// A player's resolved hit on a creature: `amount` of Health.
inline combat::Delivery player_hit(Scene& s, uint64_t id, double now, double amount = 50.0) {
    combat::Resolved r;
    r.mods.push_back({1, content::kGuidHealth, -amount});
    r.threat = amount;
    return s.world.apply_hit_to_npc(id, 77, r, now);
}

}  // namespace creature_forms

// ---- F1: what the tables say ----------------------------------------------------------------------------------------------------------------------------------------------------------------------
// The Hoarder's rows: the opening its tree plays when its fight begins (the form tasks: IsClosed false, then targetable and nameplate), the closing on a broken leash (IsClosed true, then untargetable and
// nameplate hidden), and its state when it spawns (untargetable, nameplate hidden).  Its closing up in the middle of a fight stays held, with the reason.  The Animated Armor's rows: ArcaneBlast sets
// BlastMode, and Go To Normal Mode, played on a broken leash before the walk home, unsets it.  The retail open the project holds of a Hoarder is closed: untargetable, no nameplate, no animation values.
void test_the_forms_the_trees_of_the_hoarder_and_the_animated_armor_set_are_in_the_tables(Fixture& f) {
    using namespace creature_forms;
    std::printf("the creature tables say the Hoarder starts untargetable with its nameplate hidden, opens when its fight begins and closes on a broken leash; the Animated Armor's blast mode is set by its volley and unset on a broken leash\n");
    combat::NpcAbilityData tables;
    if (!load_creature_tables(tables)) return;
    const std::string hoarder = camp_fighters::path_of(f, "Hoarder");
    const std::string armor = camp_fighters::path_of(f, "AnimatedArmor_Blaster");
    FORM_CHECK(!hoarder.empty() && !armor.empty(), "the data has the Hoarder and the Animated Armor Blaster");
    if (hoarder.empty() || armor.empty()) return;
    // the Hoarder
    const std::vector<combat::FormSet>* start = tables.spawn_forms_of(hoarder);
    FORM_CHECKF(start && text_of(*start) == "targetable=0;nameplate=0", "its tree starts it untargetable with its nameplate hidden (spawn_forms: \"%s\")", start ? text_of(*start).c_str() : "none");
    const Rows* rows = tables.abilities_of(hoarder);
    const combat::CreatureAbility* open = nullptr;
    const combat::CreatureAbility* close = nullptr;
    for (const combat::CreatureAbility* r : rows_of(rows, kOpen)) {
        if (!r->unknown && !r->fight && r->leash.empty()) open = r;
    }
    for (const combat::CreatureAbility* r : rows_of(rows, kClose)) {
        if (!r->unknown && r->leash == "home") close = r;
    }
    FORM_CHECK(open != nullptr, "the row of its Transit To Open that its tree plays when its fight begins is no longer held");
    FORM_CHECK(close != nullptr, "the row of its Transit To Close that its tree plays on a broken leash, after the walk home, is no longer held");
    if (open) {
        FORM_CHECKF(text_of(open->forms.start) == "anim.IsClosed=0", "opening: IsClosed is set false with the move (\"%s\")", text_of(open->forms.start).c_str());
        FORM_CHECKF(text_of(open->forms.end) == "targetable=1;nameplate=1", "opening: targetable and the nameplate follow when the move is over (\"%s\")", text_of(open->forms.end).c_str());
        const abilities::AbilityDef* def = f.catalog->ability(open->ability);
        FORM_CHECK(def && def->hits.empty() && def->effects.empty(), "the move has no hit and no effect of its own: the change is the tree's");
    }
    if (close) {
        FORM_CHECKF(text_of(close->forms.start) == "anim.IsClosed=1", "closing: IsClosed is set true with the move (\"%s\")", text_of(close->forms.start).c_str());
        FORM_CHECKF(text_of(close->forms.end) == "targetable=0;nameplate=0", "closing: untargetable and the nameplate hidden follow when the move is over (\"%s\")", text_of(close->forms.end).c_str());
    }
    size_t held_recovery = 0;
    for (const int64_t a : {kOpen, kClose, kCloseRecovery, kOpenRemoveRecovery}) {
        for (const combat::CreatureAbility* r : rows_of(rows, a)) {
            if (r->unknown && r->why.find("Hoarder Recovery") != std::string::npos) ++held_recovery;
        }
    }
    FORM_CHECKF(held_recovery == 4, "the four rows its Recovery states play (close, open, close recovery, open remove recovery) stay held, and say why (%zu)", held_recovery);
    // who applies and who takes off the Recovery effect: the data
    const abilities::AbilityDef* close_recovery = f.catalog->ability(kCloseRecovery);
    const abilities::AbilityDef* open_remove = f.catalog->ability(kOpenRemoveRecovery);
    const abilities::EffectDef* recovery = f.catalog->effect(kRecoveryEffect);
    bool listed = false, removed = false;
    if (close_recovery) {
        for (const auto& [key, guid] : close_recovery->effects) listed = listed || guid == kRecoveryEffect;
    }
    if (open_remove) {
        for (const content::AbilityHitRow& r : open_remove->hits) {
            if (const abilities::HitDef* hit = f.catalog->hit(r.hit_guid)) {
                removed = removed || std::find(hit->remove_effects.begin(), hit->remove_effects.end(), kRecoveryEffect) != hit->remove_effects.end();
            }
        }
    }
    FORM_CHECK(listed && removed && recovery, "the Recovery effect is put on by Transit To Close Recovery (its own effect) and taken off by the hit of Transit To Open Remove Recovery (its removal list)");
    if (recovery) {
        FORM_CHECKF(combat::effect_heals_holder(*recovery, *f.catalog, content::kGuidHealth) && std::fabs(recovery->row.tick_timer - 1.0) < 1e-9, "the Recovery heals its holder with a Tick hit every %.1f s, as the heals' own check reads it", recovery->row.tick_timer);
    }
    // the Sklarisha's transform is a spawn: it stays held
    size_t sklarisha = 0, held = 0;
    for (const auto& [archetype, list] : tables.by_kind()) {
        for (const combat::CreatureAbility& t : list) {
            if (t.ability != kSklarishaBury) continue;
            ++sklarisha;
            held += t.unknown ? 1 : 0;
        }
    }
    FORM_CHECKF(sklarisha > 0 && held == sklarisha, "the Sklarisha Nymph's transform stays held (%zu of %zu rows)", held, sklarisha);
    // the Animated Armor
    const Rows* armor_rows = tables.abilities_of(armor);
    const auto blast = rows_of(armor_rows, kArcaneBlast);
    const auto normal = rows_of(armor_rows, kGoToNormal);
    FORM_CHECKF(blast.size() == 1 && text_of(blast[0]->forms.start) == "anim.BlastMode=1", "ArcaneBlast sets BlastMode true with the move (\"%s\")", blast.empty() ? "no row" : text_of(blast[0]->forms.start).c_str());
    FORM_CHECKF(normal.size() == 1 && !normal[0]->unknown && normal[0]->leash == "first" && text_of(normal[0]->forms.start) == "anim.BlastMode=0",
                "Go To Normal Mode is no longer held: its tree plays it on a broken leash before the walk home, and sets BlastMode false with it (leash \"%s\", \"%s\")", normal.empty() ? "no row" : normal[0]->leash.c_str(),
                normal.empty() ? "" : text_of(normal[0]->forms.start).c_str());
    const abilities::AbilityDef* to_normal = f.catalog->ability(kGoToNormal);
    FORM_CHECK(to_normal && combat::is_form_move(*to_normal, *f.catalog, content::kGuidHealth), "its hit is a swap of the creature's own effects: it applies the ambient effect and takes the blast mode off, on the creature alone");
    // the retail open of a Hoarder the project holds
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    FORM_CHECK(captured.has_value(), "the retail opens load");
    if (!captured) return;
    const spawns::OpenTemplate* retail = captured->template_for(hoarder);
    FORM_CHECK(retail != nullptr, "the retail captures hold one open of the Hoarder");
    if (!retail) return;
    bool targetable_known = false, not_targetable = false, hidden_known = false, hidden = false, anim_values = false;
    for (const spawns::ParsedBlock& b : retail->blocks) {
        if (!b.schema) continue;
        const std::string cls = b.schema->name;
        if (cls == "UNPCCombatInfo") {
            const repl::Value* v = b.schema->command("bNotTargetable") ? b.state.state.get(*b.schema, "bNotTargetable") : nullptr;
            const bool* flag = v ? v->get_if<bool>() : nullptr;
            targetable_known = flag != nullptr;
            not_targetable = flag && *flag;
            const repl::Value* a = b.schema->command("AnimBPValues") ? b.state.state.get(*b.schema, "AnimBPValues") : nullptr;
            const repl::ArrayValue* arr = a ? a->get_if<repl::ArrayValue>() : nullptr;
            anim_values = arr && !arr->elements.empty();
        } else if (cls == "UNPCInfo") {
            const repl::Value* v = b.schema->command("bHideNameplate") ? b.state.state.get(*b.schema, "bHideNameplate") : nullptr;
            const bool* flag = v ? v->get_if<bool>() : nullptr;
            hidden_known = flag != nullptr;
            hidden = flag && *flag;
        }
    }
    std::printf("  the retail open of the Hoarder (capture %d, channel %d, packet %d): bNotTargetable %s, bHideNameplate %s, AnimBPValues %s\n", retail->capture, retail->channel, retail->packet,
                targetable_known ? (not_targetable ? "1" : "0") : "absent", hidden_known ? (hidden ? "1" : "0") : "absent", anim_values ? "set" : "absent");
    FORM_CHECK(targetable_known && not_targetable && hidden_known && hidden && !anim_values, "the retail open of a Hoarder is closed: bNotTargetable 1, bHideNameplate 1, and it carries no animation value");
}

AOC_REGISTER_TEST(test_the_forms_the_trees_of_the_hoarder_and_the_animated_armor_set_are_in_the_tables);

// ---- F2: the wire --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------
// CombatInfo.AnimBPValues is a dynamic array of {Key: FString, BoolValue: bool, FloatValue: float}.  Three retail opens carry it (a Skeleton's Ambusher, a Skeleton Knight's Ambusher and BlackLung, a Guard's
// AlternateDeath); the world's write of a form is written with the generated schema and read back with it: the element shape of the retail opens, a first send that lists all three fields of each element,
// a later send that lists only what changed, the closing handle, and no bit after it.
void test_the_animation_values_are_written_and_read_back_with_the_generated_schema(Fixture& f) {
    using namespace creature_forms;
    std::printf("CombatInfo.AnimBPValues, bNotTargetable and bHideNameplate are written as the retail opens have them and read back to the bit with the generated schema\n");
    Scene s(f, 0, 6000);
    if (!s.ok()) return;
    const uint64_t id = s.spawn(camp_fighters::path_of(f, "Hoarder"), 0, 0, 20);
    FORM_CHECK(id != 0, "a Hoarder of the real rows stands in the world");
    world::WorldActor* actor = id ? s.w.registry.find(id) : nullptr;
    if (!actor) return;
    // what a retail open has: a Skeleton's CombatInfo with one animation value
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    if (!captured) return;
    const spawns::OpenTemplate* skeleton = captured->template_for(camp_fighters::path_of(f, "Skeleton"));
    const spawns::ParsedBlock* retail = nullptr;
    if (skeleton) {
        for (const spawns::ParsedBlock& b : skeleton->blocks) {
            if (b.schema && std::string(b.schema->name) == "UNPCCombatInfo") retail = &b;
        }
    }
    FORM_CHECK(retail != nullptr, "a retail open carries a CombatInfo with animation values (a Skeleton's)");
    const repl::ArrayValue* theirs = nullptr;
    if (retail) {
        const repl::Value* v = retail->state.state.get(*retail->schema, "AnimBPValues");
        theirs = v ? v->get_if<repl::ArrayValue>() : nullptr;
    }
    FORM_CHECK(theirs && !theirs->elements.empty(), "its AnimBPValues has an element");
    // the world's own write: the same value
    combat::FormState form;
    form.apply(combat::FormSet{combat::FormSet::Kind::Anim, "Ambusher", false, 0.0f});
    FORM_CHECK(combat::write_form(s.w.registry, id, form), "the world writes the form into the Hoarder's CombatInfo");
    actor = s.w.registry.find(id);
    const repl::Subobject* mine_sub = nullptr;
    for (const repl::Subobject& sub : actor->actor.subobjects) {
        if (sub.obj.schema && std::string(sub.obj.schema->name) == "UNPCCombatInfo") mine_sub = &sub;
    }
    const repl::Value* mine_value = mine_sub ? mine_sub->obj.state.get(*mine_sub->obj.schema, "AnimBPValues") : nullptr;
    const repl::ArrayValue* mine = mine_value ? mine_value->get_if<repl::ArrayValue>() : nullptr;
    FORM_CHECK(mine && theirs && mine->elements.size() == theirs->elements.size() && !mine->elements.empty() && mine->elements[0].values == theirs->elements[0].values,
               "the element the world writes is the retail element: the same key (field 1, an FString), bool (field 2) and float (field 3) as the capture's, value for value");
    // written with the generated schema and read back
    if (!mine_sub) return;
    const auto& schema = *mine_sub->obj.schema;
    repl::RepShadow shadow;
    aoc::protocol::emit::BunchWriter first;
    bool failed = false;
    const size_t first_bits = repl::write_rep_block(schema, mine_sub->obj.state, shadow, first, {}, &failed);
    FORM_CHECK(!failed && first_bits > 0, "the first send of the CombatInfo writes");
    size_t at = 0;
    const auto back = repl::read_rep_block(schema, first.data(), first.bit_pos(), at);
    FORM_CHECK(back.has_value() && at == first.bit_pos(), "it reads back to its last bit: the closing handle ends it and no bit follows");
    if (back) {
        const repl::Value* v = back->get(schema, "AnimBPValues");
        const repl::ArrayValue* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
        FORM_CHECK(arr && arr->elements.size() == 1 && arr->elements[0].values.size() == 3 && arr->elements[0].values == mine->elements[0].values, "the first send lists all three fields of the element, and they read back as written");
    }
    // a later send: the value changes, then a second one is added
    form.apply(combat::FormSet{combat::FormSet::Kind::Anim, "Ambusher", true, 0.0f});
    combat::write_form(s.w.registry, id, form);
    actor = s.w.registry.find(id);
    for (const repl::Subobject& sub : actor->actor.subobjects) {
        if (sub.obj.schema && std::string(sub.obj.schema->name) == "UNPCCombatInfo") mine_sub = &sub;
    }
    aoc::protocol::emit::BunchWriter second;
    const size_t second_bits = repl::write_rep_block(schema, mine_sub->obj.state, shadow, second, {}, &failed);
    size_t at2 = 0;
    const auto change = repl::read_rep_block(schema, second.data(), second.bit_pos(), at2);
    FORM_CHECK(!failed && second_bits > 0 && second_bits < first_bits && change.has_value() && at2 == second.bit_pos(), "a later send of the changed bool is smaller than the first and reads back to its last bit");
    if (change) {
        const repl::Value* v = change->get(schema, "AnimBPValues");
        const repl::ArrayValue* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
        FORM_CHECK(arr && arr->elements.size() == 1 && arr->elements[0].values.size() == 1 && arr->elements[0].values.count(2) == 1, "it lists only what changed: the element's BoolValue (field 2)");
    }
    form.apply(combat::FormSet{combat::FormSet::Kind::Anim, "IsClosed", false, 0.0f});
    combat::write_form(s.w.registry, id, form);
    actor = s.w.registry.find(id);
    for (const repl::Subobject& sub : actor->actor.subobjects) {
        if (sub.obj.schema && std::string(sub.obj.schema->name) == "UNPCCombatInfo") mine_sub = &sub;
    }
    aoc::protocol::emit::BunchWriter third;
    const size_t third_bits = repl::write_rep_block(schema, mine_sub->obj.state, shadow, third, {}, &failed);
    size_t at3 = 0;
    const auto added = repl::read_rep_block(schema, third.data(), third.bit_pos(), at3);
    FORM_CHECK(!failed && third_bits > 0 && added.has_value() && at3 == third.bit_pos(), "a send that adds a second element reads back to its last bit");
    if (added) {
        const repl::Value* v = added->get(schema, "AnimBPValues");
        const repl::ArrayValue* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
        FORM_CHECK(arr && arr->elements.size() == 2 && arr->elements[1].values.size() == 3 && arr->elements[1].values.at(1).get_if<std::string>() && *arr->elements[1].values.at(1).get_if<std::string>() == "IsClosed",
                   "the new element lists all three fields: IsClosed, false, 0");
    }
}

AOC_REGISTER_TEST(test_the_animation_values_are_written_and_read_back_with_the_generated_schema);

// ---- F3: the Hoarder -----------------------------------------------------------------------------------------------------------------------------------------------------------------------------
void test_a_hoarder_is_a_closed_chest_until_its_fight_opens_it_and_closes_again_on_a_broken_leash(Fixture& f) {
    using namespace creature_forms;
    std::printf("a Hoarder of the real rows: closed and untargetable before anyone comes near, opened by its fight (IsClosed false, then targetable and named), no hit lands while it is closed, closed again after a broken leash and at a respawn\n");
    Scene s(f, 0, 6000);
    if (!s.ok()) return;
    const uint64_t id = s.spawn(camp_fighters::path_of(f, "Hoarder"), 0, 0, 20, false, 900);
    FORM_CHECK(id != 0, "a Hoarder of the real rows stands in the world");
    if (id == 0) return;
    world::WorldActor* actor = s.w.registry.find(id);
    // far from everyone it is a plain actor: no combatant, and the world has already put it in the form its tree starts it in
    double now = 0;
    for (int i = 0; i < 60; ++i) {
        now += kDt;
        s.tick(now);
    }
    FORM_CHECK(!s.world.is_combatant(id), "a Hoarder no player is near is no combatant yet");
    const combat::FormState far_form = form_of_actor(s, id);
    FORM_CHECKF(!far_form.targetable && !far_form.nameplate && far_form.anim.empty(), "it is closed for the clients before anyone is near: bNotTargetable %d, bHideNameplate %d, %zu animation value(s)", far_form.targetable ? 0 : 1, far_form.nameplate ? 0 : 1, far_form.anim.size());
    FORM_CHECK(!s.world.targetable(id), "and the world has it as no target");
    // a client that has it
    repl::ActorShadow shadow;
    repl::ExportAcks acks;
    bool failed = false;
    const auto open = repl::open_actor(actor->actor, shadow, acks, &failed);
    FORM_CHECK(open.has_value() && !failed, "the Hoarder opens for a client");
    // a player comes within its aggro radius (7 m of 9 m)
    s.player.rig_fighter().move_to({0, 700, 1098});
    std::optional<double> began, opened;
    combat::FormState at_begin;
    FormUpdate update_begin, update_open;
    double x_begin = 0, y_begin = 0, x_open = 0, y_open = 0;
    bool refused_while_opening = false, landed_when_open = false;
    for (int i = 0; i < 90 && !opened; ++i) {
        now += kDt;
        s.tick(now);
        actor = s.w.registry.find(id);
        const FormUpdate u = form_in_update(*actor, shadow);
        const combat::FormState st = form_of_actor(s, id);
        const auto* closed_value = st.find("IsClosed");
        if (!began && closed_value && !closed_value->flag) {
            began = now;
            at_begin = st;
            update_begin = u;
            x_begin = actor->x;
            y_begin = actor->y;
            refused_while_opening = !player_hit(s, id, now).applied;
        }
        if (began && st.targetable && st.nameplate) {
            opened = now;
            update_open = u;
            x_open = actor->x;
            y_open = actor->y;
        }
    }
    FORM_CHECK(began.has_value(), "its fight begins and its tree plays Transit To Open with IsClosed false");
    if (!began) return;
    FORM_CHECK(!at_begin.targetable && !at_begin.nameplate, "while the move plays it is still untargetable, with no nameplate: the tree sets those when the move is over");
    FORM_CHECKF(update_begin.anim_sent && update_begin.anim_count == 1 && !update_begin.anim.empty() && update_begin.anim[0].key == std::optional<std::string>("IsClosed") && update_begin.anim[0].flag == std::optional<bool>(false) && update_begin.anim[0].number == std::optional<float>(0.0f),
                "the update that carries the start of the opening lists one animation value with all three fields: IsClosed, false, 0 (%zu element(s), %zu bits in the CombatInfo block)", update_begin.anim_count, update_begin.bits);
    FORM_CHECK(!update_begin.not_targetable.has_value() && !update_begin.hide_nameplate.has_value(), "and says nothing of targeting or the nameplate yet");
    FORM_CHECK(refused_while_opening, "a hit on it while it opens lands nowhere");
    FORM_CHECK(opened.has_value(), "when the move is over it is targetable and shows its nameplate");
    if (!opened) return;
    FORM_CHECKF(*opened - *began > 0.85 && *opened - *began < 1.4, "that is the montage's 1.0 s after it began (%.2f s)", *opened - *began);
    FORM_CHECKF(std::hypot(x_open - x_begin, y_open - y_begin) < 5.0, "it stands for the montage: it moved %.1f cm", std::hypot(x_open - x_begin, y_open - y_begin));
    // the update that makes it targetable says both flags, in the same update
    FORM_CHECKF(update_open.not_targetable.has_value() && !*update_open.not_targetable && update_open.hide_nameplate.has_value() && !*update_open.hide_nameplate,
                "the update that opens it to the players says bNotTargetable false and bHideNameplate false together (%s, %s)", update_open.not_targetable ? (*update_open.not_targetable ? "true" : "false") : "absent",
                update_open.hide_nameplate ? (*update_open.hide_nameplate ? "true" : "false") : "absent");
    for (int i = 0; i < 30; ++i) {
        now += kDt;
        s.tick(now);
    }
    FORM_CHECK(s.world.targetable(id), "the world has it as a target now");
    landed_when_open = player_hit(s, id, now).applied;
    FORM_CHECK(landed_when_open, "a hit of a player lands on it now");
    // a broken leash: the player is gone
    s.player.rig_fighter().move_to({0, 9000, 1098});
    std::optional<double> closing, closed;
    combat::FormState at_close;
    std::string trail;
    const double leash_at = now;
    for (int i = 0; i < 600 && !closed; ++i) {
        now += kDt;
        s.tick(now);
        const combat::FormState st = form_of_actor(s, id);
        if (i % 15 == 0 && trail.size() < 600) {
            const world::WorldActor* at = s.w.registry.find(id);
            const auto ai = s.world.ai_state(id);
            char line[120];
            std::snprintf(line, sizeof line, " [%.1f s %s %.0f cm from home, IsClosed %s, targetable %d]", now - leash_at, ai ? npc::ai::state_name(*ai) : "none", at ? std::hypot(at->x - at->npc.home_x, at->y - at->npc.home_y) : -1.0,
                          st.find("IsClosed") ? (st.find("IsClosed")->flag ? "1" : "0") : "-", st.targetable ? 1 : 0);
            trail += line;
        }
        const auto* closed_value = st.find("IsClosed");
        if (!closing && closed_value && closed_value->flag) {
            closing = now;
            at_close = st;
        }
        if (closing && !st.targetable && !st.nameplate) closed = now;
    }
    FORM_CHECKF(closing.has_value(), "after the fight is lost it walks home and its tree plays Transit To Close with IsClosed true:%s", trail.c_str());
    if (closing) {
        FORM_CHECK(at_close.targetable && at_close.nameplate, "while the closing plays it is still targetable and named");
        FORM_CHECK(closed.has_value(), "when it is over it is untargetable again, with its nameplate hidden");
        if (closed) FORM_CHECKF(*closed - *closing > 1.7 && *closed - *closing < 2.5, "that is the montage's 2.0 s after it began (%.2f s)", *closed - *closing);
    }
    FORM_CHECK(!s.world.targetable(id), "the world has it as no target");
    FORM_CHECK(!player_hit(s, id, now).applied, "and a hit of a player lands nowhere");
    // a new fight opens it again
    s.player.rig_fighter().move_to({0, 700, 1098});
    std::optional<double> again, again_open;
    for (int i = 0; i < 120 && !again_open; ++i) {
        now += kDt;
        s.tick(now);
        const combat::FormState st = form_of_actor(s, id);
        const auto* closed_value = st.find("IsClosed");
        if (!again && closed_value && !closed_value->flag) again = now;
        if (again && st.targetable && st.nameplate) again_open = now;
    }
    FORM_CHECK(again.has_value() && again_open.has_value(), "a player who comes back opens it again");
    // a respawn: the creature is made anew and is closed whatever it was
    s.world.forget(id);
    FORM_CHECK(s.world.fighter_of(id) != nullptr, "the respawned creature is a combatant again");
    const combat::FormState reborn = form_of_actor(s, id);
    FORM_CHECK(!reborn.targetable && !reborn.nameplate && !s.world.targetable(id), "and it is a closed chest again: untargetable, no nameplate");
}

AOC_REGISTER_TEST(test_a_hoarder_is_a_closed_chest_until_its_fight_opens_it_and_closes_again_on_a_broken_leash);

// ---- F4: a closed Hoarder is no target ------------------------------------------------------------------------------------------------------------------------------------------------------
// The server enforces it, not only the client: a cast of a player at it, his auto-attack, an area that reaches it and a hit that comes some other way are refused while it is closed, and the client is told
// as for any target a cast cannot have (the ability ends with a refusal); the same casts at a Wolf are taken, and at the Hoarder once it is open.
namespace creature_forms {

struct CastBed {
    Rig                                                rig;
    combat_rig::World                                  w;
    combat::NpcStatBook                                book;
    combat::NpcAbilityData                             tables;
    bool                                               loaded = false;
    combat::CombatWorld                                world;
    combat_rig::FakePlayer                             player;
    combat::WorldHitPort                               port;
    Fixture&                                           f;
    std::map<std::string, std::unique_ptr<BanditOpen>> opens;
    int32_t                                            next_id = 100;

    explicit CastBed(Fixture& fx)
        : rig(8, 25, {}, true, 7), book(*fx.ctx->bundle, *fx.ctx->gear),
          world(w.registry, w.npcs.get(), &navfix::shared_nav(), *fx.data, *fx.catalog, book, fx.motion, camp_fighters::Scene::config(0)), player(rig, 77, {0, 0, 1098}), port(world, w.registry, player.fighter()), f(fx) {
        loaded = load_creature_tables(tables);
        world.set_ability_data(&tables);
        world.add_player(&player);
        if (rig.ok()) rig.pipe->set_combat(&port);
    }
    bool ok() const { return loaded && rig.ok() && w.problem.empty(); }
    uint64_t spawn(const std::string& path, double x, double y, int level, double aggro) {
        const auto bp = f.motion.find(path);
        if (!bp || !loaded) return 0;
        std::unique_ptr<BanditOpen>& slot = opens[path];
        if (!slot) {
            slot = std::make_unique<BanditOpen>();
            if (!make_bandit_open(f, tables, path, *slot)) slot->open = nullptr;
        }
        return w.spawn(path, x, y, level, aggro, bp->half_height, slot->open, &*bp);
    }
    void tick(double now) {
        const combat::Vec3 at = player.fighter().position();
        w.npcs->note_player(77, at.x, at.y, now);
        w.npcs->tick(now);
        world.tick(now);
    }
    /// Triggers `ability` at `target`; what the player's session was told (a refusal ends the cast with a note).
    Refusal cast(const char* ability, uint64_t target, double t, bool* told = nullptr) {
        rig.know({ability});
        const abilities::AbilityDef* def = f.catalog->ability_named(ability);
        if (!def) return Refusal::NotKnown;
        TriggerInfo info;
        info.target_count = 1;
        info.target_actors = {target};
        const int32_t id = next_id++;
        const Refusal r = rig.pipe->trigger(def->row.guid, id, t, info);
        rig.run_to(t + 0.05);
        if (told) {
            *told = false;
            for (const Seen& s : rig.log) *told = *told || (s.refusal && s.end.has_value() && *s.end == id);
        }
        return r;
    }
};

}  // namespace creature_forms

void test_a_closed_hoarder_is_refused_every_cast_auto_attack_and_hit_of_a_player_and_the_client_is_told(Fixture& f) {
    using namespace creature_forms;
    std::printf("a closed Hoarder cannot be targeted: the casts and the auto-attack of a player at it are refused with the client told, no area and no hit reaches it, and all of it is taken once it is open\n");
    CastBed bed(f);
    if (!bed.ok()) return;
    const uint64_t hoarder = bed.spawn(camp_fighters::path_of(f, "Hoarder"), 600, 0, 20, 100);   // (a small aggro radius: it does not come for him)
    const uint64_t wolf = bed.spawn(wolf_archetype(f), 0, 600, 20, 100);
    FORM_CHECK(hoarder != 0 && wolf != 0, "a Hoarder and a Wolf of the real rows stand 6 m from the player");
    if (!hoarder || !wolf) return;
    double now = 1.0;
    for (int i = 0; i < 20; ++i) {
        now += kDt;
        bed.tick(now);
    }
    FORM_CHECK(!bed.world.targetable(hoarder) && bed.world.targetable(wolf), "the world has the Hoarder as no target and the Wolf as one");
    combat::TargetInfo seen = bed.world.inspect(hoarder, bed.player.fighter());
    FORM_CHECK(seen.exists && seen.alive && seen.relation == combat::Relation::Hostile && !seen.targetable && !combat::harmable(seen), "what a cast is told of it: there, alive, an enemy, and no target");
    bool told = false;
    now += 0.5;
    const Refusal cast = bed.cast("Mage_LightningStrike", hoarder, now, &told);
    FORM_CHECKF(cast == Refusal::BadTarget && told, "Lightning Strike at the closed Hoarder is refused as a bad target and the ability ends with a refusal for the client (%d, told %d)", static_cast<int>(cast), told ? 1 : 0);
    told = false;
    now += 0.5;
    const Refusal wand = bed.cast("WeaponCombo_Ranged_Wand", hoarder, now, &told);
    FORM_CHECKF(wand == Refusal::BadTarget && told, "the auto-attack with the wand is refused the same way (%d, told %d)", static_cast<int>(wand), told ? 1 : 0);
    now += 0.5;
    const Refusal at_wolf = bed.cast("Mage_LightningStrike", wolf, now);
    FORM_CHECKF(at_wolf == Refusal::None, "the same cast at the Wolf is taken (%d)", static_cast<int>(at_wolf));
    // areas and hits that come some other way
    const auto around = bed.world.enemies_around(bed.player.fighter(), {300, 300, 1098}, 1500, 10);
    const auto cone = bed.world.enemies_in_cone(bed.player.fighter(), 360, 2000, 0, 10);
    const auto touching = bed.world.enemies_touching(bed.player.fighter(), {300, 300, 1098}, 1500, 10);
    const auto in = [&](const std::vector<combat::GatheredTarget>& list, uint64_t id) { return std::any_of(list.begin(), list.end(), [&](const combat::GatheredTarget& g) { return g.actor == id; }); };
    FORM_CHECKF(!in(around, hoarder) && !in(cone, hoarder) && !in(touching, hoarder) && (in(around, wolf) || in(cone, wolf) || in(touching, wolf)), "the areas a player's ability gathers its enemies from leave the closed Hoarder out and keep the Wolf (%zu, %zu and %zu found)", around.size(), cone.size(), touching.size());
    combat::Resolved r;
    r.mods.push_back({1, content::kGuidHealth, -50.0});
    r.threat = 50.0;
    const combat::Delivery refused = bed.world.apply_hit_to_npc(hoarder, 77, r, now);
    FORM_CHECK(!refused.applied && bed.world.health_of(hoarder) == bed.world.max_health_of(hoarder), "a resolved hit of the player's lands nowhere on it: no Health is lost");
    // open: a player comes near, the fight begins, and everything is taken
    bed.player.rig_fighter().move_to({450, 0, 1098});
    const uint64_t near_hoarder = bed.spawn(camp_fighters::path_of(f, "Hoarder"), 900, 0, 20, 900);
    FORM_CHECK(near_hoarder != 0, "a second Hoarder stands 4.5 m from the player's new place, with its full aggro");
    bool opened = false;
    for (int i = 0; i < 120 && !opened; ++i) {
        now += kDt;
        bed.tick(now);
        opened = bed.world.targetable(near_hoarder);
    }
    FORM_CHECK(opened, "its fight opens it");
    if (!opened) return;
    bool told_open = true;
    now += 0.5;
    const Refusal open_cast = bed.cast("Mage_LightningStrike", near_hoarder, now, &told_open);
    FORM_CHECKF(open_cast == Refusal::None, "the cast at the open Hoarder is taken (%d)", static_cast<int>(open_cast));
    const combat::Delivery landed = bed.world.apply_hit_to_npc(near_hoarder, 77, r, now);
    FORM_CHECK(landed.applied && bed.world.health_of(near_hoarder) < bed.world.max_health_of(near_hoarder), "and a hit of the player's lands on it and takes Health");
}

AOC_REGISTER_TEST(test_a_closed_hoarder_is_refused_every_cast_auto_attack_and_hit_of_a_player_and_the_client_is_told);

// ---- F5: the Animated Armor Blaster ---------------------------------------------------------------------------------------------------------------------------------------------------------
// ArcaneBlast puts the blast mode on the creature (the effect is shown to the clients, BlastMode is set true); on a broken leash its tree plays Go To Normal Mode before the walk home: BlastMode false with the
// move, and at its hit the blast mode comes off and the ambient effect goes on.  The fight never plays it.
void test_the_animated_armor_goes_into_blast_mode_with_its_volley_and_back_to_normal_mode_on_a_broken_leash(Fixture& f) {
    using namespace creature_forms;
    std::printf("an Animated Armor Blaster of the real rows: its volley puts the blast mode on it, shown to the clients; on a broken leash it plays Normal Mode, and the blast mode comes off and the ambient effect goes on at the move's hit\n");
    Scene s(f, 0, 1000);
    if (!s.ok()) return;
    const uint64_t id = s.spawn(camp_fighters::path_of(f, "AnimatedArmor_Blaster"), 0, 0, 20, false, 1800);
    FORM_CHECK(id != 0, "an Animated Armor Blaster stands in the world");
    if (id == 0) return;
    const auto has_effect = [&](int64_t effect) {
        const world::WorldActor* a = s.w.registry.find(id);
        if (!a) return false;
        for (const combat::EffectItemWrite& it : combat::read_effect_items(*a)) {
            if (it.item.effect_guid == effect) return true;
        }
        return false;
    };
    repl::ActorShadow shadow;
    repl::ExportAcks acks;
    bool failed = false;
    if (world::WorldActor* a = s.w.registry.find(id)) repl::open_actor(a->actor, shadow, acks, &failed);
    double now = 0;
    std::optional<double> blast_on;
    combat::FormState at_blast;
    FormUpdate update_blast;
    size_t normal_in_fight = 0;
    for (int i = 0; i < 15 * 30 && !blast_on; ++i) {
        now += kDt;
        s.world.add_threat(id, 77, 100.0, now);
        s.tick(now);
        const FormUpdate u = form_in_update(*s.w.registry.find(id), shadow);
        const combat::FormState st = form_of_actor(s, id);
        if (const auto* v = st.find("BlastMode"); v && !v->flag) ++normal_in_fight;
        if (!blast_on && has_effect(kBlastMode)) {
            blast_on = now;
            at_blast = st;
            update_blast = u;
        }
    }
    FORM_CHECK(blast_on.has_value(), "its volley puts the blast mode on it: the effect is in its CurrentEffects");
    if (!blast_on) return;
    FORM_CHECKF(*blast_on >= 12.0, "that is after the 12 s into the fight that the tree asks for (%.1f s)", *blast_on);
    const auto* mode = at_blast.find("BlastMode");
    FORM_CHECK(mode && mode->flag, "and BlastMode is true in its animation values");
    FORM_CHECKF(normal_in_fight == 0, "the fight never plays Normal Mode: BlastMode is never set false before the leash (%zu samples)", normal_in_fight);
    // the fight goes on; the player is gone: a broken leash
    s.player.rig_fighter().move_to({0, 9000, 1098});
    std::optional<double> normal_start, blast_off, ambient_on;
    FormUpdate update_normal;
    double home_x = 0, home_y = 0, start_x = 0, start_y = 0;
    for (int i = 0; i < 15 * 40 && !(blast_off && ambient_on); ++i) {
        now += kDt;
        s.tick(now);
        const world::WorldActor* a = s.w.registry.find(id);
        const FormUpdate u = form_in_update(*s.w.registry.find(id), shadow);
        const combat::FormState st = form_of_actor(s, id);
        const auto* v = st.find("BlastMode");
        if (!normal_start && v && !v->flag) {
            normal_start = now;
            update_normal = u;
            start_x = a->x;
            start_y = a->y;
            home_x = a->npc.home_x;
            home_y = a->npc.home_y;
        }
        if (normal_start && !blast_off && !has_effect(kBlastMode)) blast_off = now;
        if (normal_start && !ambient_on && has_effect(kAmbient)) ambient_on = now;
    }
    FORM_CHECK(normal_start.has_value(), "the broken leash makes its tree play Normal Mode: BlastMode is set false");
    if (!normal_start) return;
    FORM_CHECKF(update_normal.anim_sent && update_normal.anim_count == 1 && !update_normal.anim.empty() && update_normal.anim[0].flag == std::optional<bool>(false) && !update_normal.anim[0].key.has_value(),
                "the update that says so lists the one element's BoolValue, false, and nothing else of it: the creature's client has its key (%zu element(s))", update_normal.anim_count);
    FORM_CHECK(blast_off.has_value() && ambient_on.has_value(), "the blast mode is off its CurrentEffects and the ambient effect is on");
    if (blast_off && ambient_on) FORM_CHECKF(*ambient_on - *normal_start > 0.45 && *ambient_on - *normal_start < 0.9, "the ambient effect goes on at the move's hit, 0.61 s into its montage (%.2f s)", *ambient_on - *normal_start);
    // it walks home when the move is over
    double walked = 0;
    for (int i = 0; i < 15 * 6; ++i) {
        now += kDt;
        s.tick(now);
    }
    if (const world::WorldActor* a = s.w.registry.find(id)) walked = std::hypot(a->x - start_x, a->y - start_y);
    const double to_home = std::hypot(start_x - home_x, start_y - home_y);
    FORM_CHECKF(to_home < 30.0 || walked > 100.0, "the move does not leave it standing: it is home, or it has walked %.0f cm of the way (%.0f cm from home when it began)", walked, to_home);
    FORM_CHECK(!has_effect(kBlastMode) && has_effect(kAmbient), "it is in normal mode: no blast mode, the ambient effect on");
}

AOC_REGISTER_TEST(test_the_animated_armor_goes_into_blast_mode_with_its_volley_and_back_to_normal_mode_on_a_broken_leash);
