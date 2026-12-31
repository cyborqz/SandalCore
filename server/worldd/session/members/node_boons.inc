// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Node boons: contributed by MrJambix in #19.
// ============================================================================
//  session/members/node_boons.inc: the members of PlayerSession for the nodes' boons (session/player_node_boons.cpp)
//  (included at the end of the class by session/members_registered.inc)
// ============================================================================
private:
    /// What the nodes' running modifications give the character of one effect: the stacks (one for each modification that gives it, at most 10), when it ends and the node it comes from.
    struct WantedBoon {
        int     stacks = 0;
        bool    endless = false;   // a building's modification gives it too: it has no end
        int64_t end_ms = 0;        // Unix ms: the latest end of the commissions' modifications that give it (unused when endless)
        int64_t node = 0;          // the CurrentEffects item's SourceNode: the node he stands in when it gives the effect, else the other
    };
    /// What the session put on the character of one effect.
    struct BoonOn {
        int     stacks = 0;
        int64_t end_ms = 0;        // Unix ms the boon ends (0: none)
        int64_t node = 0;
        double  end_sec = 0;       // the ability pipeline's clock at its end (infinity: none): the pipeline takes it off by this clock
    };
    std::map<int64_t, int>     node_boons_;            // effect record -> the stacks the session put on the character for the nodes' running modifications
    std::map<int64_t, BoonOn>  node_boons_on_;         // ... and the rest of what it put on (node_boons_ is its stacks, for the accessor)
    std::map<int64_t, int64_t> node_boons_ran_out_;    // effect record -> the end of a boon the pipeline took off at its end: it is not put on again for a last second while the wall clock still says it runs
    std::set<int64_t>          node_boons_refused_;    // ... the effects the runtime does not have (asked once)
    Clock::time_point          next_node_boons_{};     // the next look (every kNodeBoonInterval, and at once when asked: node_boons_dirty_)
    bool                       node_boons_dirty_ = true;
    uint64_t                   node_boons_epoch_ = 0;  // the world's count of commissions that finished (MayoralWorld::finish_epoch) at the last look
    size_t                     node_boons_log_ = 0;
    /// The boons the nodes' running modifications (the buildings', and the finished commissions' at `now_ms`, Unix ms) put on the character where it stands now (effect record -> what it gets).
    std::map<int64_t, WantedBoon> wanted_node_boons(int64_t now_ms) const;
    /// Puts on, changes and takes off the boons (each tick; it looks every kNodeBoonInterval or when something changed).
    void run_node_boons(Connection& conn, Clock::time_point now);
public:
    const std::map<int64_t, int>& node_boons() const { return node_boons_; }
    /// (tests) the boons are looked at on the next tick.
    void refresh_node_boons_for_test() { node_boons_dirty_ = true; }
    /// (tests) the end of the boon of `effect` as the session put it on (Unix ms; 0: none, or not on).
    int64_t node_boon_end_ms(int64_t effect) const {
        const auto it = node_boons_on_.find(effect);
        return it == node_boons_on_.end() ? 0 : it->second.end_ms;
    }
