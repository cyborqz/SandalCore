// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/group_news.h  (social: the group's info lines)
//
//  What a change of a group tells its members, collected before the change and sent after it.  A group, its members and a session can all end inside the very event
//  that tells them (a leave that empties the group erases it, a logout is a session that is finishing), so the names, the kind of the group and the receivers are
//  taken first, as plain values, and the lines go out once the group is as it will be.  The lines are the game's (world/group_info.h); the session turns each into a
//  callout on its player's screen (session/player_group_lines.cpp).
// ============================================================================
#pragma once

#include "world/group_info.h"

#include <string>
#include <utility>
#include <vector>

namespace aoc::worldd {

class PlayerSession;

class GroupNews {
public:
    /// One line for one player: the session it is for (alive for the whole event), which line, and the name that goes into it (empty for a line with none).
    struct Item {
        PlayerSession*  to = nullptr;
        group_info::Line line = group_info::Line::CreateParty;
        std::string     name;
    };

    /// Adds `line` for `to`; the lines of one player are read in the order they were added.
    void add(PlayerSession* to, group_info::Line line, std::string name = std::string()) { items_.push_back({to, line, std::move(name)}); }
    /// Adds `line` for each of `to`.
    void add_all(const std::vector<PlayerSession*>& to, group_info::Line line, const std::string& name = std::string()) {
        for (PlayerSession* s : to) {
            if (s) add(s, line, name);
        }
    }

    const std::vector<Item>& items() const { return items_; }
    bool empty() const { return items_.empty(); }

private:
    std::vector<Item> items_;
};

}  // namespace aoc::worldd
