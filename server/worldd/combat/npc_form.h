// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/npc_form.h
//
//  What a creature's state tree says about the form it is in, and what the clients and the players' abilities see of it.  Three kinds of task set it (tools/npcabilities writes them in the creature
//  table's `forms` and `spawn_forms` columns): "set animation value" (a named value its animation reads: the Hoarder's IsClosed, the Animated Armor's BlastMode), "set targetable" and "toggle
//  nameplate".  A closed Hoarder is no target: the clients are told (CombatInfo.bNotTargetable, UNPCInfo.bHideNameplate, and the animation values in CombatInfo.AnimBPValues) and the world refuses
//  every player's cast, auto-attack and hit on it while it stays closed.  Header only.
// ============================================================================
#pragma once

#include <cstdint>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd::combat {

/// One setting of a form task: `anim.NAME` (a bool and a float the animation reads), `targetable` or `nameplate` (a bool).
struct FormSet {
    enum class Kind : uint8_t { Anim, Targetable, Nameplate };
    Kind        kind = Kind::Anim;
    std::string key;      // the animation value's name (Anim only)
    bool        flag = false;
    float       number = 0;
    bool operator==(const FormSet& o) const { return kind == o.kind && key == o.key && flag == o.flag && number == o.number; }
};

/// The settings a creature's ability sets when it begins (`start`) and when it is over (`end`).
struct FormSteps {
    std::vector<FormSet> start, end;
    bool empty() const { return start.empty() && end.empty(); }
};

/// What a creature is in the eyes of the clients and the players: whether it can be targeted and hit, whether its nameplate shows, and the animation values it has set (in the order they were first set).
struct FormState {
    bool targetable = true;
    bool nameplate = true;
    struct Value {
        std::string key;
        bool        flag = false;
        float       number = 0;
    };
    std::vector<Value> anim;

    /// Puts one setting in; true when it changed what the state holds.
    bool apply(const FormSet& s) {
        switch (s.kind) {
            case FormSet::Kind::Targetable: {
                const bool changed = targetable != s.flag;
                targetable = s.flag;
                return changed;
            }
            case FormSet::Kind::Nameplate: {
                const bool changed = nameplate != s.flag;
                nameplate = s.flag;
                return changed;
            }
            case FormSet::Kind::Anim: break;
        }
        for (Value& v : anim) {
            if (v.key != s.key) continue;
            const bool changed = v.flag != s.flag || v.number != s.number;
            v.flag = s.flag;
            v.number = s.number;
            return changed;
        }
        anim.push_back({s.key, s.flag, s.number});
        return true;
    }
    bool apply(const std::vector<FormSet>& sets) {
        bool changed = false;
        for (const FormSet& s : sets) changed = apply(s) || changed;
        return changed;
    }
    const Value* find(const std::string& key) const {
        for (const Value& v : anim) {
            if (v.key == key) return &v;
        }
        return nullptr;
    }
};

namespace form_detail {

inline std::vector<std::string> split(const std::string& text, char sep) {
    std::vector<std::string> out;
    size_t from = 0;
    while (true) {
        const size_t at = text.find(sep, from);
        out.push_back(text.substr(from, at == std::string::npos ? std::string::npos : at - from));
        if (at == std::string::npos) break;
        from = at + 1;
    }
    return out;
}

}  // namespace form_detail

/// Reads one `WHAT=VALUE` setting (`anim.NAME=1`, `anim.NAME=0/2.5`, `targetable=0`, `nameplate=1`); false for text that is none.
inline bool parse_form_set(const std::string& text, FormSet& out) {
    const size_t eq = text.find('=');
    if (eq == std::string::npos || eq == 0 || eq + 1 >= text.size()) return false;
    const std::string what = text.substr(0, eq);
    std::string value = text.substr(eq + 1);
    FormSet s;
    if (what == "targetable") s.kind = FormSet::Kind::Targetable;
    else if (what == "nameplate") s.kind = FormSet::Kind::Nameplate;
    else if (what.rfind("anim.", 0) == 0 && what.size() > 5) {
        s.kind = FormSet::Kind::Anim;
        s.key = what.substr(5);
    } else {
        return false;
    }
    const size_t slash = value.find('/');
    if (slash != std::string::npos) {
        if (s.kind != FormSet::Kind::Anim) return false;
        char* end = nullptr;
        const std::string tail = value.substr(slash + 1);
        s.number = std::strtof(tail.c_str(), &end);
        if (tail.empty() || end != tail.c_str() + tail.size()) return false;
        value.resize(slash);
    }
    if (value != "0" && value != "1") return false;
    s.flag = value == "1";
    out = std::move(s);
    return true;
}

/// Reads a `forms` cell (`start:WHAT=VALUE;end:WHAT=VALUE ...`); false for a cell that does not read.
inline bool parse_form_steps(const std::string& cell, FormSteps& out) {
    out = {};
    if (cell.empty()) return true;
    for (const std::string& entry : form_detail::split(cell, ';')) {
        if (entry.empty()) continue;
        const size_t colon = entry.find(':');
        if (colon == std::string::npos) return false;
        const std::string when = entry.substr(0, colon);
        FormSet s;
        if (!parse_form_set(entry.substr(colon + 1), s)) return false;
        if (when == "start") out.start.push_back(std::move(s));
        else if (when == "end") out.end.push_back(std::move(s));
        else return false;
    }
    return true;
}

/// Reads a `spawn_forms` cell (`WHAT=VALUE;WHAT=VALUE`); false for a cell that does not read.
inline bool parse_form_list(const std::string& cell, std::vector<FormSet>& out) {
    out.clear();
    if (cell.empty()) return true;
    for (const std::string& entry : form_detail::split(cell, ';')) {
        if (entry.empty()) continue;
        FormSet s;
        if (!parse_form_set(entry, s)) return false;
        out.push_back(std::move(s));
    }
    return true;
}

}  // namespace aoc::worldd::combat
