// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  quest/commission_boards.h  (the quests lane, milestone "commission boards")
//
//  The boards of the commission board actors a town stands, and the 8 commissions each one shows.  Pure logic over content.db's commission tables (contentc's commission_board,
//  commission and commission_board_instance) and the quest book: no network, no clock of its own (the caller says what time it is, in the world's seconds), nothing blocks.
//
//    the pool     a board record lists the commissions that are not disabled, whose tags (each with its parents) its tag query holds for, and whose twin quest is a quest of the data that is
//                 not disabled.  (The data disables the twin of every StartingArea record, so those boards draw nothing: the quest engine refuses a disabled quest.)
//    the draw     a board draws its cards uniformly at random, without repetition, from its pool: the board record's CommissionsPerBoard of them, or the whole pool when it is smaller.  The data
//                 gives no weights.  Each card gets a new random non-zero guid: the guid the client's accept names.  The quest it starts has an instance guid of its own, and carries the card's guid as its QuestPreviewGuid.
//    the refresh  a board draws when it is made, and again every RefreshTimeMinutes: all its cards change together, and `drawn_at` (TimeOfLastRefresh) is the time of the draw.  Nothing is kept:
//                 a worldd restart draws again.
//    the boards   one board for each board actor of the world, with its actor's own guid (the four words of its BoardGuid, which the actor's open sends: the client registers the board under it, and
//                 the window's list names it).  Every player at a board sees the same cards.
//
//  A player's own part is `bCompletedAlready`, which the session sets from the player's quest log.
// ============================================================================
#pragma once

#include "content/content_db.h"
#include "quest/quest_book.h"
#include "quest/quest_log.h"
#include "vendor/sell_rules.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace aoc::worldd::quest {

/// One card of a draw: a commission and its twin quest.
struct BoardCard {
    Guid128 instance;          // the card's own guid
    int64_t commission = 0;    // the commission record
    int64_t quest = 0;         // its twin quest
};

/// One draw of a board.
struct BoardDraw {
    uint64_t               number = 0;     // 1 for the first draw of the board
    double                 drawn_at = 0;   // the world's seconds at the draw
    std::vector<BoardCard> cards;
};

/// One board: a board actor of the world.
struct Board {
    uint64_t    actor = 0;          // the registry's id of the board actor
    int64_t     instance = 0;       // the population instance it is
    int64_t     record = 0;         // the board record it shows the commissions of
    std::string name;               // the record's name
    Guid128     guid;               // the board actor's BoardGuid: the words its open sends (spawns::prop_guid_of), the same on every start
    int64_t     node = 0;           // the city node whose area holds it (0: none)
    double      x = 0, y = 0, z = 0;
    int         per_board = 0;
    double      refresh_seconds = 0;
    BoardDraw   draw;
};

class CommissionBoards {
public:
    /// `seed` 0: the draws are random; a test gives one.
    CommissionBoards(content::CommissionData data, const QuestBook& quests, uint64_t seed = 0) : data_(std::move(data)), quests_(&quests), rng_(seed ? seed : std::random_device{}()) {
        for (const auto& [record, board] : data_.boards) {
            std::vector<int64_t>& pool = pools_[record];
            if (!board.filter.present) continue;
            for (const content::CommissionRow& c : data_.commissions) {
                if (c.disabled || c.quest == 0) continue;
                const content::QuestRow* q = quests_->quest(c.quest);
                if (!q || q->disabled) continue;
                if (vendor::tag_query_matches(board.filter, with_parents(c.tags))) pool.push_back(c.guid);
            }
        }
        for (const content::CommissionRow& c : data_.commissions) twin_[c.guid] = c.quest;
    }

    const content::CommissionData& data() const { return data_; }

    /// The commissions a board record draws from, in the order of their guids; empty for a record that is none.
    const std::vector<int64_t>& pool(int64_t record) const {
        static const std::vector<int64_t> none;
        const auto it = pools_.find(record);
        return it == pools_.end() ? none : it->second;
    }

    /// Whether a population instance stands for a board record.
    bool is_board_instance(int64_t instance) const { return data_.board_of_instance.count(instance) != 0; }

    /// Makes the board of a board actor and draws its first list.  `guid` is the actor's BoardGuid, the words its open sends: the board has no guid of its own.  nullptr (nothing made) for a zero guid, an
    /// instance that names no board record, an actor that has a board already or a record the data does not hold.
    const Board* add(uint64_t actor, int64_t instance, const Guid128& guid, int64_t node, double x, double y, double z, double now) {
        const auto rec = data_.board_of_instance.find(instance);
        if (guid.zero() || rec == data_.board_of_instance.end() || boards_.count(actor) != 0) return nullptr;
        const auto def = data_.boards.find(rec->second);
        if (def == data_.boards.end()) return nullptr;
        Board b;
        b.actor = actor;
        b.instance = instance;
        b.record = rec->second;
        b.name = def->second.name;
        b.guid = guid;
        b.node = node;
        b.x = x;
        b.y = y;
        b.z = z;
        b.per_board = def->second.per_board;
        b.refresh_seconds = static_cast<double>(def->second.refresh_minutes) * 60.0;
        draw(b, now);
        return &boards_.emplace(actor, std::move(b)).first->second;
    }

    bool remove(uint64_t actor) { return boards_.erase(actor) != 0; }
    const Board* find(uint64_t actor) const {
        const auto it = boards_.find(actor);
        return it == boards_.end() ? nullptr : &it->second;
    }
    size_t size() const { return boards_.size(); }
    const std::map<uint64_t, Board>& boards() const { return boards_; }

    /// Draws again every board whose draw is a refresh old (or older); true for each such board in `changed` (when given).  Returns how many drew.
    size_t tick(double now, std::vector<uint64_t>* changed = nullptr) {
        size_t n = 0;
        for (auto& [actor, b] : boards_) {
            if (b.refresh_seconds <= 0 || now - b.draw.drawn_at < b.refresh_seconds) continue;
            draw(b, now);
            if (changed) changed->push_back(actor);
            ++n;
        }
        return n;
    }

    /// The card of a board's CURRENT draw that has this guid; nullptr for a guid of an earlier draw or of no card.
    const BoardCard* card(const Board& b, const Guid128& guid) const {
        for (const BoardCard& c : b.draw.cards) {
            if (c.instance == guid) return &c;
        }
        return nullptr;
    }

    /// The board whose current draw holds the card with this guid (a card's guid is random and 128 bits: no two boards share one), and the card.
    struct Found {
        const Board*     board = nullptr;
        const BoardCard* card = nullptr;
    };
    Found find_card(const Guid128& guid) const {
        for (const auto& [actor, b] : boards_) {
            if (const BoardCard* c = card(b, guid)) return {&b, c};
        }
        return {};
    }

    /// The twin quest of a commission record (0: none).
    int64_t twin_of(int64_t commission) const {
        const auto it = twin_.find(commission);
        return it == twin_.end() ? 0 : it->second;
    }

private:
    /// The tags with every parent, lower case (a tag matches itself and every tag below it).
    static std::set<std::string> with_parents(const std::vector<std::string>& tags) {
        std::set<std::string> out;
        for (std::string t : tags) {
            for (;;) {
                out.insert(t);
                const size_t dot = t.rfind('.');
                if (dot == std::string::npos) break;
                t.resize(dot);
            }
        }
        return out;
    }

    Guid128 fresh_guid() {
        Guid128 g;
        do {
            g.a = static_cast<uint32_t>(rng_());
            g.b = static_cast<uint32_t>(rng_());
            g.c = static_cast<uint32_t>(rng_());
            g.d = static_cast<uint32_t>(rng_());
        } while (g.zero());
        return g;
    }

    void draw(Board& b, double now) {
        const std::vector<int64_t>& source = pool(b.record);
        std::vector<int64_t> left = source;
        const size_t want = std::min<size_t>(left.size(), b.per_board > 0 ? static_cast<size_t>(b.per_board) : 0);
        b.draw.cards.clear();
        for (size_t i = 0; i < want; ++i) {   // a partial Fisher-Yates: the next card is one of the ones not drawn yet, each as likely as another
            const size_t pick = i + static_cast<size_t>(rng_() % (left.size() - i));
            std::swap(left[i], left[pick]);
            BoardCard c;
            c.instance = fresh_guid();
            c.commission = left[i];
            c.quest = twin_of(left[i]);
            b.draw.cards.push_back(c);
        }
        ++b.draw.number;
        b.draw.drawn_at = now;
    }

    content::CommissionData          data_;
    const QuestBook*                 quests_;
    std::map<int64_t, std::vector<int64_t>> pools_;   // board record -> its pool
    std::map<int64_t, int64_t>       twin_;           // commission -> twin quest
    std::map<uint64_t, Board>        boards_;         // by actor
    std::mt19937_64                  rng_;
};

}  // namespace aoc::worldd::quest
