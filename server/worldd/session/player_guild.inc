// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_guild.inc  (social, step 9: the guilds)
//
//  A guild is the data's: three ranks (the defaults of Guild_Information_Base: Guild Leader, Officer, Member, with that record's 35 permissions), a starting
//  capacity of 50, an invitation of 60 s, a join cooldown of 432,000 s after leaving one, no creation cost (the data's GuildCost is 0 Money) and the leader's
//  leaving action: the next-highest-ranking member becomes the leader.  The guild is one state for this world (guild_book(), shared by the sessions) and one
//  record in the character service (migration 0026): it is read with the character at the login and written whole after every change, versioned so a second
//  writer cannot overwrite a change.
//
//  The client's calls come on the pawn's guild component (UIntrepidGuildComponent, the scope RpcScope::GuildComponent): create, invite, accept, decline, leave,
//  kick, disband, reassign a member's rank, assign the leader, get the data, the rank hierarchy (refused: the data's three ranks are fixed here), and guild
//  chat.  Every request the guild answers gets ClientGuildRequestSucceeded(RequestType, Message, bChatMessageOnly 0) or ClientGuildRequestFailed(RequestType,
//  Message) on the same component, with the client's EGuildRequestType value; a rank that may not make a request is refused with the game's own text ("You do
//  not have permissions to invite players to your guild." and the like).  The roster, the guild's name, the cooldown and the member's own row live in the
//  component's replicated properties (bootstrap/bootstrap_guild.inc); the nameplate reads the name over every pawn, the guild window the roster on the
//  member's own pawn, and the GuildMember alignment (the guild's GUID) makes guildmates green.
//
//  Guild chat: ServerSendMessageToGuild(Message, Category, Emblems) reaches the online members of the guild whose rank has bReadGuildChat, from the sender's
//  name and in the category the client sent; only a rank with bWriteGuildChat may send one, and the game's own text is sent back otherwise.  A line that is
//  empty or over 512 characters is refused as chat's are.
//
//  Not built: the perks and the guild's levels and experience (the client may buy them; no call is answered), guild storage, wars, the board, the calendar and
//  the patron guild hall: their systems are not here (the report says so).  The CreateGuild cost is 0 (the data), so no purse is read.
// ============================================================================
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace {

// The client's EGuildRequestType values the replies carry.
constexpr uint64_t kGuildCreateType = 1, kGuildInviteType = 2, kGuildKickType = 3, kGuildAcceptType = 4, kGuildLeaveType = 5, kGuildMembersType = 6,
                   kGuildDisbandType = 7, kGuildAssignLeaderType = 8, kGuildDeclineType = 9, kGuildDeclareWarType = 10,
                   kGuildFinishWarType = 11, kGuildUpdateWarScoreType = 12, kGuildListType = 13, kGuildRankHierarchyType = 14,
                   kGuildMemberRankType = 15;

// The 35 permissions in the client's order (FGuildPermissionsSettings): the bits this file reads.
constexpr uint64_t kGuildPermInvite = 1ull << 0;
constexpr uint64_t kGuildPermKick = 1ull << 1;
constexpr uint64_t kGuildPermDisband = 1ull << 7;
constexpr uint64_t kGuildPermAssignRanks = 1ull << 12;
constexpr uint64_t kGuildPermReadChat = 1ull << 29;
constexpr uint64_t kGuildPermWriteChat = 1ull << 30;
constexpr uint64_t kGuildPermDeclareWar = 1ull << 32;

// The data's Guild_Information_Base: the starting capacity, the invitation's length, the cooldown after leaving and the leader's rank.
constexpr size_t kGuildMaxMembers = 50;
constexpr std::chrono::seconds kGuildInviteLifetime{60};
constexpr int64_t kGuildCooldownMs = 432000ll * 1000;
constexpr int kGuildLeaderRank = 0;

/// The longest guild name the server accepts (the client checks its own range from the game's constants; see the report).
constexpr size_t kGuildNameMin = 3, kGuildNameMax = 20;

char guild_fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool guild_same_name(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return guild_fold(x) == guild_fold(y); });
}

std::string guild_trim(const std::string& text) {
    size_t first = 0, last = text.size();
    while (first < last && (text[first] == ' ' || text[first] == '\t')) ++first;
    while (last > first && (text[last - 1] == ' ' || text[last - 1] == '\t')) --last;
    return text.substr(first, last - first);
}

/// The client's own name rule: ASCII letters with single spaces between the words, 3 to 20 characters; `why` says which rule failed.
bool guild_name_ok(const std::string& name, std::string& why) {
    if (name.size() < kGuildNameMin || name.size() > kGuildNameMax) {
        why = "A guild name is 3 to 20 letters.";
        return false;
    }
    size_t words = 0;
    size_t i = 0;
    while (i < name.size()) {
        if (!((name[i] >= 'A' && name[i] <= 'Z') || (name[i] >= 'a' && name[i] <= 'z'))) {
            why = "A guild name is letters, with single spaces between the words.";
            return false;
        }
        while (i < name.size() && ((name[i] >= 'A' && name[i] <= 'Z') || (name[i] >= 'a' && name[i] <= 'z'))) ++i;
        ++words;
        if (i < name.size()) {
            if (name[i] != ' ' || i + 1 == name.size()) {
                why = "A guild name is letters, with single spaces between the words.";
                return false;
            }
            ++i;
        }
    }
    if (words == 0) {
        why = "A guild name is letters, with single spaces between the words.";
        return false;
    }
    return true;
}

std::string guild_hex(const std::array<uint32_t, 4>& guid) {
    char text[33];
    std::snprintf(text, sizeof text, "%08x%08x%08x%08x", guid[0], guid[1], guid[2], guid[3]);
    return text;
}

/// The guild creation scroll the character holds: the first item in the item bag whose use opens the create panel (item_use.activation
/// OpenGuildCreationMenu).  The item's data says it, not a record Guid; a create takes one scroll (on_guild_create).
std::optional<svc::InventoryItem> guild_creation_scroll(const PlayerSession& s, const content::ContentDb& db) {
    for (const svc::InventoryItem& item : s.inventory().items()) {
        if (item.container != svc::ItemContainer::Backpack) continue;
        std::string error;
        const auto use = db.item_use(item.item_record_id, error);
        if (use && use->activation == "OpenGuildCreationMenu") return item;
    }
    return std::nullopt;
}

std::optional<svc::InventoryItem> guild_war_scroll(const PlayerSession& s, const content::ContentDb& db, int64_t war_record_v2_id) {
    for (const svc::InventoryItem& item : s.inventory().items()) {
        if (item.container != svc::ItemContainer::Backpack) continue;
        std::string error;
        const auto war = db.item_war(item.item_record_id, error);
        if (war && error.empty() && war->war_record_v2_id == war_record_v2_id) return item;
    }
    return std::nullopt;
}

std::array<uint32_t, 4> guild_guid_of(const PlayerSession& s) {
    const auto& g = s.bootstrap().setup().character_guid;
    return {g[0], g[1], g[2], g[3]};
}

std::array<uint32_t, 4> guild_mint_guid() {
    static thread_local std::mt19937 rng{std::random_device{}()};
    std::array<uint32_t, 4> guid{};
    for (uint32_t& word : guid) word = static_cast<uint32_t>(rng());
    if (guid == std::array<uint32_t, 4>{}) guid[0] = 1;
    return guid;
}

std::string guild_shown(const std::string& text) {
    std::string out = text.substr(0, 80);
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
    }
    if (text.size() > 80) out += "...";
    return out;
}

/// The name a call carries at `path`, empty when the string is not on the wire; nullopt when the call does not decode.
std::optional<std::string> guild_call_text(const repl::ClientRpc& rpc, const char* path) {
    if (!rpc.call.decoded) return std::nullopt;
    const repl::Value* value = repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, path);
    const std::string* text = value ? value->get_if<std::string>() : nullptr;
    return text ? *text : std::string();
}

/// The four int32 words of the FGuid at `prefix` of a client call; nullopt when the call does not decode.
std::optional<std::array<uint32_t, 4>> guild_call_guid(const repl::ClientRpc& rpc, const char* prefix) {
    if (!rpc.call.decoded) return std::nullopt;
    std::array<uint32_t, 4> words{};
    for (int i = 0; i < 4; ++i) {
        const std::string path = std::string(prefix) + "." + "ABCD"[i];
        const auto word = repl::rpcf::int_or(repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, path), 0);
        if (!word) return std::nullopt;
        words[static_cast<size_t>(i)] = static_cast<uint32_t>(*word);
    }
    return words;
}

/// The guilds of this process: one world's sessions share them (a name is looked up in the world's directory before it joins one).
std::vector<std::unique_ptr<PlayerSession::Guild>>& guild_book() {
    static std::vector<std::unique_ptr<PlayerSession::Guild>> guilds;
    return guilds;
}

PlayerSession::Guild* guild_by_id(const std::array<uint32_t, 4>& id) {
    for (const auto& g : guild_book()) {
        if (g->id == id) return g.get();
    }
    return nullptr;
}

PlayerSession::Guild* guild_by_name(const std::string& name) {
    for (const auto& g : guild_book()) {
        if (guild_same_name(g->name, name)) return g.get();
    }
    return nullptr;
}

void guild_erase(PlayerSession::Guild* g) {
    auto& book = guild_book();
    book.erase(std::remove_if(book.begin(), book.end(), [g](const std::unique_ptr<PlayerSession::Guild>& held) { return held.get() == g; }), book.end());
}

/// Whether `g` is still one of the guilds of this process: a session that was not told when its guild went away (a failed one is skipped by the roster's
/// lookups) must not read it.
bool guild_alive(const PlayerSession::Guild* g) {
    if (!g) return false;
    for (const auto& held : guild_book()) {
        if (held.get() == g) return true;
    }
    return false;
}

/// The invitation `g` has out for the character `guid`, or nullptr.
PlayerSession::GuildInvite* guild_invite_of(PlayerSession::Guild& g, const std::array<uint32_t, 4>& guid) {
    for (PlayerSession::GuildInvite& i : g.invites) {
        if (i.guid == guid) return &i;
    }
    return nullptr;
}

/// `g` forgets its invitation for the character `guid`.
void guild_drop_invite(PlayerSession::Guild& g, const std::array<uint32_t, 4>& guid) {
    g.invites.erase(std::remove_if(g.invites.begin(), g.invites.end(), [&](const PlayerSession::GuildInvite& i) { return i.guid == guid; }), g.invites.end());
}

/// The guild as the character service takes it: version 0 for a create, else the version it writes over.
svc::Guild guild_service_of(const PlayerSession::Guild& g, int64_t version) {
    svc::Guild out;
    out.id = guild_hex(g.id);
    out.name = g.name;
    out.version = version;
    for (const PlayerSession::GuildRankRow& r : g.ranks) out.ranks.push_back({r.name, r.permissions});
    out.level = g.level;
    out.experience = g.experience;
    out.capacity = g.capacity;
    out.level_cap = g.level_cap;
    for (const PlayerSession::GuildMemberRow& row : g.members) {
        svc::GuildMember m;
        m.character_id = guild_hex(row.guid);
        m.name = row.name;
        m.rank = row.rank;
        m.level = row.level;
        m.class_id = row.class_id;
        m.joined_ms = static_cast<int64_t>(row.joined);
        m.last_online_ms = static_cast<int64_t>(row.last_online);
        out.members.push_back(std::move(m));
    }
    return out;
}

/// The session whose character is `guid` now, or nullptr (a session that has joined, phased in or not).
PlayerSession* guild_session_of(const PlayerWorld* world, const std::array<uint32_t, 4>& guid) {
    PlayerSession::ChatEntry* e = PlayerSession::ChatEntry::joined(world, guid);
    return e ? e->self : nullptr;
}

/// The roster's row of `guid` in `g`, or nullptr.
PlayerSession::GuildMemberRow* guild_row_of(PlayerSession::Guild& g, const std::array<uint32_t, 4>& guid) {
    for (PlayerSession::GuildMemberRow& row : g.members) {
        if (row.guid == guid) return &row;
    }
    return nullptr;
}

/// The live level of a member: the session's when it is in this world, the stored row's otherwise.
int guild_member_level(const PlayerWorld* world, const PlayerSession::GuildMemberRow& row) {
    if (const PlayerSession* s = guild_session_of(world, row.guid)) return s->progress().level;
    return row.level;
}

/// The live class of a member (a byte, the client's ECharacterClass).
int guild_member_class(const PlayerWorld* world, const PlayerSession::GuildMemberRow& row) {
    if (const PlayerSession* s = guild_session_of(world, row.guid)) return s->class_id();
    return row.class_id;
}

bool guild_member_online(const PlayerWorld* world, const std::array<uint32_t, 4>& guid) { return guild_session_of(world, guid) != nullptr; }

}  // namespace

const std::vector<PlayerSession::GuildRankRow>& PlayerSession::guild_default_ranks() {
    // Guild_Information_Base.DefaultRanks: the leader's 35 permissions all set, the officer's 26 and the member's 8 (the record's own values).
    static const std::vector<GuildRankRow> ranks = {{"Guild Leader", 0x7ffffffffull}, {"Officer", 0x7ffcfc7full}, {"Member", 0x65006014ull}};
    return ranks;
}

PlayerSession::GuildMemberRow* PlayerSession::guild_member_of(Guild& g, const std::array<uint32_t, 4>& guid) const { return guild_row_of(g, guid); }

bool PlayerSession::guild_may(const Guild& g, uint64_t bit) const {
    if (guild_rank_ < 0 || static_cast<size_t>(guild_rank_) >= g.ranks.size()) return false;
    return (g.ranks[static_cast<size_t>(guild_rank_)].permissions & bit) != 0;
}

// ---- the join ---------------------------------------------------------------------------------------------------------------

void PlayerSession::init_guild(const svc::Character& character) {
    guild_ = nullptr;
    guild_rank_ = -1;
    guild_name_.clear();
    guild_cooldown_until_ = 0;
    guild_level_seen_ = progress().level;
    if (character.guild) {
        guild_cooldown_until_ = std::max<int64_t>(0, character.guild->cooldown_until_ms);   // (a cooldown with no guild is the record of a character that left)
        if (const auto words = bootstrap::character_guid_words(character.guild->id)) {
            const std::array<uint32_t, 4> id = *words;
            Guild* g = guild_by_id(id);
            if (!g) {
                auto made = std::make_unique<Guild>();
                made->id = id;
                made->name = character.guild->name;
                made->version = character.guild->version;
                for (const svc::GuildRank& r : character.guild->ranks) made->ranks.push_back({r.name, r.permissions});
                if (made->ranks.empty()) made->ranks = guild_default_ranks();
                made->level = character.guild->level;
                made->experience = character.guild->experience;
                made->capacity = character.guild->capacity;
                made->level_cap = character.guild->level_cap;
                for (const svc::GuildMember& m : character.guild->members) {
                    const auto member_id = bootstrap::character_guid_words(m.character_id);
                    if (!member_id) continue;
                    GuildMemberRow row;
                    row.guid = *member_id;
                    row.name = m.name;
                    row.rank = static_cast<uint8_t>(std::clamp(m.rank, 0, 2));
                    row.level = static_cast<uint8_t>(std::clamp(m.level, 1, 25));
                    row.class_id = static_cast<uint8_t>(std::clamp(m.class_id, 0, 8));
                    row.joined = static_cast<uint64_t>(std::max<int64_t>(0, m.joined_ms));
                    row.last_online = static_cast<uint64_t>(std::max<int64_t>(0, m.last_online_ms));
                    row.guild_guid = id;
                    made->members.push_back(std::move(row));
                }
                g = made.get();
                guild_book().push_back(std::move(made));
                const bool led = std::any_of(g->members.begin(), g->members.end(), [](const GuildMemberRow& row) { return row.rank == kGuildLeaderRank; });
                if (!led && !g->members.empty()) {   // (the leader's character was deleted: the data's RemovedLeaderAction, as when the leader leaves)
                    guild_promote_next(*g);
                    guild_save(*g, /*create=*/false);
                }
            }
            guild_ = g;
            guild_name_ = g->name;
            const GuildMemberRow* mine = guild_row_of(*g, guild_guid_of(*this));
            guild_rank_ = mine && mine->rank < g->ranks.size() ? static_cast<int>(mine->rank) : -1;   // (the book's row: it is newer than the login's read when another member is online)
            if (guild_rank_ < 0) {   // (the book's state is newer than the login's read: the session is not a member of it)
                guild_ = nullptr;
                guild_rank_ = -1;
                guild_name_.clear();
            } else {
                guild_level_seen_ = progress().level;
            }
        } else {
            spdlog::warn("[guild] {}: the character service sent a guild id that is not 32 hex digits: the character joins no guild", name());
        }
    }
    if (world_) world_->guild_wars().tick(guild_war_now_sec());
    bootstrap::GuildWire wire;
    wire.cooldown_until = guild_cooldown_until_;
    if (guild_) {
        if (const GuildMemberRow* self = guild_row_of(*guild_, guild_guid_of(*this))) wire = guild_wire_of(*guild_, *self);
    }
    pb_.set_guild(wire);
    // (the component and the GuildMember alignment go out after the phase-in: open_guild)
    if (world_) {
        guild_war_seen_version_ = world_->guild_wars().version();
        guild_war_toast_seq_ = world_->guild_wars().latest_toast_seq();
        guild_war_end_seq_ = world_->guild_wars().latest_end_seq();
        if (guild_ && !world_->guild_wars().active_wars_for_guild(guild_->id).empty()) {
            pb_.set_orgs_at_war_toast(true);
        }
    }
    if (guild_) {
        spdlog::info("[guild] {}: joins its guild {} ({} member(s), rank {})", name(), guild_->name, guild_->members.size(), guild_rank_);
        guild_refresh_members(*guild_, "a member logged in");   // (the others' rosters show this member online)
    }
}

int64_t PlayerSession::guild_war_now_sec() const {
    if (wall_clock_for_test) return wall_clock_for_test() / 1000;
    if (world_ && world_->has_wall_clock_for_test()) return world_->wall_now_ms() / 1000;
    return wall_ms() / 1000;
}

// ---- the pawn's state -------------------------------------------------------------------------------------------------------

bootstrap::GuildWire PlayerSession::guild_wire_of(const Guild& g, const GuildMemberRow& self) const {
    bootstrap::GuildWire wire;
    wire.guid = g.id;
    wire.name = g.name;
    wire.level = static_cast<uint8_t>(std::clamp(g.level, 1, 10));
    wire.experience = static_cast<uint32_t>(std::max(0, g.experience));
    wire.capacity = static_cast<uint16_t>(std::clamp(g.capacity, 1, 200));
    wire.level_cap = static_cast<uint8_t>(std::clamp(g.level_cap, 1, 50));
    for (const GuildRankRow& r : g.ranks) wire.ranks.push_back({r.name, r.permissions});
    const auto row_of = [&](const GuildMemberRow& row, bool online) {
        bootstrap::GuildMemberWire m;
        m.guid = row.guid;
        m.name = row.name;
        m.rank = row.rank;
        m.level = static_cast<uint8_t>(std::clamp(guild_member_level(world_, row), 1, 25));
        m.class_id = static_cast<uint8_t>(std::clamp(guild_member_class(world_, row), 0, 8));
        m.last_online = row.last_online / 1000;   // (the store's milliseconds, the wire's Unix seconds)
        m.joined = row.joined / 1000;             // (the store's milliseconds, the wire's Unix seconds)
        m.group = row.group;
        m.guild_guid = g.id;
        m.online = online;
        return m;
    };
    for (const GuildMemberRow& row : g.members) wire.members.push_back(row_of(row, guild_member_online(world_, row.guid)));
    wire.self = row_of(self, guild_member_online(world_, self.guid));
    wire.cooldown_until = guild_cooldown_until_;
    if (world_) {
        wire.war_charges = world_->guild_wars().charges_for_guild(g.id, guild_war_now_sec(), &g.war_charges_cooldown);
        wire.wars = world_->guild_wars().guild_data_wars_for(g.id);
        wire.war_display = world_->guild_wars().war_display_for(g.id);
        wire.war_alignments = world_->guild_wars().alignments_for_guild(g.id);
    } else {
        wire.war_charges = g.war_charges_cooldown;
    }
    return wire;
}

void PlayerSession::open_guild(Connection& conn) {
    queue("GuildComponent open", [this](bootstrap::PlayerBootstrap& pb) {
        std::optional<bootstrap::Send> open = pb.guild_open();
        if (guild_) note_shown_alignment();   // (the GuildMember alignment came with it: the pawn the others are shown takes it from there)
        return open;
    }, conn, /*must_build=*/false);   // (a member's roster may have opened the component before this step: then there is nothing left to send)
    if (guild_ && world_ && !world_->guild_wars().active_wars_for_guild(guild_->id).empty()) {
        const uint8_t guild_war_type = static_cast<uint8_t>(repl::WarType::Guild);
        queue("ClientSendPlayerAtWarToastOnLogin", [guild_war_type](bootstrap::PlayerBootstrap& pb) {
            return pb.player_at_war_toast_on_login(guild_war_type);
        }, conn, /*must_build=*/true);
    }
}

bool PlayerSession::guild_refresh_pawn(Connection& conn) {
    bootstrap::GuildWire wire;
    wire.cooldown_until = guild_cooldown_until_;
    const GuildMemberRow* self = guild_ ? guild_row_of(*guild_, guild_guid_of(*this)) : nullptr;
    if (guild_ && self) wire = guild_wire_of(*guild_, *self);
    if (!pb_.set_guild(wire)) {
        spdlog::warn("[guild] {}: the pawn's GuildComponent does not take the guild: {}", name(), pb_.error().empty() ? "no reason" : pb_.error());
        return false;
    }
    queue("GuildComponent", [](bootstrap::PlayerBootstrap& pb) { return pb.guild_open(); }, conn, /*must_build=*/true);   // (the first chain of the component when it has none yet)
    return true;
}

void PlayerSession::guild_refresh_members(Guild& g, const char* why) {
    size_t told = 0;
    for (const GuildMemberRow& row : g.members) {
        PlayerSession* member = guild_session_of(world_, row.guid);
        if (!member || member->guild_ != &g || member->finished_ || member->failed_) continue;
        Connection* conn = member->chat_entry_.connection;
        if (!conn) continue;
        member->guild_level_seen_ = member->progress().level;
        if (member->guild_refresh_pawn(*conn)) ++told;
    }
    spdlog::log(level_for(guild_logged_, 20), "[guild] {}: the guild {} was sent to {} member(s) ({})", name(), g.name, told, why);
}

// ---- the character service ---------------------------------------------------------------------------------------------------

void PlayerSession::guild_save(Guild& g, bool create) {
    if (!sink_) return;
    const svc::Guild out = guild_service_of(g, create ? 0 : g.version);
    g.version = create ? 1 : g.version + 1;   // (the save makes the version one more; the next save writes over it; the saver keeps the order of the saves of one guild)
    sink_->save_guild(out);
}

bool PlayerSession::guild_register(Guild& g) {
    if (!sink_) return true;
    const svc::CallStatus status = sink_->create_guild_now(guild_service_of(g, 0));
    if (status == svc::CallStatus::Ok) {
        g.version = 1;   // (the service holds it: nothing is left to create)
        return true;
    }
    if (status == svc::CallStatus::Refused) {
        spdlog::warn("[guild] {}: the character service refused the new guild {}: its name is taken", name(), guild_shown(g.name));
        return false;
    }
    guild_save(g, /*create=*/true);   // (the service did not answer: the guild is made here and saved as the service comes back)
    return true;
}

std::unique_ptr<PlayerSession::Guild> PlayerSession::guild_found(const std::string& name, const PlayerSession& founder, int64_t now_ms) {
    auto made = std::make_unique<Guild>();
    made->id = guild_mint_guid();
    made->name = name;
    made->ranks = guild_default_ranks();
    made->capacity = static_cast<int>(kGuildMaxMembers);
    GuildMemberRow row;
    row.guid = guild_guid_of(founder);
    row.name = founder.name();
    row.rank = static_cast<uint8_t>(kGuildLeaderRank);
    row.level = static_cast<uint8_t>(std::clamp(founder.progress().level, 1, 25));
    row.class_id = static_cast<uint8_t>(std::clamp(founder.class_id(), 0, 8));
    row.joined = static_cast<uint64_t>(std::max<int64_t>(0, now_ms));
    row.last_online = row.joined;
    row.guild_guid = made->id;
    made->members.push_back(std::move(row));
    return made;
}

void PlayerSession::guild_save_cooldown(const std::array<uint32_t, 4>& guid, int64_t until_ms) {
    if (!sink_) return;
    sink_->save_guild_cooldown(guild_hex(guid), until_ms);
}

void PlayerSession::guild_save_disbanded(Guild& g) {
    if (!sink_) return;
    svc::Guild out;
    out.id = guild_hex(g.id);
    out.name = g.name;
    out.version = g.version;
    out.disband = true;
    sink_->save_guild(out);
}

// ---- the membership ----------------------------------------------------------------------------------------------------------

void PlayerSession::guild_add_member(Guild& g, PlayerSession& who, int rank, int64_t now_ms) {
    if (GuildMemberRow* held = guild_row_of(g, guild_guid_of(who))) {
        held->rank = static_cast<uint8_t>(std::clamp(rank, 0, 2));
        held->last_online = static_cast<uint64_t>(now_ms);
    } else {
        GuildMemberRow row;
        row.guid = guild_guid_of(who);
        row.name = who.name();
        row.rank = static_cast<uint8_t>(std::clamp(rank, 0, 2));
        row.level = static_cast<uint8_t>(std::clamp(who.progress().level, 1, 25));
        row.class_id = static_cast<uint8_t>(std::clamp(who.class_id(), 0, 8));
        row.joined = static_cast<uint64_t>(std::max<int64_t>(0, now_ms));
        row.last_online = row.joined;
        row.guild_guid = g.id;
        g.members.push_back(std::move(row));
    }
    who.guild_ = &g;
    who.guild_rank_ = std::clamp(rank, 0, 2);
    who.guild_name_ = g.name;
    who.guild_cooldown_until_ = 0;
    who.guild_level_seen_ = who.progress().level;
    who.guild_pending_name_.clear();
    who.guild_pending_inviter_.clear();
    guild_drop_invite(g, guild_guid_of(who));
}

void PlayerSession::guild_promote_next(Guild& g) {
    GuildMemberRow* best = nullptr;
    for (GuildMemberRow& row : g.members) {
        if (row.rank == 0) continue;
        // the highest rank below the leader, then the earliest joined
        if (!best || row.rank < best->rank || (row.rank == best->rank && row.joined < best->joined)) best = &row;
    }
    if (!best) return;
    best->rank = 0;
    if (PlayerSession* s = guild_session_of(world_, best->guid); s && s->guild_ == &g) s->guild_rank_ = 0;
    spdlog::info("[guild] {}: {} is its leader now (the leader left)", name(), best->name);
}

void PlayerSession::guild_remove_member(Guild& g, const std::array<uint32_t, 4>& guid, bool tell, const char* why) {
    const auto at = std::find_if(g.members.begin(), g.members.end(), [&](const GuildMemberRow& row) { return row.guid == guid; });
    if (at == g.members.end()) return;
    const bool was_leader = at->rank == 0;
    const std::string name_of = at->name;
    PlayerSession* member = guild_session_of(world_, guid);
    g.members.erase(at);
    if (member) {
        member->guild_ = nullptr;
        member->guild_rank_ = -1;
        member->guild_name_.clear();
        member->guild_level_seen_ = 0;
        if (!member->pb_.set_guild_war_alignments({})) {
            spdlog::warn("[guild] {}: failed to clear guild war alignments on removal", member->name());
        }
        member->pb_.set_guild_alignment({});
        member->note_shown_alignment();
        if (tell) {
            if (Connection* conn = member->chat_entry_.connection) member->guild_refresh_pawn(*conn);
        }
    }
    if (was_leader && !g.members.empty()) guild_promote_next(g);
    guild_refresh_members(g, why);
    spdlog::log(level_for(guild_logged_, 20), "[guild] {}: {} left the guild ({} member(s) remain)", name(), guild_shown(name_of), g.members.size());
}

void PlayerSession::guild_cancel_pending() {
    if (guild_pending_name_.empty()) return;
    if (Guild* g = guild_by_name(guild_pending_name_)) guild_drop_invite(*g, guild_guid_of(*this));
    guild_pending_name_.clear();
    guild_pending_inviter_.clear();
}

// ---- the calls --------------------------------------------------------------------------------------------------------------

void PlayerSession::on_guild_create(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    const std::optional<std::string> sent = guild_call_text(rpc, "InGuildName");   // (the client's own name for the name a create carries)
    if (!sent) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[guild] {}: a ServerCreateGuild does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    if (guild_) {
        guild_reply(conn, false, kGuildCreateType, "You are already in a guild.");
        return;
    }
    if (bags_commit_pending()) {
        guild_reply(conn, false, kGuildCreateType,
                    trade_commit_pending() ? "Cannot create a guild while a trade is finalizing."
                                           : "Cannot create a guild while a ground crate is finalizing.");
        return;
    }
    if (guild_cooldown_until_ > wall_ms()) {
        guild_reply(conn, false, kGuildCreateType, "You may not join a guild for a while.");
        return;
    }
    const std::string name_wanted = guild_trim(*sent);
    std::string why;
    if (!guild_name_ok(name_wanted, why)) {
        guild_reply(conn, false, kGuildCreateType, why);
        return;
    }
    if (guild_by_name(name_wanted)) {
        guild_reply(conn, false, kGuildCreateType, "That guild name is taken.");
        return;
    }
    // the guild is made with a guild creation scroll (the item_use activation OpenGuildCreationMenu whose use opened the panel): a create without one is
    // refused, and every refusal above and below (the join cooldown, a name the service has) leaves the scroll in the bag
    const content::ContentDb* content = world_ ? world_->content() : nullptr;
    const std::optional<svc::InventoryItem> scroll = content ? guild_creation_scroll(*this, *content) : std::nullopt;
    if (!scroll) {
        guild_reply(conn, false, kGuildCreateType, "You need a guild creation scroll to create a guild.");
        return;
    }
    auto made = guild_found(name_wanted, *this, wall_ms());
    if (!guild_register(*made)) {   // (a guild none of whose members is online here has the name)
        guild_reply(conn, false, kGuildCreateType, "That guild name is taken.");
        return;
    }
    Guild* g = made.get();
    guild_book().push_back(std::move(made));
    guild_add_member(*g, *this, kGuildLeaderRank, wall_ms());
    if (world_) {
        guild_war_seen_version_ = world_->guild_wars().version();
        guild_war_toast_seq_ = world_->guild_wars().latest_toast_seq();
        guild_war_end_seq_ = world_->guild_wars().latest_end_seq();
    }
    // the scroll pays for the guild: one is taken now, as a used item's Remove (the use only opened the panel)
    const items::Outcome paid = inventory_.consume(scroll->container, scroll->slot, scroll->instance_guid, 1);
    if (paid.ok) {
        apply_outcome(conn, paid, "a guild creation scroll is used", /*with_toasts=*/true);
    } else {
        spdlog::warn("[guild] {}: the guild {} was made but its scroll stayed: {}", name(), g->name, paid.refusal);
    }
    guild_reply(conn, true, kGuildCreateType, "Guild " + g->name + " was successfully created!");
    guild_refresh_pawn(conn);
    pb_.set_guild_alignment(g->id);
    note_shown_alignment();
    spdlog::info("[guild] {}: created the guild {} ({})", name(), g->name, guild_hex(g->id));
}

void PlayerSession::on_guild_invite(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    if (!guild_) {
        guild_reply(conn, false, kGuildInviteType, "You are not in a guild.");
        return;
    }
    if (!guild_may(*guild_, kGuildPermInvite)) {
        guild_reply(conn, false, kGuildInviteType, "You do not have permissions to invite players to your guild.");
        return;
    }
    const std::optional<std::string> sent = guild_call_text(rpc, "InviteeName");   // (the client's own name for the invited character's name)
    if (!sent) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[guild] {}: a ServerInvitePlayerToGuild does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    const std::string target_name = guild_trim(*sent);
    if (target_name.empty()) {
        guild_reply(conn, false, kGuildInviteType, "No player is named.");
        return;
    }
    ChatEntry* entry = ChatEntry::find(world_, target_name);
    if (!entry || !entry->self) {
        guild_reply(conn, false, kGuildInviteType, target_name + " is not online.");
        return;
    }
    PlayerSession& target = *entry->self;
    if (target.guild_) {
        guild_reply(conn, false, kGuildInviteType, target.name() + " is already in a guild.");
        return;
    }
    if (target.guild_cooldown_until_ > wall_ms()) {
        guild_reply(conn, false, kGuildInviteType, target.name() + " may not join a guild for a while.");
        return;
    }
    if (guild_->members.size() >= static_cast<size_t>(std::max(1, guild_->capacity))) {
        guild_reply(conn, false, kGuildInviteType, "Your guild is full.");
        return;
    }
    if (!target.guild_pending_name_.empty()) {
        guild_reply(conn, false, kGuildInviteType, target.name() + " already has a guild invitation pending.");
        return;
    }
    Connection* target_conn = target.chat_entry_.connection;
    if (!target_conn) {
        guild_reply(conn, false, kGuildInviteType, target.name() + " is not online.");
        return;
    }
    guild_->invites.erase(std::remove_if(guild_->invites.begin(), guild_->invites.end(), [now](const GuildInvite& i) { return now >= i.expires; }), guild_->invites.end());
    guild_drop_invite(*guild_, guild_guid_of(target));
    guild_->invites.push_back({target.name(), guild_guid_of(target), name(), now + kGuildInviteLifetime});
    target.guild_pending_name_ = guild_->name;
    target.guild_pending_inviter_ = name();
    target.guild_pending_expires_ = now + kGuildInviteLifetime;
    const std::string uuid = guild_hex(guild_mint_guid());
    const std::string guild_name = guild_->name;
    const std::string inviter = name();
    target.queue("ClientInvitePlayerToGuild", [uuid, inviter, guild_name](bootstrap::PlayerBootstrap& pb) { return pb.guild_invite(uuid, inviter, guild_name); }, *target_conn,
                 /*must_build=*/true);
    guild_reply(conn, true, kGuildInviteType, target.name() + " has been invited to " + guild_->name + "!");
    spdlog::log(level_for(guild_logged_, 20), "[guild] {}: invites {} to {}", name(), target.name(), guild_->name);
}

void PlayerSession::on_guild_accept(Connection& conn, Clock::time_point now) {
    if (guild_) {
        guild_cancel_pending();
        guild_reply(conn, false, kGuildAcceptType, "You are already in a guild.");
        return;
    }
    if (guild_pending_name_.empty()) {
        guild_reply(conn, false, kGuildAcceptType, "No guild invitation waits for you.");
        return;
    }
    if (now >= guild_pending_expires_) {
        guild_cancel_pending();
        guild_reply(conn, false, kGuildAcceptType, "That invitation has expired.");
        return;
    }
    Guild* g = guild_by_name(guild_pending_name_);
    if (!g) {
        guild_pending_name_.clear();
        guild_pending_inviter_.clear();
        guild_reply(conn, false, kGuildAcceptType, "That guild no longer exists.");
        return;
    }
    if (!guild_invite_of(*g, guild_guid_of(*this))) {
        guild_pending_name_.clear();
        guild_pending_inviter_.clear();
        guild_reply(conn, false, kGuildAcceptType, "That invitation is no longer valid.");
        return;
    }
    if (g->members.size() >= static_cast<size_t>(std::max(1, g->capacity))) {
        guild_reply(conn, false, kGuildAcceptType, "That guild is full.");
        return;
    }
    if (guild_cooldown_until_ > wall_ms()) {
        guild_reply(conn, false, kGuildAcceptType, "You may not join a guild for a while.");
        return;
    }
    guild_add_member(*g, *this, 2, wall_ms());
    if (world_) {
        guild_war_seen_version_ = world_->guild_wars().version();
        guild_war_toast_seq_ = world_->guild_wars().latest_toast_seq();
        guild_war_end_seq_ = world_->guild_wars().latest_end_seq();
        if (!pb_.set_guild_war_alignments(world_->guild_wars().alignments_for_guild(g->id))) {
            spdlog::warn("[guild] {}: failed to set guild war alignments on accept", name());
        }
    }
    guild_save(*g, /*create=*/false);
    guild_reply(conn, true, kGuildAcceptType, name() + " has joined " + g->name + " Guild!");
    guild_refresh_pawn(conn);
    pb_.set_guild_alignment(g->id);
    note_shown_alignment();
    guild_refresh_members(*g, "a member joined");
    spdlog::info("[guild] {}: joined {} ({} member(s))", name(), g->name, g->members.size());
}

void PlayerSession::on_guild_decline(Connection& conn, Clock::time_point now) {
    (void)conn;
    (void)now;
    if (guild_pending_name_.empty()) return;
    spdlog::log(level_for(guild_logged_, 20), "[guild] {}: declined the invitation of {}", name(), guild_shown(guild_pending_name_));
    guild_cancel_pending();
}

void PlayerSession::on_guild_leave(Connection& conn, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_reply(conn, false, kGuildLeaveType, "You are not in a guild.");
        return;
    }
    if (guild_war_declare_pending() || (world_ && world_->guild_war_saving(character_id_))) {
        guild_reply(conn, false, kGuildLeaveType, "A guild war declaration is in progress.");
        return;
    }
    Guild* g = guild_;
    const std::string guild_name = g->name;
    const bool last = g->members.size() <= 1;
    guild_cooldown_until_ = wall_ms() + kGuildCooldownMs;
    guild_save_cooldown(guild_guid_of(*this), guild_cooldown_until_);
    guild_remove_member(*g, guild_guid_of(*this), /*tell=*/true, "a member left the guild");
    if (last) {
        guild_close_wars_on_disband(*g, "an opposing guild disbanded");
        guild_save_disbanded(*g);
        guild_erase(g);
    } else {
        guild_save(*g, /*create=*/false);
    }
    if (!pb_.set_guild_war_alignments({})) {
        spdlog::warn("[guild] {}: failed to clear guild war alignments on leave", name());
    }
    pb_.set_guild_alignment({});
    note_shown_alignment();
    guild_reply(conn, true, kGuildLeaveType, "You left the guild!");
    guild_refresh_pawn(conn);
    spdlog::info("[guild] {}: left {}", name(), guild_name);
}

void PlayerSession::on_guild_kick(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_reply(conn, false, kGuildKickType, "You are not in a guild.");
        return;
    }
    if (!guild_may(*guild_, kGuildPermKick)) {
        guild_reply(conn, false, kGuildKickType, "You do not have permissions to kick players from the guild.");
        return;
    }
    const std::optional<std::array<uint32_t, 4>> kicked = guild_call_guid(rpc, "MemberGuidToKick");
    if (!kicked) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[guild] {}: a ServerKickPlayerFromGuild does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    GuildMemberRow* row = guild_member_of(*guild_, *kicked);
    if (!row) {
        guild_reply(conn, false, kGuildKickType, "That player is not in your guild.");
        return;
    }
    if (row->guid == guild_guid_of(*this)) {
        guild_reply(conn, false, kGuildKickType, "You cannot kick yourself.");
        return;
    }
    if (guild_rank_ != kGuildLeaderRank && row->rank <= guild_rank_) {
        guild_reply(conn, false, kGuildKickType, "You cannot kick a member of your rank or above.");
        return;
    }
    const std::array<uint32_t, 4> guid = row->guid;
    const std::string removed = row->name;
    const std::string guild_name = guild_->name;
    if (PlayerSession* target = guild_session_of(world_, guid)) {
        target->guild_cooldown_until_ = wall_ms() + kGuildCooldownMs;
        target->guild_save_cooldown(guid, target->guild_cooldown_until_);
        if (Connection* target_conn = target->chat_entry_.connection) {
            if (!target->pb_.set_guild_war_alignments({})) {
                spdlog::warn("[guild] {}: failed to clear guild war alignments on kick", target->name());
            }
            target->pb_.set_guild_alignment({});
            target->note_shown_alignment();
            target->receive_chat_line(*target_conn, "You were kicked from the guild!", 124, "Server");
        }
    } else {
        guild_save_cooldown(guid, wall_ms() + kGuildCooldownMs);
    }
    guild_remove_member(*guild_, guid, /*tell=*/true, "a member was kicked");
    if (guild_->members.empty()) {
        guild_close_wars_on_disband(*guild_, "an opposing guild disbanded");
        guild_save_disbanded(*guild_);
        guild_erase(guild_);
        guild_ = nullptr;
        guild_rank_ = -1;
        guild_name_.clear();
        if (!pb_.set_guild_war_alignments({})) {
            spdlog::warn("[guild] {}: failed to clear guild war alignments after empty guild kick", name());
        }
        pb_.set_guild_alignment({});
        guild_refresh_pawn(conn);
        note_shown_alignment();
    } else {
        guild_save(*guild_, /*create=*/false);
    }
    guild_reply(conn, true, kGuildKickType, removed + " was kicked from the guild.");
    spdlog::log(level_for(guild_logged_, 20), "[guild] {}: kicks {} from {}", name(), guild_shown(removed), guild_name);
}

void PlayerSession::on_guild_disband(Connection& conn, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_reply(conn, false, kGuildDisbandType, "You are not in a guild.");
        return;
    }
    if (!guild_may(*guild_, kGuildPermDisband)) {
        guild_reply(conn, false, kGuildDisbandType, "You do not have permissions to demote a player.");   // (the game's own text for this refusal, word for word)
        return;
    }
    if (guild_war_declare_pending() || (world_ && world_->guild_war_saving(character_id_))) {
        guild_reply(conn, false, kGuildDisbandType, "A guild war declaration is in progress.");
        return;
    }
    Guild* g = guild_;
    const std::string guild_name = g->name;
    guild_close_wars_on_disband(*g, "an opposing guild disbanded");
    const std::vector<GuildMemberRow> members = g->members;
    for (const GuildMemberRow& row : members) {
        PlayerSession* member = guild_session_of(world_, row.guid);
        if (!member) {
            guild_save_cooldown(row.guid, wall_ms() + kGuildCooldownMs);
            continue;
        }
        member->guild_ = nullptr;
        member->guild_rank_ = -1;
        member->guild_name_.clear();
        member->guild_level_seen_ = 0;
        member->guild_cooldown_until_ = wall_ms() + kGuildCooldownMs;
        member->guild_save_cooldown(row.guid, member->guild_cooldown_until_);
        if (Connection* member_conn = member->chat_entry_.connection) {
            if (!member->pb_.set_guild_war_alignments({})) {
                spdlog::warn("[guild] {}: failed to clear guild war alignments on disband", member->name());
            }
            member->pb_.set_guild_alignment({});
            member->note_shown_alignment();
            member->guild_refresh_pawn(*member_conn);
            if (member != this) member->receive_chat_line(*member_conn, name() + " disbanded the guild!", 124, "Server");
        }
    }
    g->members.clear();
    if (sink_) {
        svc::Guild out;
        out.id = guild_hex(g->id);
        out.name = g->name;
        out.version = g->version;
        out.capacity = g->capacity;
        out.level = g->level;
        out.level_cap = g->level_cap;
        out.disband = true;
        sink_->save_guild(out);
    }
    guild_erase(g);
    guild_ = nullptr;
    guild_rank_ = -1;
    guild_name_.clear();
    guild_reply(conn, true, kGuildDisbandType, name() + " disbanded the guild!");
    guild_refresh_pawn(conn);
    pb_.set_guild_alignment({});
    note_shown_alignment();
    spdlog::info("[guild] {}: disbanded {} ({} member(s))", name(), guild_name, members.size());
}

void PlayerSession::on_guild_reassign(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_reply(conn, false, kGuildMemberRankType, "You are not in a guild.");
        return;
    }
    if (!guild_may(*guild_, kGuildPermAssignRanks)) {
        // the game has one text for a promotion and one for a demotion: the first member of the request says which this is
        bool demotion = false;
        const repl::Value* asked = rpc.call.decoded ? repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "MemberRanksToUpdate") : nullptr;
        const repl::ArrayValue* asked_list = asked ? asked->get_if<repl::ArrayValue>() : nullptr;
        if (asked_list && !asked_list->elements.empty()) {
            const repl::ElementState& first = asked_list->elements.front();
            std::array<uint32_t, 4> who{};
            bool whole = true;
            for (uint16_t i = 1; i <= 4 && whole; ++i) {
                const auto it = first.values.find(i);
                const auto word = it == first.values.end() ? std::nullopt : repl::rpcf::int_or(&it->second, 0);
                whole = word.has_value();
                if (word) who[i - 1] = static_cast<uint32_t>(*word);
            }
            const auto rank_it = first.values.find(5);
            const auto wanted = rank_it == first.values.end() ? std::nullopt : repl::rpcf::uint_or(&rank_it->second, 0);
            const GuildMemberRow* now_row = whole ? guild_member_of(*guild_, who) : nullptr;
            demotion = now_row && wanted && *wanted > now_row->rank;
        }
        guild_reply(conn, false, kGuildMemberRankType,
                    demotion ? "You do not have permissions to demote a player." : "You do not have permissions to promote a player.");
        return;
    }
    const repl::Value* list_value = rpc.call.decoded ? repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "MemberRanksToUpdate") : nullptr;
    const repl::ArrayValue* list = list_value ? list_value->get_if<repl::ArrayValue>() : nullptr;
    if (!list || list->elements.empty() || list->elements.size() > 64) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[guild] {}: a ServerReassignMemberRanks does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    struct Change {
        GuildMemberRow* row = nullptr;
        int             rank = 0;
    };
    std::vector<Change> changes;
    for (const repl::ElementState& e : list->elements) {
        std::array<uint32_t, 4> guid{};
        for (uint16_t i = 1; i <= 4; ++i) {
            const auto it = e.values.find(i);
            const auto v = it == e.values.end() ? std::nullopt : repl::rpcf::int_or(&it->second, 0);
            if (!v) {
                guild_reply(conn, false, kGuildMemberRankType, "A rank change does not name its member.");
                return;
            }
            guid[i - 1] = static_cast<uint32_t>(*v);
        }
        const auto it = e.values.find(5);
        const auto rank = it == e.values.end() ? std::nullopt : repl::rpcf::uint_or(&it->second, 0);
        if (!rank || *rank > 2) {
            guild_reply(conn, false, kGuildMemberRankType, "A rank change names no rank this guild has.");
            return;
        }
        GuildMemberRow* row = guild_member_of(*guild_, guid);
        if (!row) {
            guild_reply(conn, false, kGuildMemberRankType, "That player is not in your guild.");
            return;
        }
        if (*rank == 0) {
            guild_reply(conn, false, kGuildMemberRankType, "Only the guild's leader can make another member its leader.");
            return;
        }
        if (guild_rank_ != kGuildLeaderRank && (row->rank <= guild_rank_ || static_cast<int>(*rank) <= guild_rank_)) {
            guild_reply(conn, false, kGuildMemberRankType, "You cannot change the rank of a member of your rank or above, nor to one.");
            return;
        }
        changes.push_back({row, static_cast<int>(*rank)});
    }
    for (const Change& c : changes) c.row->rank = static_cast<uint8_t>(c.rank);
    for (const GuildMemberRow& row : guild_->members) {
        if (PlayerSession* member = guild_session_of(world_, row.guid); member && member->guild_ == guild_) member->guild_rank_ = row.rank;
    }
    guild_save(*guild_, /*create=*/false);
    guild_refresh_members(*guild_, "a member's rank changed");
    guild_reply(conn, true, kGuildMemberRankType, changes.size() == 1 ? "The member's rank changed." : "The members' ranks changed.");
    spdlog::log(level_for(guild_logged_, 20), "[guild] {}: changed {} member rank(s) of {}", name(), changes.size(), guild_->name);
}

void PlayerSession::on_guild_assign_leader(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_reply(conn, false, kGuildAssignLeaderType, "You are not in a guild.");
        return;
    }
    if (guild_rank_ != kGuildLeaderRank) {
        guild_reply(conn, false, kGuildAssignLeaderType, "Only the guild's leader can name its next leader.");
        return;
    }
    const std::optional<std::array<uint32_t, 4>> guid = guild_call_guid(rpc, "TargetCharacterGuid");
    if (!guid) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[guild] {}: a ServerAssignGuildLeader does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    GuildMemberRow* row = guild_member_of(*guild_, *guid);
    if (!row || row->guid == guild_guid_of(*this)) {
        guild_reply(conn, false, kGuildAssignLeaderType, "That player is not another member of your guild.");
        return;
    }
    const std::string former = name();
    const std::string next = row->name;
    row->rank = 0;
    if (GuildMemberRow* mine = guild_member_of(*guild_, guild_guid_of(*this))) mine->rank = 1;
    for (const GuildMemberRow& member : guild_->members) {
        if (PlayerSession* s = guild_session_of(world_, member.guid); s && s->guild_ == guild_) s->guild_rank_ = member.rank;
    }
    guild_save(*guild_, /*create=*/false);
    guild_refresh_members(*guild_, "the leader changed");
    guild_reply(conn, true, kGuildAssignLeaderType, former + " has reassigned " + next + " as the " + guild_->ranks[0].name);
    spdlog::info("[guild] {}: made {} the leader of {}", name(), guild_shown(next), guild_->name);
}

void PlayerSession::on_guild_get_data(Connection& conn, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_reply(conn, false, kGuildMembersType, "You are not in a guild.");
        return;
    }
    guild_reply(conn, true, kGuildMembersType, "");   // the state itself is the component's; the call is answered
    guild_refresh_pawn(conn);
}

void PlayerSession::on_guild_update_hierarchy(Connection& conn, Clock::time_point now) {
    (void)now;
    if (!guild_ || !guild_may(*guild_, 1ull << 10)) {   // bManageGuildRanks
        guild_reply(conn, false, kGuildRankHierarchyType, guild_ ? "You do not have permission to manage the guild's ranks." : "You are not in a guild.");
        return;
    }
    guild_reply(conn, false, kGuildRankHierarchyType, "This guild's three ranks are the game's own and cannot be changed.");
}

void PlayerSession::on_guild_message(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        receive_chat_line(conn, "You are not in a guild.", 124, "Server");
        return;
    }
    if (!guild_may(*guild_, kGuildPermWriteChat)) {
        receive_chat_line(conn, "You do not have permission to use guild chat.", 124, "Server");
        return;
    }
    const std::optional<std::string> sent = guild_call_text(rpc, "Message");
    const auto category = rpc.call.decoded ? repl::rpcf::uint_or(repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, "Category"), 0) : std::nullopt;
    if (!sent || !category) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) spdlog::warn("[guild] {}: a ServerSendMessageToGuild does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        return;
    }
    if (group_chat::is_group_line(*category) || group_chat::is_server_only(*category) || *category == 124) {   // (16 to 26, 122 and the server's own line)
        spdlog::log(level_for(guild_logged_, 20), "[guild] {}: a guild line in category {} cannot be another channel's: not sent", name(), *category);
        return;
    }
    const std::string line = *sent;
    if (line.empty() || line.size() > 512 || std::all_of(line.begin(), line.end(), [](unsigned char c) { return std::isspace(c) != 0; })) {
        receive_chat_line(conn, "A guild message cannot be empty or over 512 characters.", 124, "Server");
        return;
    }
    size_t reached = 0;
    for (const GuildMemberRow& row : guild_->members) {
        if (row.rank >= guild_->ranks.size() || (guild_->ranks[row.rank].permissions & kGuildPermReadChat) == 0) continue;
        PlayerSession* member = guild_session_of(world_, row.guid);
        if (!member || member->guild_ != guild_) continue;   // (an offline member has no connection: the chat is not saved for it)
        Connection* member_conn = member->chat_entry_.connection;
        if (!member_conn) continue;
        if (member->receive_chat_line(*member_conn, line, static_cast<int>(*category), name())) ++reached;
    }
    spdlog::log(level_for(guild_logged_, 20), "[guild] {}: guild chat reached {} member(s)", name(), reached);
}

void PlayerSession::guild_reply(Connection& conn, bool ok, uint64_t request_type, const std::string& message) {
    queue(ok ? "ClientGuildRequestSucceeded" : "ClientGuildRequestFailed",
          [ok, request_type, message](bootstrap::PlayerBootstrap& pb) { return pb.guild_reply(ok, request_type, message); }, conn, /*must_build=*/true);
}

void PlayerSession::guild_report_error(Connection& conn, uint8_t guild_error) {
    queue("ClientReportGuildError", [guild_error](bootstrap::PlayerBootstrap& pb) { return pb.report_guild_error(guild_error); }, conn, /*must_build=*/true);
}

void PlayerSession::guild_drain_war_toasts(Connection& conn) {
    if (!world_ || !guild_) return;
    uint64_t next_seq = guild_war_toast_seq_;
    const auto events = world_->guild_wars().toast_events_since(guild_->id, guild_war_toast_seq_, next_seq);
    guild_war_toast_seq_ = next_seq;
    for (const world::WarToastEvent& ev : events) {
        repl::WarToastData toast;
        toast.war = ev.war.to_lightweight();
        toast.toast_type = ev.toast_type;
        toast.declaring_org_name = ev.war.declaring_guild_name;
        toast.target_org_name = ev.war.target_guild_name;
        queue("ClientShowWarToast", [toast](bootstrap::PlayerBootstrap& pb) { return pb.show_war_toast(toast); }, conn, /*must_build=*/true);
    }
}

void PlayerSession::guild_drain_war_ends(Connection& conn) {
    if (!world_ || !guild_) return;
    uint64_t next_seq = guild_war_end_seq_;
    const auto events = world_->guild_wars().end_events_since(guild_->id, guild_war_end_seq_, next_seq);
    guild_war_end_seq_ = next_seq;
    for (const world::WarEndEvent& ev : events) {
        const repl::NotifyWarEndData payload = ev.war.to_notify_end();
        queue("ClientNotifyWarEnd", [payload](bootstrap::PlayerBootstrap& pb) { return pb.notify_war_end(payload); }, conn, /*must_build=*/true);
    }
}

void PlayerSession::guild_close_wars_on_disband(Guild& g, const char* why) {
    if (!world_) return;
    const auto prior_wars = world_->guild_wars().active_wars_for_guild(g.id);
    std::vector<std::array<uint32_t, 4>> opponents;
    for (const world::GuildWar& w : prior_wars) {
        const auto opp = (w.declaring_guild_guid == g.id) ? w.target_guild_guid : w.declaring_guild_guid;
        if (std::find(opponents.begin(), opponents.end(), opp) == opponents.end()) opponents.push_back(opp);
    }
    if (world_->guild_wars().end_wars_for_guild(g.id, guild_war_now_sec())) {
        guild_push_war_updates(g, why);
        if (guild_ != &g) {
            if (Connection* c = chat_entry_.connection; c && !finished_ && !failed_) {
                uint64_t next_seq = guild_war_end_seq_;
                const auto events = world_->guild_wars().end_events_since(g.id, guild_war_end_seq_, next_seq);
                guild_war_end_seq_ = next_seq;
                for (const world::WarEndEvent& ev : events) {
                    const repl::NotifyWarEndData payload = ev.war.to_notify_end();
                    queue("ClientNotifyWarEnd", [payload](bootstrap::PlayerBootstrap& pb) { return pb.notify_war_end(payload); }, *c, /*must_build=*/true);
                }
            }
        }
        for (const auto& opp : opponents) {
            if (Guild* og = guild_by_id(opp); og && og != &g) guild_push_war_updates(*og, why);
        }
    }
}

void PlayerSession::guild_push_war_updates(Guild& g, const char* why) {
    if (!world_) return;
    const uint64_t ver = world_->guild_wars().version();
    const auto aligns = world_->guild_wars().alignments_for_guild(g.id);
    for (const GuildMemberRow& row : g.members) {
        PlayerSession* member = guild_session_of(world_, row.guid);
        if (!member || member->guild_ != &g || member->finished_ || member->failed_) continue;
        if (!member->pb_.set_guild_war_alignments(aligns)) {
            spdlog::warn("[guild] {}: failed to update guild war alignments on pawn ({})", member->name(), why);
            continue;
        }
        member->guild_war_seen_version_ = ver;
        member->note_shown_alignment();
        Connection* conn = member->chat_entry_.connection;
        if (!conn) continue;
        member->guild_refresh_pawn(*conn);
        member->guild_drain_war_toasts(*conn);
        member->guild_drain_war_ends(*conn);
    }
}

void PlayerSession::on_guild_war_scroll_used(Connection& conn, int64_t war_record_v2_id, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_report_error(conn, repl::guild_error::kNotInAGuild);
        guild_reply(conn, false, kGuildDeclareWarType, "You are not in a guild.");
        return;
    }
    if (!guild_may(*guild_, kGuildPermDeclareWar)) {
        guild_reply(conn, false, kGuildDeclareWarType, "You do not have permission to declare guild wars.");
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        return;
    }
    if (!world_ || !world_->guild_wars().supported_war(war_record_v2_id)) {
        guild_reply(conn, false, kGuildDeclareWarType, "That guild war type is not supported.");
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        return;
    }
    if (!room_for(1)) return;
    ++uses_applied_;
    ++items_applied_;
    queue("ClientOpenGuildWarPanel", [war_record_v2_id](bootstrap::PlayerBootstrap& pb) { return pb.open_guild_war_panel(war_record_v2_id); },
          conn, /*must_build=*/true);
    spdlog::log(level_for(use_logged_), "[guild] {}: guild war declaration scroll opened panel for war {}", name(), war_record_v2_id);
}

void PlayerSession::on_guild_get_guilds_list(Connection& conn, Clock::time_point now) {
    (void)now;
    if (!guild_) {
        guild_report_error(conn, repl::guild_error::kNotInAGuild);
        guild_reply(conn, false, kGuildListType, "You are not in a guild.");
        return;
    }
    std::vector<repl::GuildNameGuidPair> pairs;
    for (const auto& g : guild_book()) {
        if (!g || g->members.empty()) continue;
        repl::GuildNameGuidPair pair;
        pair.guild_name = g->name;
        pair.guild_guid = repl::GuidValue{g->id[0], g->id[1], g->id[2], g->id[3]};
        pairs.push_back(std::move(pair));
    }
    queue("ClientGetUpdatedGuildsList", [pairs](bootstrap::PlayerBootstrap& pb) { return pb.updated_guilds_list(pairs); }, conn, /*must_build=*/true);
}

void PlayerSession::on_guild_declare_war(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    const auto call = repl::parse_declare_war(rpc.call);
    if (!call) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[guild] {}: a ServerDeclareWar does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    if (!guild_) {
        guild_report_error(conn, repl::guild_error::kNotInAGuild);
        guild_reply(conn, false, kGuildDeclareWarType, "You are not in a guild.");
        return;
    }
    if (!guild_may(*guild_, kGuildPermDeclareWar)) {
        guild_reply(conn, false, kGuildDeclareWarType, "You do not have permission to declare guild wars.");
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        return;
    }
    const world::SupportedWarRule* rule = world_ ? world_->guild_wars().supported_war(call->war_record_id) : nullptr;
    if (!rule) {
        guild_reply(conn, false, kGuildDeclareWarType, "That guild war type is not supported.");
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        return;
    }
    const std::array<uint32_t, 4> target_id{call->target_guild_guid.a, call->target_guild_guid.b, call->target_guild_guid.c, call->target_guild_guid.d};
    Guild* target = guild_by_id(target_id);
    if (!target || target->members.empty()) {
        guild_report_error(conn, repl::guild_error::kGuildDoesNotExist);
        guild_reply(conn, false, kGuildDeclareWarType, "Target guild does not exist.");
        return;
    }
    if (target == guild_) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, "You cannot declare war on your own guild.");
        return;
    }
    if (world_->guild_wars().has_active_war_between(guild_->id, target->id)) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, "You are already at war with that guild.");
        return;
    }
    if (world_->guild_wars().active_war_count(guild_->id) >= world::kMaxConcurrentGuildWars) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, "Your guild has reached the maximum number of active wars.");
        return;
    }
    if (world_->guild_wars().active_war_count(target->id) >= world::kMaxConcurrentGuildWars) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, "Target guild has reached the maximum number of active wars.");
        return;
    }
    const int64_t now_sec = guild_war_now_sec();
    std::vector<int64_t> pruned = world_->guild_wars().charges_for_guild(guild_->id, now_sec, &guild_->war_charges_cooldown);
    guild_->war_charges_cooldown = pruned;
    if (pruned.size() >= static_cast<size_t>(std::max<int32_t>(0, world_->guild_wars().max_charges()))) {
        guild_report_error(conn, repl::guild_error::kDeclaringOrgOnCooldown);
        guild_reply(conn, false, kGuildDeclareWarType, "Your guild has no war declaration charges remaining.");
        return;
    }
    if (bags_commit_pending() || world_bags_saving()) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, bags_committing_reason());
        return;
    }
    if (!mail_claim_in_flight_.empty() || world_->mail_claim_open(character_id_) ||
        !market_pending_.empty() || !market_queue_.empty() || world_->market_saving(character_id_) ||
        node_bags_in_flight() || world_->login_pending(character_id_)) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, "Another inventory save is in progress. Try again in a moment.");
        return;
    }
    const content::ContentDb* db = world_->content();
    const std::optional<svc::InventoryItem> scroll = db ? guild_war_scroll(*this, *db, call->war_record_id) : std::nullopt;
    if (!scroll) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, "You need a guild war declaration scroll to declare war.");
        return;
    }
    if (sink_ && sink_->keeps_guild_wars()) {
        GuildWarJobs* gwj = world_->guild_war_jobs();
        if (!gwj) {
            guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
            guild_reply(conn, false, kGuildDeclareWarType, "Guild war service is unavailable.");
            return;
        }
        items::Inventory after_inv = inventory_;
        const items::Outcome check_paid = after_inv.consume(scroll->container, scroll->slot, scroll->instance_guid, 1);
        if (!check_paid.ok) {
            guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
            guild_reply(conn, false, kGuildDeclareWarType, check_paid.refusal);
            return;
        }
        const bool save_effects = effects_unsaved() || effects_to_settle();
        const bool save_before = inventory_changed_ || inventory_dirty_ || guild_war_bag_held_ || save_effects;
        if (inventory_dirty_ || inventory_changed_) {
            hand_over_inventory("flush before guild war declare", /*periodic=*/false);
        }
        svc::DeclareGuildWarRequest req;
        req.character_id = character_id_;
        req.war = world_->guild_wars().build_declare_record(*rule, guild_->id, guild_->name, target->id, target->name, now_sec);
        req.consumed_at_ms = now_sec * 1000;
        req.charge_recovery_ms = world_->guild_wars().charge_recovery_sec() * 1000;
        req.max_charges = world_->guild_wars().max_charges();
        req.max_active_wars = static_cast<int32_t>(world::kMaxConcurrentGuildWars);
        req.update_inventory = true;
        req.bags = capture_crate_bags(after_inv, save_effects);
        const bool effects_non_empty = save_effects && !req.bags.effects.empty();

        PendingWarDeclare pending;
        pending.target_guild_guid = target->id;
        pending.war_record_id = call->war_record_id;
        pending.scroll_item = *scroll;
        pending.consumed_at_sec = now_sec;
        pending.before_bags = capture_crate_bags(inventory_, /*with_effects=*/true);
        pending.save_before_on_refusal = save_before;
        pending.saved_effects = save_effects;
        pending.saved_effects_non_empty = effects_non_empty;

        const uint64_t ticket = gwj->submit_declare(std::move(req));
        if (ticket == 0) {
            guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
            guild_reply(conn, false, kGuildDeclareWarType, "A login of this character is waiting. Try again in a moment.");
            return;
        }
        pending.ticket = ticket;
        guild_war_declare_ = std::move(pending);
        return;
    }
    const items::Outcome paid = inventory_.consume(scroll->container, scroll->slot, scroll->instance_guid, 1);
    if (!paid.ok) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildDeclareWarType, paid.refusal);
        return;
    }
    apply_outcome(conn, paid, "a guild war declaration scroll is used", /*with_toasts=*/true);
    pruned.push_back(now_sec);
    guild_->war_charges_cooldown = std::move(pruned);
    world_->guild_wars().declare_war(*rule, guild_->id, guild_->name, target->id, target->name, now_sec);
    guild_reply(conn, true, kGuildDeclareWarType, "War declared against " + target->name + "!");
    guild_push_war_updates(*guild_, "guild war declared");
    guild_push_war_updates(*target, "guild war declared");
    spdlog::info("[guild] {}: {} declared war on {} (record {})", name(), guild_->name, target->name, call->war_record_id);
}

void PlayerSession::on_guild_war_declare_completed(uint64_t ticket,
                                                   const svc::DeclareGuildWarRequest& req,
                                                   const svc::DeclareGuildWarResult& res,
                                                   bool undecided) {
    if (!guild_war_declare_ || guild_war_declare_->ticket != ticket) return;
    const PendingWarDeclare pending = std::move(*guild_war_declare_);
    guild_war_declare_.reset();
    Connection* conn = chat_entry_.connection;
    if (undecided) {
        guild_war_undecided_ = true;
        guild_war_bag_held_ = false;
        if (conn && !finished_ && !failed_) {
            guild_report_error(*conn, repl::guild_error::kInvalidGuildWarDeclaration);
            guild_reply(*conn, false, kGuildDeclareWarType,
                        res.reason.empty() ? std::string("Guild war service did not confirm declaration.") : res.reason);
        }
        fail("guild war declaration status is undecided");
        return;
    }
    if (res.status != svc::CallStatus::Ok) {
        const bool need_save = guild_war_bag_held_ || pending.save_before_on_refusal || inventory_dirty_ ||
                               inventory_changed_ || effects_unsaved() || effects_to_settle();
        guild_war_bag_held_ = false;
        if (conn && !finished_ && !failed_) {
            uint8_t err_code = repl::guild_error::kInvalidGuildWarDeclaration;
            if (res.refusal == svc::DeclareGuildWarRefusal::ChargesExhausted) {
                err_code = repl::guild_error::kDeclaringOrgOnCooldown;
            }
            guild_report_error(*conn, err_code);
            guild_reply(*conn, false, kGuildDeclareWarType,
                        res.reason.empty() ? std::string("Guild war declaration refused.") : res.reason);
        }
        if (need_save) hand_over_inventory("guild war declaration refused", /*periodic=*/false);
        return;
    }

    const bool drifted = guild_war_bag_held_ || bags_drifted_since(pending.before_bags);
    guild_war_bag_held_ = false;
    const items::Outcome paid = inventory_.consume(pending.scroll_item.container, pending.scroll_item.slot,
                                                   pending.scroll_item.instance_guid, 1);
    if (paid.ok && conn && !finished_ && !failed_) {
        apply_outcome(*conn, paid, "a guild war declaration scroll is used", /*with_toasts=*/true);
    }
    if (paid.ok) {
        if (!drifted) {
            inventory_dirty_ = false;
            inventory_changed_ = false;
        } else {
            inventory_dirty_ = true;
            inventory_changed_ = true;
        }
        if (pending.saved_effects) {
            if (pipeline_ && effects_restored_) effects_saved_sig_ = pipeline_->kept_signature();
            if (pending.saved_effects_non_empty) effects_stored_ = true;
        }
        if (drifted) hand_over_inventory("post-guild-war declare bag update", /*periodic=*/false);
    }
    if (world_) {
        const world::GuildWar war = world_->guild_wars().install_committed_war(res.war, pending.consumed_at_sec);
        Guild* decl = guild_by_id(war.declaring_guild_guid);
        Guild* tgt = guild_by_id(war.target_guild_guid);
        if (decl) {
            decl->war_charges_cooldown = world_->guild_wars().charges_for_guild(decl->id, std::max(pending.consumed_at_sec, guild_war_now_sec()));
        }
        if (!decl || !tgt) {
            const auto missing = decl ? war.target_guild_guid : war.declaring_guild_guid;
            world_->guild_wars().end_wars_for_guild(missing, guild_war_now_sec());
            if (decl) guild_push_war_updates(*decl, "opposing guild disbanded during war declaration");
            if (tgt) guild_push_war_updates(*tgt, "declaring guild disbanded during war declaration");
            spdlog::warn("[guild] {}: guild disbanded while war {} commit completed; closed with OrgDisbanded", name(), req.war.war_guid);
            return;
        }
        if (conn && !finished_ && !failed_) {
            guild_reply(*conn, true, kGuildDeclareWarType, "War declared against " + war.target_guild_name + "!");
        }
        guild_push_war_updates(*decl, "guild war declared");
        guild_push_war_updates(*tgt, "guild war declared");
        spdlog::info("[guild] {}: {} declared war on {} (war {})", name(), req.war.declaring_guild_name,
                     req.war.target_guild_name, req.war.war_guid);
    }
}

void PlayerSession::on_guild_surrender_war(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto call = repl::parse_surrender_war(rpc.call);
    if (!call) {
        if (++guild_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[guild] {}: a ServerSurrenderWar does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        return;
    }
    if (call->war_type != static_cast<uint8_t>(repl::WarType::Guild)) {
        guild_report_error(conn, repl::guild_error::kInvalidGuildWarDeclaration);
        guild_reply(conn, false, kGuildFinishWarType, "Only guild wars can be surrendered here.");
        return;
    }
    const std::array<uint32_t, 4> wid{call->war_guid.a, call->war_guid.b, call->war_guid.c, call->war_guid.d};
    handle_surrender_war(conn, wid, {}, /*from_chat=*/false, now);
}

bool PlayerSession::try_surrender_war_command(Connection& conn, const std::string& raw, Clock::time_point now) {
    auto trim_ascii = [](std::string_view sv) -> std::string_view {
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) sv.remove_prefix(1);
        while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) sv.remove_suffix(1);
        return sv;
    };
    std::string_view rest = trim_ascii(raw);
    if (!rest.empty() && rest.front() == '/') rest.remove_prefix(1);
    constexpr std::string_view kCmd = "surrenderwar";
    if (rest.size() < kCmd.size()) return false;
    for (size_t i = 0; i < kCmd.size(); ++i) {
        if (static_cast<char>(std::tolower(static_cast<unsigned char>(rest[i]))) != kCmd[i]) return false;
    }
    const std::string_view tail = rest.substr(kCmd.size());
    std::string selector;
    if (!tail.empty()) {
        if (std::isspace(static_cast<unsigned char>(tail.front()))) {
            selector = std::string(trim_ascii(tail));
        } else {
            for (const char ch : tail) {
                if (!std::isdigit(static_cast<unsigned char>(ch))) return false;
            }
            selector = std::string(tail);
        }
    }
    surrender_war_from_chat(conn, selector, now);
    return true;
}

void PlayerSession::surrender_war_from_chat(Connection& conn, const std::string& arg, Clock::time_point now) {
    handle_surrender_war(conn, std::nullopt, arg, /*from_chat=*/true, now);
}

void PlayerSession::handle_surrender_war(Connection& conn,
                                         const std::optional<std::array<uint32_t, 4>>& war_guid,
                                         const std::string& selector,
                                         bool from_chat,
                                         Clock::time_point now) {
    (void)now;
    auto deny = [&](uint8_t err_code, const std::string& msg) {
        guild_report_error(conn, err_code);
        guild_reply(conn, false, kGuildFinishWarType, msg);
        if (from_chat) receive_chat_line(conn, msg, 124, "Server");
    };
    if (!guild_ || !world_) {
        deny(repl::guild_error::kNotInAGuild, "You are not in a guild.");
        return;
    }
    if (!guild_may(*guild_, kGuildPermDeclareWar)) {
        deny(repl::guild_error::kInvalidGuildWarDeclaration, "You do not have permission to surrender guild wars.");
        return;
    }

    std::array<uint32_t, 4> target_war_guid{};
    if (war_guid) {
        target_war_guid = *war_guid;
    } else {
        const auto wars = world_->guild_wars().active_wars_for_guild(guild_->id);
        std::vector<world::GuildWar> candidates;
        for (const auto& w : wars) {
            if (w.current_phase >= 1 && w.flagged) candidates.push_back(w);
        }
        if (candidates.empty()) {
            deny(repl::guild_error::kInvalidGuildWarDeclaration,
                 wars.empty() ? "Your guild has no active war." : "Cannot surrender a guild war during the preparation phase.");
            return;
        }
        if (selector.empty()) {
            if (candidates.size() > 1) {
                std::string msg = "Multiple active wars; specify /surrenderwar1.." + std::to_string(candidates.size()) +
                                  " or /surrenderwar <1.." + std::to_string(candidates.size()) + " or opponent guild>: ";
                for (size_t i = 0; i < candidates.size(); ++i) {
                    const std::string& opp = candidates[i].declaring_guild_guid == guild_->id ? candidates[i].target_guild_name : candidates[i].declaring_guild_name;
                    if (i > 0) msg += ", ";
                    msg += std::to_string(i + 1) + ") " + opp;
                }
                deny(repl::guild_error::kInvalidGuildWarDeclaration, msg);
                return;
            }
            target_war_guid = candidates.front().war_guid;
        } else {
            char* end = nullptr;
            const long idx = std::strtol(selector.c_str(), &end, 10);
            if (end != selector.c_str() && *end == '\0' && idx >= 1 && static_cast<size_t>(idx) <= candidates.size()) {
                target_war_guid = candidates[static_cast<size_t>(idx - 1)].war_guid;
            } else {
                auto lower = [](const std::string& s) {
                    std::string out = s;
                    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    return out;
                };
                const std::string want = lower(selector);
                size_t matches = 0;
                for (const auto& w : candidates) {
                    const std::string opp = w.declaring_guild_guid == guild_->id ? w.target_guild_name : w.declaring_guild_name;
                    const std::string opp_l = lower(opp);
                    if (opp_l == want) {
                        target_war_guid = w.war_guid;
                        matches = 1;
                        break;
                    }
                    if (opp_l.rfind(want, 0) == 0) {
                        target_war_guid = w.war_guid;
                        ++matches;
                    }
                }
                if (matches != 1) {
                    deny(repl::guild_error::kInvalidGuildWarDeclaration, "No matching active guild war found for '" + selector + "'.");
                    return;
                }
            }
        }
    }

    std::string why;
    if (!world_->guild_wars().surrender_war(target_war_guid, guild_->id, guild_war_now_sec(), &why)) {
        deny(repl::guild_error::kInvalidGuildWarDeclaration, why.empty() ? "Cannot surrender that guild war." : why);
        return;
    }
    const world::GuildWar* ended = world_->guild_wars().find_war(target_war_guid);
    if (from_chat) receive_chat_line(conn, "Your guild has surrendered the war.", 124, "Server");
    guild_reply(conn, true, kGuildFinishWarType, "Surrendered the guild war.");
    if (ended) {
        if (Guild* decl = guild_by_id(ended->declaring_guild_guid)) guild_push_war_updates(*decl, "guild war surrendered");
        if (Guild* tgt = guild_by_id(ended->target_guild_guid)) guild_push_war_updates(*tgt, "guild war surrendered");
    } else {
        guild_push_war_updates(*guild_, "guild war surrendered");
    }
}

bool PlayerSession::guild_war_defers_hand_over(const char* why, bool periodic) {
    (void)why;
    (void)periodic;
    if (guild_war_undecided_) return true;
    if (guild_war_declare_pending()) {
        guild_war_bag_held_ = true;
        inventory_dirty_ = true;
        return true;
    }
    return false;
}

void PlayerSession::leave_guild_wars(const char* why) {
    (void)why;
    guild_war_query_tickets_.clear();
    if (guild_war_declare_.has_value()) {
        PendingWarDeclare op = std::move(*guild_war_declare_);
        guild_war_declare_.reset();
        guild_war_left_in_flight_ = true;
        if (world_) {
            PlayerWorld::OrphanWarDeclare orphan;
            orphan.ticket = op.ticket;
            orphan.character_id = character_id_;
            orphan.before_bags = std::move(op.before_bags);
            orphan.save_before_on_refusal = op.save_before_on_refusal || guild_war_bag_held_;
            world_->adopt_orphan_war_declare(std::move(orphan));
        }
    }
}

PlayerSession* PlayerSession::war_find_online_by_actor(uint64_t actor_id) const {
    if (!world_ || actor_id == 0) return nullptr;
    for (ChatEntry* e : ChatEntry::in_world(world_)) {
        if (!e || !e->self || e->self->finished_ || e->self->failed_) continue;
        if (e->self->combat_side_ && e->self->pb_.setup().guids.pawn.ObjectId == actor_id) return e->self;
    }
    return nullptr;
}

void PlayerSession::war_on_harmful_hit(const combat::IncomingHit& h, int64_t hp_damage, Clock::time_point now) {
    (void)now;
    if (!h.from_player || h.instigator == 0 || !combat_side_ || h.instigator == pb_.setup().guids.pawn.ObjectId) return;
    if (duel_book_ && duel_book_->partner_pawn(pb_.setup().character_guid) == h.instigator) return;
    if ((h.flags & stats::kHitMiss) != 0 || !world_ || !guild_) return;
    bool has_hp_harm = hp_damage > 0;
    if (!has_hp_harm) {
        for (const combat::ResolvedMod& m : h.mods) {
            if (m.stat_guid == content::kGuidHealth && m.value < 0) {
                has_hp_harm = true;
                break;
            }
        }
    }
    if (!has_hp_harm) return;
    PlayerSession* atk = war_find_online_by_actor(h.instigator);
    if (!atk || !atk->guild_ || atk->guild_->id == guild_->id) return;
    if (!world_->guild_wars().are_guilds_at_war_flagged(atk->guild_->id, guild_->id)) return;
    const std::string atk_cid = guild_hex(guild_guid_of(*atk));
    const std::string vic_cid = guild_hex(guild_guid_of(*this));
    last_war_blow_ = LastWarBlow{h.instigator, atk_cid, atk->name(), atk->guild_->id};
    world_->guild_wars().record_damage(atk->guild_->id, atk_cid, atk->name(),
                                       guild_->id, vic_cid, name(), hp_damage, guild_war_now_sec());
}

void PlayerSession::war_on_player_died(Connection& conn, uint64_t killer_actor_id, Clock::time_point now) {
    (void)conn;
    (void)now;
    const LastWarBlow saved_blow = last_war_blow_;
    last_war_blow_ = {};
    if (killer_actor_id == 0 || !world_ || !guild_) return;
    std::array<uint32_t, 4> killer_gid{};
    std::string killer_cid;
    std::string killer_name;
    if (PlayerSession* killer = war_find_online_by_actor(killer_actor_id); killer && killer->guild_) {
        killer_gid = killer->guild_->id;
        killer_cid = guild_hex(guild_guid_of(*killer));
        killer_name = killer->name();
    } else if (saved_blow.actor_id == killer_actor_id && !saved_blow.character_id.empty()) {
        killer_gid = saved_blow.guild_id;
        killer_cid = saved_blow.character_id;
        killer_name = saved_blow.character_name;
    } else {
        return;
    }
    if (killer_gid == guild_->id) return;
    bool war_ended = false;
    const std::string vic_cid = guild_hex(guild_guid_of(*this));
    if (!world_->guild_wars().record_kill(killer_gid, killer_cid, killer_name,
                                          guild_->id, vic_cid, name(), guild_war_now_sec(), &war_ended)) {
        return;
    }
    if (Guild* killer_g = guild_by_id(killer_gid)) guild_push_war_updates(*killer_g, war_ended ? "guild war ended" : "guild war kill");
    guild_push_war_updates(*guild_, war_ended ? "guild war ended" : "guild war death");
}

void PlayerSession::war_on_healed_ally(uint64_t target_actor_id, int64_t healed_hp) {
    if (healed_hp <= 0 || !world_ || !guild_) return;
    PlayerSession* target = war_find_online_by_actor(target_actor_id);
    if (!target || !target->guild_ || target->guild_->id != guild_->id) return;
    world_->guild_wars().record_healing(guild_->id, guild_hex(guild_guid_of(*this)), name(),
                                        guild_hex(guild_guid_of(*target)), healed_hp, guild_war_now_sec());
}

std::optional<std::array<uint32_t, 4>> PlayerSession::guild_id_by_name(const std::string& name) {
    if (Guild* g = guild_by_name(name)) return g->id;
    return std::nullopt;
}

std::string PlayerSession::guild_name_by_id(const std::array<uint32_t, 4>& id) {
    if (Guild* g = guild_by_id(id)) return g->name;
    return {};
}

void PlayerSession::guild_sync_war_updates(const PlayerWorld* world,
                                           const std::array<uint32_t, 4>& guild_guid,
                                           const char* why) {
    if (!world) return;
    Guild* g = guild_by_id(guild_guid);
    if (!g) return;
    const uint64_t ver = world->guild_wars().version();
    const auto aligns = world->guild_wars().alignments_for_guild(g->id);
    for (const GuildMemberRow& row : g->members) {
        PlayerSession* member = guild_session_of(world, row.guid);
        if (!member || member->guild_ != g || member->finished_ || member->failed_) continue;
        if (!member->pb_.set_guild_war_alignments(aligns)) {
            spdlog::warn("[guild] {}: failed to update guild war alignments on pawn ({})", member->name(), why ? why : "");
            continue;
        }
        member->guild_war_seen_version_ = ver;
        member->note_shown_alignment();
        Connection* conn = member->chat_entry_.connection;
        if (!conn) continue;
        member->guild_refresh_pawn(*conn);
        member->guild_drain_war_toasts(*conn);
        member->guild_drain_war_ends(*conn);
    }
}

void PlayerSession::guild_sync_war_charges(const PlayerWorld* world,
                                           const std::optional<std::array<uint32_t, 4>>& guild_guid,
                                           int64_t now_sec,
                                           const char* why) {
    if (!world) return;
    auto sync_one = [&](Guild& g) {
        g.war_charges_cooldown = world->guild_wars().charges_for_guild(g.id, now_sec);
        for (const GuildMemberRow& row : g.members) {
            PlayerSession* member = guild_session_of(world, row.guid);
            if (!member || member->guild_ != &g || member->finished_ || member->failed_) continue;
            Connection* conn = member->chat_entry_.connection;
            if (!conn) continue;
            member->guild_refresh_pawn(*conn);
        }
        spdlog::debug("[guild] synced war charges for {} ({} active charge(s), {})",
                      g.name, g.war_charges_cooldown.size(), why ? why : "");
    };
    if (guild_guid) {
        if (Guild* g = guild_by_id(*guild_guid)) sync_one(*g);
        return;
    }
    for (const auto& g : guild_book()) {
        if (g) sync_one(*g);
    }
}

void PlayerWorld::drain_guild_war_completions() const {
    GuildWarJobs* gwj = guild_war_jobs();
    if (!gwj) return;
    GuildWarCompletedOutcomes completed = gwj->drain_completed();

    auto apply_declare = [&](GuildWarDeclareOutcome d) {
        std::optional<OrphanWarDeclare> orphan;
        if (const auto oit = orphan_war_declares_.find(d.ticket); oit != orphan_war_declares_.end()) {
            orphan = std::move(oit->second);
            orphan_war_declares_.erase(oit);
        }
        PlayerSession* found = nullptr;
        for (PlayerSession::ChatEntry* e : PlayerSession::ChatEntry::in_world(this)) {
            if (e && e->self && !e->self->finished_ && !e->self->failed_ && e->self->character_id() == d.request.character_id) {
                found = e->self;
                break;
            }
        }
        if (found && found->matches_war_declare_ticket(d.ticket)) {
            found->on_guild_war_declare_completed(d.ticket, d.request, d.result, d.undecided);
        } else {
            if (d.result.status == svc::CallStatus::Ok) {
                const int64_t consumed_sec = d.request.consumed_at_ms / 1000;
                const world::GuildWar war = guild_wars_.install_committed_war(d.result.war, consumed_sec);
                PlayerSession::Guild* decl = guild_by_id(war.declaring_guild_guid);
                PlayerSession::Guild* tgt = guild_by_id(war.target_guild_guid);
                if (decl) {
                    decl->war_charges_cooldown = guild_wars_.charges_for_guild(decl->id, std::max(consumed_sec, wall_now_ms() / 1000));
                }
                if (!decl || !tgt) {
                    const auto missing = decl ? war.target_guild_guid : war.declaring_guild_guid;
                    guild_wars_.end_wars_for_guild(missing, wall_now_ms() / 1000);
                    if (decl) PlayerSession::guild_sync_war_updates(this, decl->id, "opposing guild disbanded during war declaration");
                    if (tgt) PlayerSession::guild_sync_war_updates(this, tgt->id, "declaring guild disbanded during war declaration");
                } else {
                    PlayerSession::guild_sync_war_updates(this, decl->id, "guild war declared");
                    PlayerSession::guild_sync_war_updates(this, tgt->id, "guild war declared");
                }
            } else if (!d.undecided && orphan && orphan->save_before_on_refusal && sink_) {
                sink_->save_inventory(d.request.character_id,
                                      std::move(orphan->before_bags.items),
                                      std::move(orphan->before_bags.wallet),
                                      std::move(orphan->before_bags.jobs),
                                      std::move(orphan->before_bags.known_recipes),
                                      std::move(orphan->before_bags.warehouse),
                                      std::move(orphan->before_bags.effects));
            }
        }
        gwj->acknowledge_declare(d.ticket);
    };

    auto apply_charge_removal = [&](GuildWarRemoveChargesOutcome c) {
        if (c.result.status == svc::CallStatus::Ok) {
            const int64_t now_sec = wall_now_ms() / 1000;
            guild_wars_.apply_db_remaining_charges(c.request.guild_id, c.result.remaining_charges, now_sec);
            std::optional<std::array<uint32_t, 4>> target_guid;
            if (!c.request.guild_id.empty()) {
                target_guid = bootstrap::character_guid_words(c.request.guild_id);
            }
            PlayerSession::guild_sync_war_charges(this, target_guid, now_sec, "guild war charges removed");
        }
        if (c.admin_request) {
            admin_war_charge_results_[c.ticket] = std::move(c);
        }
    };

    // Replay DeclareGuildWar and RemoveGuildWarCharges in exact FIFO worker execution order so a
    // charge reset that finished before a declaration in the same tick batch never overwrites the
    // newly committed charge in RAM or client GuildData.
    size_t di = 0, ci = 0;
    while (di < completed.declares.size() || ci < completed.charge_removals.size()) {
        const bool take_declare =
            di < completed.declares.size() &&
            (ci >= completed.charge_removals.size() ||
             completed.declares[di].exec_seq < completed.charge_removals[ci].exec_seq);
        if (take_declare) {
            apply_declare(std::move(completed.declares[di++]));
        } else {
            apply_charge_removal(std::move(completed.charge_removals[ci++]));
        }
    }

    auto find_live_by_player_id = [this](uint64_t pid) -> PlayerSession* {
        if (pid == 0) return nullptr;
        for (PlayerSession::ChatEntry* e : PlayerSession::ChatEntry::in_world(this)) {
            if (!e || !e->self || e->self->finished_ || e->self->failed_ || !e->self->chat_entry_.connection) continue;
            if (static_cast<uint64_t>(e->self->pb_.setup().player_id) == pid) return e->self;
        }
        return nullptr;
    };

    for (GuildWarHistoryOutcome h : completed.histories) {
        if (h.player_id == 0) {
            admin_war_history_results_[h.ticket] = std::move(h);
        } else if (PlayerSession* s = find_live_by_player_id(h.player_id); s && s->consume_war_query_ticket(h.ticket)) {
            s->on_guild_war_history_result(h);
        }
    }
    for (const GuildWarPlayerStatsOutcome& ps : completed.player_stats) {
        if (PlayerSession* s = find_live_by_player_id(ps.player_id); s && s->consume_war_query_ticket(ps.ticket)) {
            s->on_guild_war_player_stats_result(ps);
        }
    }
    for (const GuildWarOrgStatsOutcome& os : completed.org_stats) {
        if (PlayerSession* s = find_live_by_player_id(os.player_id); s && s->consume_war_query_ticket(os.ticket)) {
            s->on_guild_war_org_stats_result(os);
        }
    }
}

void PlayerSession::on_guild_get_active_wars(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    const auto wt = repl::parse_get_active_wars(rpc.call);
    if (!wt) return;
    if (!guild_war_query_budget_.take(now)) {
        ++guild_war_queries_dropped_;
        return;
    }
    std::vector<repl::WarDisplayEntry> entries;
    if (world_ && *wt == static_cast<uint8_t>(repl::WarType::Guild)) {
        entries = world_->guild_wars().all_war_display(*wt);
    }
    queue("ClientReceiveActiveWars", [entries, wt = *wt](bootstrap::PlayerBootstrap& pb) {
        return pb.receive_active_wars(entries, wt);
    }, conn, /*must_build=*/true);
}

// ---- the tick and the session's end -----------------------------------------------------------------------------------------

void PlayerSession::run_guild(Connection& conn, Clock::time_point now) {
    if (world_) {
        const_cast<PlayerWorld*>(world_)->drain_guild_war_completions();
        world_->guild_wars().tick(guild_war_now_sec());
        if (guild_) {
            const uint64_t ver = world_->guild_wars().version();
            if (guild_war_seen_version_ != ver) {
                if (pb_.set_guild_war_alignments(world_->guild_wars().alignments_for_guild(guild_->id))) {
                    guild_war_seen_version_ = ver;
                    note_shown_alignment();
                    guild_refresh_pawn(conn);
                } else {
                    spdlog::warn("[guild] {}: failed to sync guild war alignments on tick", name());
                }
            }
            guild_drain_war_toasts(conn);
            guild_drain_war_ends(conn);
        }
    }
    // the invitation's 60 s
    if (!guild_pending_name_.empty() && now >= guild_pending_expires_) {
        guild_cancel_pending();
        spdlog::log(level_for(guild_logged_, 20), "[guild] {}: its invitation expired", name());
    }
    if (!guild_) return;
    // the roster's own level follows the member's
    const int level = progress().level;
    if (guild_level_seen_ != level) {
        if (GuildMemberRow* row = guild_member_of(*guild_, guild_guid_of(*this))) {
            row->level = static_cast<uint8_t>(std::clamp(level, 1, 25));
            guild_level_seen_ = level;
            guild_save(*guild_, /*create=*/false);
            guild_refresh_members(*guild_, "a member's level changed");
        }
    }
    (void)conn;
}

void PlayerSession::leave_guild_on_finish() {
    guild_cancel_pending();   // (the guild that invited this session forgets the invitation: nobody can answer it any more)
    if (!guild_) return;
    if (!guild_alive(guild_)) {
        guild_ = nullptr;
        guild_rank_ = -1;
        guild_name_.clear();
        return;
    }
    if (GuildMemberRow* row = guild_member_of(*guild_, guild_guid_of(*this))) {
        row->level = static_cast<uint8_t>(std::clamp(progress().level, 1, 25));
        row->last_online = static_cast<uint64_t>(std::max<int64_t>(0, wall_ms()));
    }
    Guild* g = guild_;
    guild_save(*g, /*create=*/false);
    guild_refresh_members(*g, "a member logged out");
    guild_ = nullptr;
    guild_rank_ = -1;
    guild_name_.clear();
}

void PlayerSession::forget_guild() {
    guild_war_query_tickets_.clear();
    guild_cancel_pending();
    if (!guild_) return;
    if (!guild_alive(guild_)) {
        guild_ = nullptr;
        guild_rank_ = -1;
        guild_name_.clear();
        return;
    }
    if (GuildMemberRow* row = guild_member_of(*guild_, guild_guid_of(*this))) row->last_online = static_cast<uint64_t>(std::max<int64_t>(0, wall_ms()));
    Guild* g = guild_;
    guild_ = nullptr;
    guild_rank_ = -1;
    guild_name_.clear();
    guild_refresh_members(*g, "a session ended");
}

void PlayerSession::sync_shown_guild() {
    if (guild_name_ == shown_guild_name_) return;
    bool ok = true;
    if (!show_in_pawn(world::Change::State, [&](world::WorldActor& w) { ok = pb_.set_observer_guild(w.actor, guild_name_); })) return;
    if (!ok) {
        if (++shown_failures_ <= kLoggedPerKind) spdlog::warn("[players] {}: the pawn the other players are shown does not take the guild's name", name());
        return;
    }
    shown_guild_name_ = guild_name_;
}

// ---- the GM command ---------------------------------------------------------------------------------------------------------

PlayerSession::GmGuildResult PlayerSession::gm_guild(Connection& conn, const std::string& action, const std::string& guild_name, const std::string& rank, Clock::time_point now,
                                                     const std::string& by) {
    (void)now;
    GmGuildResult r;
    if (action == "leave") {
        if (!guild_) {
            r.refusal = name() + " is in no guild";
            return r;
        }
        Guild* g = guild_;
        const std::string left = g->name;
        guild_remove_member(*g, guild_guid_of(*this), /*tell=*/true, "a GM took a member out");
        guild_cooldown_until_ = wall_ms() + kGuildCooldownMs;
        guild_save_cooldown(guild_guid_of(*this), guild_cooldown_until_);
        if (!pb_.set_guild_war_alignments({})) {
            spdlog::warn("[guild] {}: failed to clear guild war alignments on GM leave", name());
        }
        pb_.set_guild_alignment({});
        note_shown_alignment();
        if (g->members.empty()) {
            guild_close_wars_on_disband(*g, "an opposing guild disbanded");
            guild_save_disbanded(*g);
            guild_erase(g);
        } else {
            guild_save(*g, /*create=*/false);
        }
        guild_refresh_pawn(conn);
        r.ok = true;
        r.text = name() + " left " + left + " (" + by + ")";
        spdlog::info("[gm] {}: took {} out of the guild {}", by, name(), left);
        return r;
    }
    const std::string rank_name = rank.empty() ? "member" : rank;   // (the command's hint: empty is member)
    const int wanted = rank_name == "leader" ? 0 : rank_name == "officer" ? 1 : rank_name == "member" ? 2 : -1;
    if (action != "join" || wanted < 0) {
        r.refusal = "say action=join with rank=leader, officer or member, or action=leave";
        return r;
    }
    // the guild it joins is found, or made here when none has the name and the rank is leader: all of it is checked before the character leaves the guild it is in
    Guild* g = guild_by_name(guild_name);
    std::unique_ptr<Guild> fresh;
    if (!g) {
        if (wanted != kGuildLeaderRank) {
            r.refusal = "the guild \"" + guild_shown(guild_name) + "\" does not exist; a GM makes a character its leader to create one";
            return r;
        }
        std::string why;
        if (!guild_name_ok(guild_name, why)) {
            r.refusal = why;
            return r;
        }
        fresh = guild_found(guild_name, *this, wall_ms());
        if (!guild_register(*fresh)) {   // (a guild none of whose members is online here has the name)
            r.refusal = "the guild name \"" + guild_shown(guild_name) + "\" is taken";
            return r;
        }
        g = fresh.get();
    } else if (g == guild_) {
        // a rank change inside the guild it is in
        if (guild_rank_ == wanted) {
            r.ok = true;
            r.text = name() + " is already a " + rank_name + " of " + guild_->name;
            return r;
        }
        if (wanted != kGuildLeaderRank && guild_rank_ == kGuildLeaderRank) {
            bool another_leader = false;
            for (const GuildMemberRow& row : g->members) another_leader = another_leader || (row.rank == kGuildLeaderRank && row.guid != guild_guid_of(*this));
            if (!another_leader) {
                r.refusal = "the guild \"" + guild_shown(g->name) + "\" would have no leader: make another character its leader first";
                return r;
            }
        }
    } else if (g->members.size() >= static_cast<size_t>(std::max(1, g->capacity))) {
        r.refusal = "the guild \"" + guild_shown(g->name) + "\" is full";
        return r;
    } else if (g->members.empty()) {
        r.refusal = "the guild \"" + guild_shown(g->name) + "\" has no leader yet: make this character its leader first";
        return r;
    }
    if (guild_ && guild_ != g) {
        Guild* old = guild_;
        guild_remove_member(*old, guild_guid_of(*this), /*tell=*/true, "a GM moved a member");
        if (old->members.empty()) {
            guild_close_wars_on_disband(*old, "an opposing guild disbanded");
            guild_save_disbanded(*old);
            guild_erase(old);
        } else {
            guild_save(*old, /*create=*/false);
        }
    }
    const bool created = fresh != nullptr;
    if (fresh) guild_book().push_back(std::move(fresh));
    if (wanted == kGuildLeaderRank && !g->members.empty()) {
        // a GM's leader joins as the leader: the old leader is demoted to an officer
        for (GuildMemberRow& row : g->members) {
            if (row.rank == kGuildLeaderRank && row.guid != guild_guid_of(*this)) {
                row.rank = 1;
                if (PlayerSession* s = guild_session_of(world_, row.guid); s && s->guild_ == g) s->guild_rank_ = 1;
            }
        }
    }
    guild_add_member(*g, *this, wanted, wall_ms());
    if (world_) {
        guild_war_seen_version_ = world_->guild_wars().version();
        guild_war_toast_seq_ = world_->guild_wars().latest_toast_seq();
        guild_war_end_seq_ = world_->guild_wars().latest_end_seq();
        if (!pb_.set_guild_war_alignments(world_->guild_wars().alignments_for_guild(g->id))) {
            spdlog::warn("[guild] {}: failed to set guild war alignments on GM join", name());
        }
    }
    if (!created) guild_save(*g, /*create=*/false);   // (a guild made just now was written whole with its leader by guild_register, or is queued as a create)
    pb_.set_guild_alignment(g->id);
    guild_refresh_pawn(conn);
    note_shown_alignment();
    guild_refresh_members(*g, "a GM added a member");
    r.ok = true;
    r.text = name() + " is a " + rank_name + " of " + g->name + " (" + by + ")";
    spdlog::info("[gm] {}: put {} into the guild {} as {}", by, name(), g->name, rank_name);
    return r;
}

// ---- the calls' registration ------------------------------------------------------------------------------------------------

void PlayerSession::register_guild_rpcs(RpcTable& t) {
    t.add(RpcScope::GuildComponent, "ServerCreateGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_create(c.conn, c.rpc, c.now); });
    t.add(RpcScope::GuildComponent, "ServerInvitePlayerToGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_invite(c.conn, c.rpc, c.now); });
    t.add(RpcScope::GuildComponent, "ServerAcceptInviteToGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_accept(c.conn, c.now); });
    t.add(RpcScope::GuildComponent, "ServerDeclineInviteToGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_decline(c.conn, c.now); });
    t.add(RpcScope::GuildComponent, "ServerLeaveGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_leave(c.conn, c.now); });
    t.add(RpcScope::GuildComponent, "ServerKickPlayerFromGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_kick(c.conn, c.rpc, c.now); });
    t.add(RpcScope::GuildComponent, "ServerDisbandGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_disband(c.conn, c.now); });
    t.add(RpcScope::GuildComponent, "ServerReassignMemberRanks", [](PlayerSession& s, const RpcContext& c) { s.on_guild_reassign(c.conn, c.rpc, c.now); });
    t.add(RpcScope::GuildComponent, "ServerAssignGuildLeader", [](PlayerSession& s, const RpcContext& c) { s.on_guild_assign_leader(c.conn, c.rpc, c.now); });
    t.add(RpcScope::GuildComponent, "ServerGetUpdatedGuildData", [](PlayerSession& s, const RpcContext& c) { s.on_guild_get_data(c.conn, c.now); });
    t.add(RpcScope::GuildComponent, "ServerUpdateRankHierarchy", [](PlayerSession& s, const RpcContext& c) { s.on_guild_update_hierarchy(c.conn, c.now); });
    t.add(RpcScope::GuildComponent, "ServerSendMessageToGuild", [](PlayerSession& s, const RpcContext& c) { s.on_guild_message(c.conn, c.rpc, c.now); });
    t.add(RpcScope::GuildComponent, "ServerGetUpdatedGuildsList", [](PlayerSession& s, const RpcContext& c) { s.on_guild_get_guilds_list(c.conn, c.now); });
    t.add(RpcScope::GuildComponent, "ServerDeclareWar", [](PlayerSession& s, const RpcContext& c) { s.on_guild_declare_war(c.conn, c.rpc, c.now); });
    t.add(RpcScope::Pawn, "ServerGetActiveWars", [](PlayerSession& s, const RpcContext& c) { s.on_guild_get_active_wars(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerSurrenderWar", [](PlayerSession& s, const RpcContext& c) { s.on_guild_surrender_war(c.conn, c.rpc, c.now); });
}
