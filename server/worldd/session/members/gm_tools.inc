// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/gm_tools.inc: the game master's tools that keep a tester alive in group content (session/player_gm_tools.cpp holds them)
//
//  A character's maximum Health, Mana and Stamina can be raised and put back, Stamina can be set, the character can be made unkillable, invulnerable or free of Stamina cost, the
//  Health, Mana and Stamina its abilities cost and its cooldowns can be scaled (down to nothing), and it can be raised to a level.  Two doors reach them: the admin API's commands
//  (session/admin_commands.h, run by GmTravel::run_command) and the client's own GM console calls (ServerSetMaxHealth and the others, answered only with the GM switch on).  Every one
//  of them lasts until the session ends: nothing here is saved, and a new login starts with none of it.  Each answers in one plain line what changed, with the before and the after.
// ============================================================================
public:
    /// The resource a tool names: Health, Mana, Stamina, or (for the costs) all three.
    enum class GmResource : uint8_t { Health, Mana, Stamina, All };
    /// The three switches: unkillable, invulnerable and infinite stamina.
    enum class GmSwitch : uint8_t { Unkillable, Invulnerable, InfiniteStamina };
    /// What a tool did: `text` is the one plain line, or `refusal` says why nothing changed.
    struct GmToolResult {
        bool        ok = false;
        std::string refusal;
        std::string text;
    };
    /// Sets the character's maximum of `resource` (Health, Mana or Stamina) to `value` (1 to 10,000,000); no value puts the character's own maximum back.  The current value is held at a
    /// lowered maximum and is not filled by a raised one.
    GmToolResult gm_set_max(Connection& conn, GmResource resource, std::optional<double> value, Clock::time_point now, const std::string& by);
    /// Sets Stamina (held between 0 and its maximum).
    GmToolResult gm_set_stamina(Connection& conn, double value, Clock::time_point now, const std::string& by);
    /// Fills `resource` (Health, Mana or Stamina) to its maximum (the client's ServerMaxHealth, ServerMaxMana and ServerMaxStamina).
    GmToolResult gm_fill(Connection& conn, GmResource resource, Clock::time_point now, const std::string& by);
    /// Turns unkillable, invulnerable or infinite stamina on or off.
    GmToolResult gm_set_switch(Connection& conn, GmSwitch which, bool on, Clock::time_point now, const std::string& by);
    /// Scales what abilities, Sprint and Dodge cost of `resource` (or of all three): 0 to 10, 1 normal, 0 nothing.
    GmToolResult gm_set_consumption(Connection& conn, GmResource resource, double scalar, Clock::time_point now, const std::string& by);
    /// Scales every cooldown and charge recharge that starts from now on: 0 to 10, 1 normal.  0 also ends the running ones.
    GmToolResult gm_set_cooldown_scale(Connection& conn, double scalar, Clock::time_point now, const std::string& by);
    /// Raises the character to `level` by awarding the Adventuring experience it lacks (the give-experience path: the level-up effects, the ranks, the save).  A level at or below the
    /// current one, or past the game's level cap, is refused.
    GmToolResult gm_set_level(Connection& conn, int level, Clock::time_point now, const std::string& by);
    /// Raises the character `levels` levels (held at the cap).
    GmToolResult gm_add_levels(Connection& conn, int levels, Clock::time_point now, const std::string& by);
    /// Raises the character to the game's level cap.
    GmToolResult gm_to_max_level(Connection& conn, Clock::time_point now, const std::string& by);
    /// What the tools hold on the character, in one line: the maxima, the three switches, the scalars, and the run speed when it is not 1.
    GmToolResult gm_state() const;
    /// The game master's rules on the character now.
    const GmRules& gm_rules() const { return gm_rules_; }
    /// The id the world's registry has the character's shown pawn under (the pawn the other players see; 0 before it is in the world).
    uint64_t world_pawn_id() const { return world_pawn_; }
    /// The words the refusal of a kill or a set to 0 Health uses: "unkillable", "invulnerable" or "unkillable and invulnerable" (empty when neither is on).
    std::string gm_deathless_words() const;
    /// The client's own GM calls that this feature answers (ServerSetHealth ... ServerToggleMaxLevel) and the three it names and does not answer; how many were answered with the switch on.
    size_t gm_tool_calls_answered() const { return gm_tool_answered_; }
private:
    GmRules gm_rules_;                       // session only: the switches and scalars (see session/gm_rules.h)
    size_t  gm_tool_answered_ = 0;
    std::set<std::string> gm_unanswered_logged_;   // the unanswered calls named once this session
    /// Works the stats out again with the maxima as they are, tells the client, and says whether the pawn took it.
    bool gm_restat(Connection& conn, Clock::time_point now, const char* why);
    /// Hands the rules to the ability pipeline and the runtime, and the three bools to the pawn's CombatInfo.
    void gm_push_rules(Connection& conn, Clock::time_point now);
    /// The client's call by name: reads its parameters and goes through the same functions as the admin commands.
    void on_gm_tools_rpc(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// The player a client call that says bApplyToTarget acts on: the player the caller targets in slot 1 (`self_conn` is the caller's connection), with its connection in `conn_out`.
    /// Null, with `why`, when the target is no player of this world.
    PlayerSession* gm_target_player(Connection& self_conn, Connection*& conn_out, std::string* why);
