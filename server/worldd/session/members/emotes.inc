// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/members/emotes.inc: the members of the emote feature (session/player_emotes.cpp)
//  Included at the end of PlayerSession (session/members_registered.inc); it sets its own public: and private:.
// ============================================================================
public:
    /// The emote calls the session looked at: the ones that played (or ended the Rest), the ones it refused (a word that is no emote, an ability the content tables do not hold, a refusal of the
    /// ability runtime, a character that cannot) and the ones dropped at the budget.
    size_t emotes_played() const { return emotes_played_; }
    size_t emotes_refused() const { return emotes_refused_; }
    size_t emotes_dropped() const { return emotes_dropped_; }

private:
    /// A burst of eight emote calls, then four a second: an accepted emote costs the client an update of the pawn.
    static constexpr uint32_t                  kEmoteBurst = 8;
    static constexpr std::chrono::milliseconds kEmoteInterval{250};
    /// Server ServerPlayEmote: the word of a typed emote command (/sit, /wave ...) plays its ability or is refused.
    void on_play_emote(Connection& conn, const protocol::repl::ClientRpc& rpc, Clock::time_point now);
    /// /sit: the Rest.  Sits the character down; a second /sit, while the Rest runs, ends it.
    void emote_sit(Connection& conn, const std::string& word, Clock::time_point now);
    /// Any other word: its ability, through the generic ability runtime.
    void emote_play(Connection& conn, int64_t ability, const std::string& ability_name, const std::string& word, Clock::time_point now);
    /// Counts and logs a refusal; the client is sent nothing.
    void emote_refusal(const std::string& word, const char* why);
    /// The ClientInstanceId the server gives an ability it starts for an emote: the game client began no instance of its own, so the number is negative and never one of the client's own.
    int32_t next_emote_instance() { return emote_instance_ = emote_instance_ <= -1000000 ? -1 : emote_instance_ - 1; }
    RequestBudget emote_budget_{kEmoteBurst, kEmoteInterval};
    int32_t       emote_instance_ = 0;
    size_t        emotes_played_ = 0, emotes_refused_ = 0, emotes_dropped_ = 0;
    size_t        emote_logged_ = 0, emote_refusals_logged_ = 0, emote_unreadable_logged_ = 0, emote_shown_failures_ = 0;

    // The abilities the other players see: every active ability item of this player's own pawn (casts, weapon swings, combos, Sprint, Dodge, channels, fishing, mount summons and emotes)
    // is mirrored to the pawn the other players are shown (the registry's actor of kind Player, session/player_presence.cpp), whose AbilityComponent dynamically loads their ability records
    // and carries their montage exports.
    /// Maximum unique non-emote ability records dynamically appended to the observer pawn's ReplicatedRecordsToLoad beyond the initial emotes.
    static constexpr size_t kMaxShownDynamicRecords = 256;
    /// Active ability items the player's own pawn holds now, by ServerInstanceId, kept from ability changes whether or not the observer pawn is in the world yet.
    std::map<int64_t, bootstrap::ActiveAbilityItem> shown_abilities_;
    /// ... and the ones the observer pawn currently holds: the element of its ReplicatedActiveAbilities and the item as it was written.
    struct ShownAbility {
        int32_t                      element = 0;
        bootstrap::ActiveAbilityItem item;
    };
    std::map<int64_t, ShownAbility> shown_abilities_seen_;
    /// FastArray element ids of observer ability items retired in place with Montage cleared; pruned when the next fresh ability starts.
    std::vector<int32_t>            shown_abilities_retired_;
    bool                            shown_abilities_dirty_ = false;   // shown_abilities_ changed since the observer pawn was brought in line
    /// Applies an AbilityChange to the player's own pawn and mirrors any active ability item changes into shown_abilities_.
    bool apply_ability_change(const bootstrap::AbilityChange& change);
    /// Keeps shown_abilities_ in line with an ability change that was applied to the player's own pawn.
    void note_shown_abilities(const bootstrap::AbilityChange& change);
    /// Every tick, after sync_presence: brings the observer pawn's ReplicatedRecordsToLoad, ReplicatedActiveAbilities and ability_exports in line with shown_abilities_ (tick_logic, before view passes).
    void run_shown_abilities(Connection& conn, Clock::time_point now);
private:
