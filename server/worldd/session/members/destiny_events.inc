// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/destiny_events.inc: what the character does that the Destiny tasks count (the code is in quest/session_destiny_events.cpp)
//  Included at the end of PlayerSession (session/player_session.h); it sets its own public: and private:.
//
//  Every call comes after the action it reports has succeeded (a refused craft, purchase, summon or purchase of skills reports nothing) and runs on the tick thread; none waits for a
//  service.  The kinds:
//
//    items made or bought     Collect objectives of the kinds Craft, Process and Purchase, by item and, where the objective names rarities, by rarity
//    a harvest                Gather objectives: the profession, the item and the rarity of each stack
//    skill ranks bought       SkillTreeChange objectives: the leveling type of the tree
//    a player event           EventNotification objectives (a mount summoned, an item taken from a corpse, a recipe item used, a new node entered)
//    an NPC opened            Interact objectives that name the NPC's interactable definition (the Storage Clerk)
//    a group joined           the player variable HasJoinedGroup (a Custom objective reads it)
//    a citizenship taken      the player variable HasBecomeCitizen (a Custom objective reads it); a citizen sets it at the login too
//    a buy order delivery     the player variable ContributeToBuyOrder, one for each delivery the requisition agent accepted
// ============================================================================
public:
    /// Tests: the node the character was last in (-1: none), as the node look has it; false before the look at the login.
    bool          node_look_started() const { return node_seen_; }
    int           node_last_in() const { return node_last_; }

private:
    /// One stack of items: the item, how many and its quality (the rarity is worked out from it).
    struct QuestStack {
        int64_t item = 0;
        int64_t quantity = 0;
        int     quality = 1;
    };
    /// The character made, processed or bought the items `stacks` (`how`: Craft, Process or Purchase): the Collect objectives of that kind count them.
    void quest_made(Connection& conn, const char* how, const std::vector<QuestStack>& stacks, Clock::time_point now);
    /// The character harvested the items `stacks` working `profession`: the Gather objectives count them.
    void quest_gathered(Connection& conn, int64_t profession, const std::vector<QuestStack>& stacks, Clock::time_point now);
    /// The character bought skill ranks: for each leveling type, how many ranks of its trees (a refund is not one).
    void quest_skill_ranks(Connection& conn, const std::vector<std::pair<int64_t, int64_t>>& by_type, Clock::time_point now);
    /// A player event of the kind `kind` (the game's own names: PlayerFirstMountSummon, LootItem, ConsumableRecipe, EnteringNewNode) happened `times` times.
    void quest_notified(Connection& conn, const char* kind, int64_t times, Clock::time_point now);
    /// The character opened the conversation of the NPC `npc`: an Interact objective that names the NPC's interactable definition counts it.
    void quest_npc_opened(Connection& conn, const world::WorldActor& npc, Clock::time_point now);
    /// Twice a second: the node the character stands in; a node other than the one it was last in is a player event (EnteringNewNode), the one it logged in at is only the starting value.
    void quest_node_tick(Connection& conn, Clock::time_point now);
    /// The character is a member of a group (it accepted an invitation, or the one it invited accepted): the player variable HasJoinedGroup is set, and the quests look at their rules at once.
    void quest_group_joined();
    /// The character is a citizen of a node (it took a citizenship, or the account is one at the login): the player variable HasBecomeCitizen is set to 1 and the quests look at their rules at once.
    /// Leaving a node, or losing the citizenship, never clears it: the task asks for "become a citizen", not "be one".
    void quest_citizen();
    /// The requisition agent accepted a delivery to a buy order (the store took it): the player variable ContributeToBuyOrder rises by one, whatever the delivery's units.
    void quest_buy_order_delivered();
    /// The rarity (Common 0 ... Artifact 6) of `quality` of the item `item`, as the client shows it.
    int quest_rarity(int64_t item, int quality) const;

    static constexpr std::chrono::milliseconds kNodeLook{500};

    bool              quest_recheck_ = false;   // the quests look at their rules at the next tick, not at the next second (a certification changed, a group was joined)
    Clock::time_point node_checked_{};
    bool              node_seen_ = false;
    int               node_last_ = -1;
