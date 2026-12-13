// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  crafting/building_words.h  (the Journeyman crafting in the artisan buildings; header only)
//
//  A recipe's BuildingModification predicate names a node modification record: a service building's own ("NodeModification_ZOI_Active_Smithy_Building"), one of its expansions'
//  ("NodeModification_ZOI_Active_Smithy_EXP_0A_Weaponsmithing", "..._EXP_2A_Weaponsmithing") or a relic's ("Relic_Epic_BefallenAnvil_Recipes_NodeMod").  When the node does not run it, the
//  refusal says what is missing in the words a player knows: "a finished Smithy", "the Smithy's Weaponsmithing expansion", "the Befallen Anvil relic".
//
//  The words come from the record's own name (content.db's node_modification, read with the recipes), not from a table of ours.  The one thing the names disagree about is how a building
//  is spelled ("StoneWorks" in two expansions' records, "Stoneworks" in the others and in the building's own): the building's record in the node buildings' table
//  (world/node_buildings_table.h, "Construction_Active_<Building>_Building") spells it for every modification of it.  An expansion's rank is the digit after "EXP_" (the data's: 0 builds the
//  first expansion of a branch, 2 the third); it is named when it is not the first, since a recipe of the third needs more than the first gives.
// ============================================================================
#pragma once

#include "world/node_buildings_table.h"

#include <cctype>
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::worldd::crafting {

namespace building_words_detail {

inline bool starts_with(const std::string& s, const std::string& prefix) { return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0; }
inline bool ends_with(const std::string& s, const std::string& suffix) { return s.size() >= suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0; }

inline std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

/// "TextileMill" -> "Textile Mill", "Leatherworking_Outlet" -> "Leatherworking Outlet": a space where the name changes from a small letter to a capital, and for each underscore.
inline std::string spaced(const std::string& name) {
    std::string out;
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        if (c == '_') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            continue;
        }
        if (i > 0 && std::isupper(static_cast<unsigned char>(c)) && std::islower(static_cast<unsigned char>(name[i - 1])) && !out.empty() && out.back() != ' ') out.push_back(' ');
        out.push_back(c);
    }
    return out;
}

/// A building as the node buildings' table spells it ("Stoneworks" for the "StoneWorks" two expansions' records write), in words.
inline std::string building_label(const std::string& written) {
    const std::string want = lower(written);
    for (size_t i = 0; i < world::node_buildings::kBuildings_count; ++i) {
        const std::string name = world::node_buildings::kBuildings[i].name;
        const std::string prefix = "Construction_Active_", suffix = "_Building";
        if (!starts_with(name, prefix) || !ends_with(name, suffix) || name.size() <= prefix.size() + suffix.size()) continue;
        const std::string inner = name.substr(prefix.size(), name.size() - prefix.size() - suffix.size());
        if (lower(inner) == want) return spaced(inner);
    }
    return spaced(written);
}

inline std::vector<std::string> parts_of(const std::string& name) {
    std::vector<std::string> out;
    size_t at = 0;
    while (at <= name.size()) {
        size_t end = name.find('_', at);
        if (end == std::string::npos) end = name.size();
        if (end > at) out.push_back(name.substr(at, end - at));
        at = end + 1;
    }
    return out;
}

}  // namespace building_words_detail

/// What a node has to run for a recipe, in a player's words, from the record name of the node modification the recipe names (empty: the file has no name for it) and its guid:
/// "a finished Smithy", "the Smithy's Weaponsmithing expansion", "the Smithy's Weaponsmithing expansion (rank 2)", "the Befallen Anvil relic".
inline std::string modification_need(const std::string& record_name, int64_t guid) {
    using namespace building_words_detail;
    if (record_name.empty()) return "a node modification the data does not name (record " + std::to_string(guid) + ")";
    const std::string active = "NodeModification_ZOI_Active_";
    if (starts_with(record_name, active)) {
        const std::string rest = record_name.substr(active.size());   // "Smithy_Building", "Smithy_EXP_0A_Weaponsmithing", "StoneWorks_EXP_2C_JewelersOutpost"
        const size_t exp = rest.find("_EXP_");
        if (exp == std::string::npos) {
            if (ends_with(rest, "_Building") && rest.size() > 9) return "a finished " + building_label(rest.substr(0, rest.size() - 9));
        } else if (exp > 0) {
            const std::string after = rest.substr(exp + 5);   // "0A_Weaponsmithing", "2C_JewelersOutpost"
            const size_t branch_at = after.find('_');
            if (!after.empty() && std::isdigit(static_cast<unsigned char>(after[0])) && branch_at != std::string::npos && branch_at + 1 < after.size()) {
                const int rank = after[0] - '0';
                const std::string building = building_label(rest.substr(0, exp));
                return "the " + building + (building.back() == 's' ? "' " : "'s ") + spaced(after.substr(branch_at + 1)) + " expansion" + (rank > 0 ? " (rank " + std::to_string(rank) + ")" : std::string());
            }
        }
    }
    if (starts_with(record_name, "Relic_")) {   // "Relic_Epic_BefallenAnvil_Recipes_NodeMod": the relic's own name sits between its rarity and the words that say what it gives
        std::vector<std::string> parts = parts_of(record_name.substr(6));
        if (!parts.empty()) {
            const std::string first = lower(parts.front());
            if (first == "common" || first == "uncommon" || first == "rare" || first == "epic" || first == "legendary") parts.erase(parts.begin());
        }
        while (!parts.empty() && (parts.back() == "NodeMod" || parts.back() == "Recipes")) parts.pop_back();
        std::string relic;
        for (const std::string& part : parts) relic += (relic.empty() ? "" : " ") + spaced(part);
        if (!relic.empty()) return "the " + relic + " relic";
    }
    const std::string prefix = "NodeModification_";
    return "the node modification " + spaced(starts_with(record_name, prefix) ? record_name.substr(prefix.size()) : record_name);
}

}  // namespace aoc::worldd::crafting
