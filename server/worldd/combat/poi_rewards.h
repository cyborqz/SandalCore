// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat/poi_rewards.h  
//
//  The reward tables of the points of interest, rolled by a kill.  The game's design data gives a few points of interest (the Carphin Tower, Citadel SteelBloom and the Befallen Forge in
//  the Riverlands, the Pit of Golgora pocket in the Jundark) a list of entries, each a reward table and an expression that says which creatures roll it.  A kill rolls an entry's table
//  when the creature dies inside the point's box and carries a tag the entry's expression asks for; the table's own level gate (its predicate) then applies at roll time, as it does for
//  every table (combat/rewards.cpp).
//
//    the box           the record's Extents {Min, Max}, in ABSOLUTE world centimetres (the origin is never added): a point is inside when Min <= p <= Max on x, y and z.  A kill in
//                      several boxes rolls the entries of each of them.
//    the expression    "" and "true" are always; otherwise one or more DoesNPCContainTag("<tag>") terms joined by ||, each optionally negated with a leading ! (a negated
//                      term holds for a creature that does not carry the tag), with any white space or line breaks between the parts.  Nothing else is read: another text
//                      rejects the entry at load (the log says which), and the entry rolls for nobody.  It is parsed once, at load.
//    the tags          the creature's: its spawn's (instance, set, asset and asset set, as the spawn filter unions them), its Blueprint's GameplayTags and its actor Tags.  A tag the
//                      expression asks for is held when the creature has it or a tag below it (stats::tag_matches: "character.humanoid" is held by "character.humanoid.raider").
//
//  Header only: a kill does a box test over the few points of interest that have tables and, inside one, a tag test; nothing is allocated for a kill outside every box.
// ============================================================================
#pragma once

#include "content/content_db.h"
#include "stats/stat_engine.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::combat {

/// One DoesNPCContainTag("<tag>") term of an inclusion expression; a leading ! negates it.
struct TagTerm {
    bool        negated = false;
    std::string tag;
};

/// What an entry's InclusionExpression asks of a creature.
struct PoiInclusion {
    bool                     always = false;   // "" or "true"
    std::vector<TagTerm>     terms;            // the DoesNPCContainTag terms joined by ||: held when any one holds (a negated term holds when its tag is not held)
    std::vector<std::string> tags;             // the tag names of `terms`, in order (kept for readers of the positive form)

    /// Whether a creature that carries `npc_tags` rolls the entry.
    bool holds(const std::vector<std::string>& npc_tags) const {
        if (always) return true;
        for (const TagTerm& term : terms) {
            bool carries = false;
            for (const std::string& have : npc_tags) {
                if (stats::tag_matches(have, term.tag)) {
                    carries = true;
                    break;
                }
            }
            if (carries != term.negated) return true;
        }
        return false;
    }
};

namespace poi_detail {

inline bool is_space(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

inline void skip_space(const std::string& s, size_t& at) {
    while (at < s.size() && is_space(s[at])) ++at;
}

inline bool take(const std::string& s, size_t& at, const char* word) {
    size_t n = 0;
    while (word[n]) ++n;
    if (s.compare(at, n, word) != 0) return false;
    at += n;
    return true;
}

}  // namespace poi_detail

/// Parses an InclusionExpression.  nullopt: the text is none of the three forms (the entry is rejected).
inline std::optional<PoiInclusion> parse_poi_inclusion(const std::string& text) {
    using namespace poi_detail;
    PoiInclusion out;
    if (text.empty()) {
        out.always = true;
        return out;
    }
    size_t at = 0;
    skip_space(text, at);
    if (at == text.size()) return std::nullopt;   // only white space
    size_t end = text.size();
    while (end > at && is_space(text[end - 1])) --end;
    if (end - at == 4 && text.compare(at, 4, "true") == 0) {
        out.always = true;
        return out;
    }
    const std::string body = text.substr(0, end);
    for (;;) {
        skip_space(body, at);
        bool negated = false;
        if (take(body, at, "!")) {
            negated = true;
            skip_space(body, at);
        }
        if (!take(body, at, "DoesNPCContainTag")) return std::nullopt;
        skip_space(body, at);
        if (!take(body, at, "(")) return std::nullopt;
        skip_space(body, at);
        if (!take(body, at, "\"")) return std::nullopt;
        const size_t from = at;
        while (at < body.size() && body[at] != '"') {
            if (static_cast<unsigned char>(body[at]) < 0x20) return std::nullopt;
            ++at;
        }
        if (at >= body.size() || at == from) return std::nullopt;   // no closing quote, or an empty tag
        out.tags.push_back(body.substr(from, at - from));
        out.terms.push_back({negated, body.substr(from, at - from)});
        ++at;   // the closing quote
        skip_space(body, at);
        if (!take(body, at, ")")) return std::nullopt;
        skip_space(body, at);
        if (at == body.size()) return out;
        if (!take(body, at, "||")) return std::nullopt;
    }
}

/// The reward tables of the points of interest, parsed and ready for the kills.
class PoiRewards {
public:
    struct Entry {
        int          ord = 0;
        PoiInclusion inclusion;
        int64_t      table = 0;
    };
    struct Poi {
        int64_t            guid = 0;
        std::string        name;
        double             lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
        std::vector<Entry> entries;
        bool contains(double x, double y, double z) const {
            return x >= lo[0] && x <= hi[0] && y >= lo[1] && y <= hi[1] && z >= lo[2] && z <= hi[2];   // (a NaN is in no box)
        }
    };
    /// The tables one point of interest added to a kill.
    struct Hit {
        const Poi*           poi = nullptr;
        std::vector<int64_t> tables;
    };
    struct LoadReport {
        size_t pois = 0;                      // points of interest kept (with a valid box and at least one parsed entry)
        size_t entries = 0;                   // entries parsed
        std::vector<std::string> rejected;    // one line for each entry that was rejected, for the log
        size_t boxless = 0;                   // points of interest whose Extents are not valid (left out)
    };

    /// Replaces what is held with `rows`.  An entry whose expression does not parse is left out and named in the report.
    LoadReport load(const std::vector<content::PoiRow>& rows) {
        LoadReport report;
        pois_.clear();
        for (const content::PoiRow& row : rows) {
            if (!row.has_extents) {
                ++report.boxless;
                continue;
            }
            Poi p;
            p.guid = row.guid;
            p.name = row.name;
            for (int i = 0; i < 3; ++i) {
                p.lo[i] = row.lo[i];
                p.hi[i] = row.hi[i];
            }
            for (const content::PoiRewardRow& r : row.rewards) {
                std::optional<PoiInclusion> inclusion = parse_poi_inclusion(r.inclusion);
                if (!inclusion) {
                    report.rejected.push_back(row.name + " entry " + std::to_string(r.ord) + " (reward table " + std::to_string(r.reward_table) + "): the expression \"" + r.inclusion +
                                              "\" is not empty, true or DoesNPCContainTag(\"<tag>\") terms joined by || (a leading ! negates a term)");
                    continue;
                }
                p.entries.push_back({r.ord, std::move(*inclusion), r.reward_table});
                ++report.entries;
            }
            if (p.entries.empty()) continue;
            pois_.push_back(std::move(p));
            ++report.pois;
        }
        return report;
    }

    bool empty() const { return pois_.empty(); }
    const std::vector<Poi>& pois() const { return pois_; }

    /// Every reward table the entries name (the reward book must hold them).
    std::set<int64_t> tables() const {
        std::set<int64_t> out;
        for (const Poi& p : pois_) {
            for (const Entry& e : p.entries) out.insert(e.table);
        }
        return out;
    }

    /// Whether any point of interest's box holds the point (a kill outside every box costs this and nothing else).
    bool inside_any(double x, double y, double z) const {
        for (const Poi& p : pois_) {
            if (p.contains(x, y, z)) return true;
        }
        return false;
    }

    /// For each point of interest whose box holds (x, y, z), appends the table of each of its entries that a creature carrying `npc_tags` rolls to `roots` and says which in `hits`
    /// (when it is not null).  The number of tables added.
    size_t add_tables(double x, double y, double z, const std::vector<std::string>& npc_tags, std::vector<int64_t>& roots, std::vector<Hit>* hits = nullptr) const {
        size_t added = 0;
        for (const Poi& p : pois_) {
            if (!p.contains(x, y, z)) continue;
            Hit hit;
            for (const Entry& e : p.entries) {
                if (!e.inclusion.holds(npc_tags)) continue;
                roots.push_back(e.table);
                ++added;
                if (hits) hit.tables.push_back(e.table);
            }
            if (hits && !hit.tables.empty()) {
                hit.poi = &p;
                hits->push_back(std::move(hit));
            }
        }
        return added;
    }

private:
    std::vector<Poi> pois_;
};

}  // namespace aoc::worldd::combat
