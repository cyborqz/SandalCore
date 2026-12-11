// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// ============================================================================
//  session/player_friends.inc  (social, step 7: the friends list)
//
//  The friends and the pending friend requests a character has.  The character service keeps them (migration 0024); worldd reads them with the
//  character at the login (GetCharacter) and saves them whole with the progress (SaveProgress with replace_friends and replace_friend_requests).
//  The PlayerController's SocialComponent carries them to the client: the first block with the lists whole, oldest first, and then one fast-array
//  change per change.
//
//  What a call does (the fixed rules of 2026-11-09).
//    request   a name that is not a character is refused with one SYSBROADCAST line "<name> does not exist." and no pending entry; the character's
//              own name is refused (logged, no line); a character who ignores the sender still gets the request.
//              A request to a character with a session in this world goes on that session's pending list; one to an offline character is saved for
//              it and delivered at its next login.  A request that meets the target's own request to the sender (both requested at once) completes
//              the friendship: both pending entries are cleared and each side gets the other as a friend.
//    accept    the request is taken off the pending list, the two are friends on both sides (the other side is its session here, or its record
//              saved).  An accept with no such request, or one that would make a list 101 friends, changes nothing and is logged.
//    decline   the request is taken off; no friend.
//    remove    one-way: the remover's entry is deleted, the other side's entry stays with still_friend false until it removes the character too.
//              A removal of a character that is not on the list changes nothing and is logged.
//    check     ServerCheckIfCharacterNameExistsRequest is answered at once with the by-name lookup (ClientCheckIfCharacterNameExistsResponse).
//
//  The online flag is not stored: a friend is online when a session of this world has the character now (the chat directory's rule, phase-in done).
//  A session keeps a reverse index from each friend's GUID to the sessions whose FriendsList names it; the phase-in tells them the character is
//  online and the end of the session tells them it is offline, and the entry moves with the list.  The last online time is not stored yet: 0.
//  A change is handed over with the progress at once (and once more at the end of the session); the expiry is seconds on the wire, the store's
//  milliseconds divided by 1,000.
// ============================================================================

namespace {

/// The lifetime of a new request: 14 days in the store's milliseconds (the fixed rule and the game data's PendingFriendRequestTimeInterval).
constexpr int64_t kFriendRequestLifetimeMs = 14ll * 24 * 60 * 60 * 1000;

/// The chat category of a server line (the welcome line's and the party's).
constexpr int kFriendSysBroadcast = 124;

/// The letters A to Z folded to lower case; every other byte is as it is (as the chat directory and the ignore list compare names).
char friend_fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool friend_same_name(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return friend_fold(x) == friend_fold(y); });
}

/// True when two 32-hex-digit GUIDs are the same (the letters' case does not count).
bool friend_same_guid_text(const std::string& a, const std::string& b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return friend_fold(x) == friend_fold(y); });
}

/// Lower-case folded copy of a GUID string for set membership checks.
std::string friend_norm_guid(const std::string& text) {
    std::string out = text;
    for (char& c : out) c = friend_fold(c);
    return out;
}

/// The four words of a 32-hex-digit GUID; all zero for a value that is not one (the store's records are valid).
std::array<uint32_t, 4> friend_words(const std::string& hex) {
    const auto words = bootstrap::character_guid_words(hex);
    return words ? *words : std::array<uint32_t, 4>{};
}

/// The 32 lower-case hex digits of four GUID words (the form the store keeps).
std::string friend_hex(const std::array<uint32_t, 4>& words) {
    char text[33];
    std::snprintf(text, sizeof text, "%08x%08x%08x%08x", words[0], words[1], words[2], words[3]);
    return text;
}

/// A player's text as it may go into the log: a control character becomes '?', and a long text is cut.
std::string friend_shown(const std::string& text) {
    std::string out = text.substr(0, 80);
    for (char& c : out) {
        if (static_cast<unsigned char>(c) < 0x20 || c == 0x7f) c = '?';
    }
    if (text.size() > 80) out += "...";
    return out;
}

/// The name a call carries at `path`; nullopt when the call does not decode, an empty string when the string is not on the wire.
std::optional<std::string> friend_name_in(const repl::ClientRpc& rpc, const char* path) {
    if (!rpc.call.decoded) return std::nullopt;
    const repl::Value* v = repl::rpcf::value_of(*rpc.call.rpc, rpc.call.params, path);
    const std::string* text = v ? v->get_if<std::string>() : nullptr;
    return text ? *text : std::string();
}

/// The four int32 words of the FGuid at `prefix` of a client call; nullopt when the call does not decode.
std::optional<std::array<uint32_t, 4>> friend_guid_in(const repl::ClientRpc& rpc, const char* prefix) {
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

/// The reverse index: each friend's character GUID to the sessions whose FriendsList names it, for the online flag's changes.  One process's worlds at
/// once (a session is told only when it is in the same world); the sessions keep it right (session/player_friends.inc, friends_index_refresh).
std::map<std::array<uint32_t, 4>, std::vector<PlayerSession*>>& friend_index() {
    static std::map<std::array<uint32_t, 4>, std::vector<PlayerSession*>> index;
    return index;
}

/// The entry of `list` for the character `guid`, or the end of the list.
std::vector<svc::Friend>::iterator friend_find(std::vector<svc::Friend>& list, const std::string& guid) {
    return std::find_if(list.begin(), list.end(), [&](const svc::Friend& f) { return friend_same_guid_text(f.guid, guid); });
}

/// The entry of `list` for the pending request whose sender is `guid`, or the end of the list.
std::vector<svc::FriendRequest>::iterator friend_find_request(std::vector<svc::FriendRequest>& list, const std::string& guid) {
    return std::find_if(list.begin(), list.end(), [&](const svc::FriendRequest& q) { return friend_same_guid_text(q.sender_guid, guid); });
}

/// The entry of `list` for the pending request whose sender has this name, or the end of the list.
std::vector<svc::FriendRequest>::iterator friend_find_request_name(std::vector<svc::FriendRequest>& list, const std::string& name) {
    return std::find_if(list.begin(), list.end(), [&](const svc::FriendRequest& q) { return friend_same_name(q.sender_name, name); });
}

/// True when `list` has the character `guid` as a friend now; an entry a one-way removal left with still_friend false does not count (finding 5).
bool friend_is_friend(const std::vector<svc::Friend>& list, const std::string& guid) {
    return std::any_of(list.begin(), list.end(), [&](const svc::Friend& f) { return f.still_friend && friend_same_guid_text(f.guid, guid); });
}

/// Puts `entry` on `list`: at the end, or in the place of a one-way removal's entry (still_friend false), which counts as a friend again.  False when the
/// character is a friend already (nothing changes).
bool friend_add(std::vector<svc::Friend>& list, const svc::Friend& entry) {
    const auto at = friend_find(list, entry.guid);
    if (at == list.end()) {
        list.push_back(entry);
        return true;
    }
    if (at->still_friend) return false;
    *at = entry;   // (the same place: the list stays oldest first)
    at->still_friend = true;
    return true;
}

/// One friend entry for the character `side`: its own GUID, name, level, class and no subclass or guild (the class's and the game's defaults today).
svc::Friend friend_make(const std::string& id, const std::string& name, int32_t level, int32_t class_id) {
    svc::Friend f;
    f.guid = id;
    f.name = name;
    f.level = level;
    f.class_id = class_id;
    f.sub_archetype = 0;
    f.guild_name.clear();
    f.still_friend = true;
    return f;
}

}  // namespace

// ---- the join ---------------------------------------------------------------------------------------------------------------

void PlayerSession::apply_friend_lists(const std::vector<svc::Friend>& src_friends, const std::vector<svc::FriendRequest>& src_requests, bool log_trim) {
    const size_t saved_friends = src_friends.size();
    const size_t kept_friends = std::min(saved_friends, bootstrap::kMaxFriends);
    friends_.assign(src_friends.begin(), src_friends.begin() + static_cast<std::ptrdiff_t>(kept_friends));
    friend_requests_.clear();
    const int64_t now = wall_ms();
    size_t expired = 0;
    for (const svc::FriendRequest& request : src_requests) {
        if (request.expires_at_ms <= now) {
            ++expired;
            continue;
        }
        if (friend_requests_.size() >= bootstrap::kMaxFriendRequests) continue;
        friend_requests_.push_back(request);
    }
    if (log_trim) {
        if (kept_friends < saved_friends) {
            spdlog::warn("[friends] {}: {} of the {} friends the character saved are left out (the list holds at most {})", pb_.setup().name, saved_friends - kept_friends,
                         saved_friends, bootstrap::kMaxFriends);
        }
        if (expired > 0) {
            spdlog::info("[friends] {}: {} pending friend request(s) of the character had expired and are left out", pb_.setup().name, expired);
        }
        const size_t requests = src_requests.size();
        if (requests > friend_requests_.size() + expired) {
            spdlog::warn("[friends] {}: {} pending request(s) of the character are left out (the list holds at most {})", pb_.setup().name,
                         requests - friend_requests_.size() - expired, bootstrap::kMaxFriendRequests);
        }
    }
}

void PlayerSession::init_friends(const svc::Character& character) {
    // The login read the record before this session was built; a change saved after that read (another character's friend call, the end of an older session)
    // is newer.  Check unsaved lists in the sink first (in-memory, zero blocking); otherwise start from the login record immediately and refresh asynchronously
    // on the world's lookup worker off the network thread.
    svc::Character newest;
    const svc::Character* source = &character;
    bool need_async_refresh = false;
    if (sink_) {
        std::vector<svc::Friend> pending_friends;
        std::vector<svc::FriendRequest> pending_requests;
        if (sink_->pending_friends(character.id, pending_friends, pending_requests)) {
            newest = character;
            newest.friends = std::move(pending_friends);
            newest.friend_requests = std::move(pending_requests);
            source = &newest;
        } else if (world_) {
            need_async_refresh = world_->friend_join_refresh_enabled();
        } else {
            svc::CharacterResult found = sink_->character_by_id(character.id);
            if (found.status == svc::CallStatus::Ok && found.character.id == character.id) {
                newest = std::move(found.character);
                source = &newest;
            }
        }
    }
    apply_friend_lists(source->friends, source->friend_requests, /*log_trim=*/true);
    refresh_friend_wire();
    friends_index_refresh();
    if (need_async_refresh) {
        friend_join_initial_friends_.clear();
        for (const svc::Friend& f : friends_) friend_join_initial_friends_.insert(friend_norm_guid(f.guid));
        friend_join_initial_requests_.clear();
        for (const svc::FriendRequest& q : friend_requests_) friend_join_initial_requests_.insert(friend_norm_guid(q.sender_guid));
        friend_join_added_friends_.clear();
        friend_join_ready_ = false;
        friend_join_ticket_ = world_->submit_friend_lookup(character.id, /*by_name=*/false);
    } else {
        friend_join_ready_ = true;
    }
    if (!friends_.empty() || !friend_requests_.empty()) {
        spdlog::info("[friends] {}: {} friend(s) and {} pending request(s) on the character's lists", pb_.setup().name, friends_.size(), friend_requests_.size());
    }
}

void PlayerSession::merge_friend_join_refresh(const svc::Character& from_db, Connection& conn) {
    // Combine newer DB-side entries (absent from the initial login snapshot) with mutations already applied during this session, preserving order and caps
    // without resurrecting friends or requests removed/declined in-session.
    std::vector<svc::Friend> merged_friends;
    merged_friends.reserve(std::min(from_db.friends.size() + friends_.size(), bootstrap::kMaxFriends));
    for (const svc::Friend& f : from_db.friends) {
        if (merged_friends.size() >= bootstrap::kMaxFriends) break;
        if (friend_find(merged_friends, f.guid) != merged_friends.end()) continue;
        const std::string norm = friend_norm_guid(f.guid);
        if (const auto live = friend_find(friends_, f.guid); live != friends_.end()) {
            svc::Friend kept = *live;
            // Preserve a DB-side one-way unfriend that landed between login read and join unless this session re-added the friend.
            if (kept.still_friend && !f.still_friend && friend_join_initial_friends_.count(norm) && !friend_join_added_friends_.count(norm)) {
                kept.still_friend = false;
            }
            merged_friends.push_back(std::move(kept));
        } else if (!friend_join_initial_friends_.count(norm)) {
            merged_friends.push_back(f);
        }
    }
    for (const svc::Friend& f : friends_) {
        if (merged_friends.size() >= bootstrap::kMaxFriends) break;
        if (friend_find(merged_friends, f.guid) == merged_friends.end()) merged_friends.push_back(f);
    }
    const int64_t now = wall_ms();
    std::vector<svc::FriendRequest> merged_requests;
    merged_requests.reserve(std::min(from_db.friend_requests.size() + friend_requests_.size(), bootstrap::kMaxFriendRequests));
    for (const svc::FriendRequest& q : from_db.friend_requests) {
        if (q.expires_at_ms <= now) continue;
        if (merged_requests.size() >= bootstrap::kMaxFriendRequests) break;
        if (friend_is_friend(merged_friends, q.sender_guid)) continue;
        if (friend_find_request(merged_requests, q.sender_guid) != merged_requests.end()) continue;
        if (friend_find_request(friend_requests_, q.sender_guid) != friend_requests_.end() ||
            !friend_join_initial_requests_.count(friend_norm_guid(q.sender_guid))) {
            merged_requests.push_back(q);
        }
    }
    for (const svc::FriendRequest& q : friend_requests_) {
        if (q.expires_at_ms <= now) continue;
        if (merged_requests.size() >= bootstrap::kMaxFriendRequests) break;
        if (friend_is_friend(merged_friends, q.sender_guid)) continue;
        if (friend_find_request(merged_requests, q.sender_guid) == merged_requests.end()) merged_requests.push_back(q);
    }
    friends_ = std::move(merged_friends);
    friend_requests_ = std::move(merged_requests);
    friends_index_refresh();
    send_friend_update(conn);
    friend_lists_dirty_ = false;
    if (sink_) {
        if (phase_in_done_) {
            progress_changed_ = true;
            hand_over_progress("friend join refresh merged");
        } else {
            sink_->save_friend_lists(character_id_, friends_, friend_requests_);
        }
    }
}

// ---- the online state -------------------------------------------------------------------------------------------------------

PlayerSession* PlayerSession::friend_session_of(const std::array<uint32_t, 4>& guid) const {
    for (ChatEntry* e : ChatEntry::in_world(world_)) {
        if (e->self && e->self->pb_.setup().character_guid == guid) return e->self;
    }
    return nullptr;
}

bool PlayerSession::friend_online(const std::array<uint32_t, 4>& guid) const { return friend_session_of(guid) != nullptr; }

void PlayerSession::refresh_friend_wire() {
    std::vector<bootstrap::FriendWire> friends;
    friends.reserve(friends_.size());
    for (const svc::Friend& f : friends_) {
        bootstrap::FriendWire wire;
        wire.guid = friend_words(f.guid);
        wire.name = f.name;
        wire.level = f.level;
        wire.class_id = f.class_id;
        wire.sub_archetype = f.sub_archetype;
        wire.guild_name = f.guild_name;
        wire.online = friend_online(wire.guid);
        wire.last_online = 0;   // (not stored yet: the owner's pick)
        wire.still_friend = f.still_friend;
        friends.push_back(std::move(wire));
    }
    std::vector<bootstrap::FriendRequestWire> requests;
    requests.reserve(friend_requests_.size());
    for (const svc::FriendRequest& q : friend_requests_) {
        bootstrap::FriendRequestWire wire;
        wire.sender_guid = friend_words(q.sender_guid);
        wire.sender_name = q.sender_name;
        wire.recipient_guid = friend_words(q.recipient_guid);
        wire.expires = q.expires_at_ms / 1000;   // (the store's milliseconds, the wire's Unix seconds)
        requests.push_back(std::move(wire));
    }
    if (!pb_.set_friends(friends, requests)) {
        spdlog::warn("[friends] {}: the social component does not take the lists: {}", name(), pb_.error().empty() ? "no reason" : pb_.error());
    }
}

void PlayerSession::send_friend_update(Connection& conn) {
    refresh_friend_wire();
    queue("SocialComponent (friends)", [](bootstrap::PlayerBootstrap& pb) { return pb.friends_update(); }, conn, /*must_build=*/false);
}

void PlayerSession::friends_index_refresh() {
    auto& index = friend_index();
    for (const std::array<uint32_t, 4>& key : friend_index_keys_) {
        const auto it = index.find(key);
        if (it == index.end()) continue;
        it->second.erase(std::remove(it->second.begin(), it->second.end(), this), it->second.end());
        if (it->second.empty()) index.erase(key);
    }
    friend_index_keys_.clear();
    std::set<std::array<uint32_t, 4>> keys;
    for (const svc::Friend& f : friends_) {
        const std::array<uint32_t, 4> key = friend_words(f.guid);
        if (key != std::array<uint32_t, 4>{}) keys.insert(key);
    }
    for (const std::array<uint32_t, 4>& key : keys) {
        index[key].push_back(this);
        friend_index_keys_.push_back(key);
    }
}

void PlayerSession::announce_friends_online(bool online) {
    const auto it = friend_index().find(pb_.setup().character_guid);
    if (it == friend_index().end()) return;
    size_t told = 0;
    for (PlayerSession* owner : it->second) {
        if (!owner || owner == this || owner->world_ != world_ || owner->finished_ || owner->failed_) continue;
        Connection* conn = owner->chat_entry_.connection;
        if (!conn) continue;
        owner->send_friend_update(*conn);
        ++told;
    }
    spdlog::log(level_for(friend_logged_, 20), "[friends] {}: {} friend list(s) told the character is {}", name(), told, online ? "online" : "offline");
}

void PlayerSession::cancel_pending_friend_work() {
    if (friend_join_ticket_ != 0) {
        if (world_) world_->cancel_friend_lookup(friend_join_ticket_);
        friend_join_ticket_ = 0;
    }
    for (PendingFriendOp& op : friend_ops_) {
        if (op.ticket != 0 && world_) world_->cancel_friend_lookup(op.ticket);
        if (op.target_locked && world_) world_->unlock_offline_friend_target(op.target_id);
    }
    friend_ops_.clear();
    for (const auto& [ticket, checked_name] : friend_checks_) {
        (void)checked_name;
        if (ticket != 0 && world_) world_->cancel_friend_lookup(ticket);
    }
    friend_checks_.clear();
    friend_join_initial_friends_.clear();
    friend_join_initial_requests_.clear();
    friend_join_added_friends_.clear();
}

void PlayerSession::drain_friend_checks(Connection& conn) {
    while (!friend_checks_.empty()) {
        svc::CharacterResult found;
        if (!world_ || !world_->take_friend_lookup(friend_checks_.front().first, found)) return;   // (the oldest first: one worker answers in order)
        std::string checked_name = std::move(friend_checks_.front().second);
        friend_checks_.pop_front();
        if (found.status != svc::CallStatus::Ok && found.status != svc::CallStatus::NotFound) {
            spdlog::warn("[friends] {}: the name check of \"{}\" has no answer: the character service says {}", this->name(), friend_shown(checked_name), svc::call_status_name(found.status));
        }
        const bool exists = found.status == svc::CallStatus::Ok;
        if (room_for(1)) {
            queue("ClientCheckIfCharacterNameExistsResponse", [name = std::move(checked_name), exists](bootstrap::PlayerBootstrap& pb) { return pb.name_check_answer(name, exists); }, conn,
                  /*must_build=*/false);
        }
    }
}

void PlayerSession::run_friends(Connection& conn, Clock::time_point now) {
    (void)now;
    drain_friend_ops(conn);
    drain_friend_checks(conn);   // (an answer the lookup worker brought back, whatever the phase-in)
    if (!phase_in_done_ || friends_online_announced_) return;
    friends_online_announced_ = true;
    // (a friend who phased in between the join's first block and now: the one item that changed, not a second first block)
    send_friend_update(conn);
    announce_friends_online(true);
}

void PlayerSession::leave_friends(const char* why) {
    (void)why;
    if (friend_lists_dirty_ && sink_ && (!phase_in_done_ || !progress_changed_)) {
        friend_lists_dirty_ = false;
        sink_->save_friend_lists(character_id_, friends_, friend_requests_);
    }
    cancel_pending_friend_work();
    if (!friends_online_announced_) return;
    friends_online_announced_ = false;
    announce_friends_online(false);
}

void PlayerSession::forget_friends() {
    if (friend_lists_dirty_ && sink_) {
        friend_lists_dirty_ = false;
        sink_->save_friend_lists(character_id_, friends_, friend_requests_);
    }
    cancel_pending_friend_work();
    auto& index = friend_index();
    for (const std::array<uint32_t, 4>& key : friend_index_keys_) {
        const auto it = index.find(key);
        if (it == index.end()) continue;
        it->second.erase(std::remove(it->second.begin(), it->second.end(), this), it->second.end());
        if (it->second.empty()) index.erase(key);
    }
    friend_index_keys_.clear();
}

// ---- the two sides of a call ------------------------------------------------------------------------------------------------

bool PlayerSession::friend_load_self(FriendSide& side) {
    side.session = this;
    side.id = character_id_;
    side.name = name();
    side.level = pb_.setup().level;
    side.class_id = class_id_;
    side.friends = friends_;
    side.requests = friend_requests_;
    return true;
}

bool PlayerSession::friend_load_online_other(const std::array<uint32_t, 4>& guid, FriendSide& side) {
    PlayerSession* here = friend_session_of(guid);
    if (!here) {
        // a session that has joined but has not phased in is the character's side too: the change goes on its lists (and its next save keeps it) rather
        // than beside a session that would save over it
        if (ChatEntry* joining = ChatEntry::joined(world_, guid)) here = joining->self;
    }
    if (!here) return false;
    side.session = here;
    side.id = here->character_id_;
    side.name = here->name();
    side.level = here->pb_.setup().level;
    side.class_id = here->class_id_;
    side.friends = here->friends_;
    side.requests = here->friend_requests_;
    return true;
}

bool PlayerSession::friend_store(FriendSide& side, Connection* self_conn, const char* why) {
    if (PlayerSession* owner = side.session) {
        owner->friends_ = std::move(side.friends);
        owner->friend_requests_ = std::move(side.requests);
        owner->friends_mutated_ = true;
        owner->friends_index_refresh();
        if (owner->sink_) {
            if (owner->friend_join_ticket_ != 0) {
                // Defer flushing while the async join refresh is still in flight so a pre-refresh write cannot overwrite newer DB lists before the refresh reads them.
                owner->friend_lists_dirty_ = true;
                if (owner->phase_in_done_) owner->progress_changed_ = true;
            } else if (owner->phase_in_done_) {
                owner->progress_changed_ = true;
                owner->hand_over_progress(why);
            } else {
                // A session that has not phased in still holds the progress of its login read, and that read may be older than the last progress of
                // the session this one replaces.  Only the two lists this call changed go to the saver: a lists-only save merges into a queued full
                // progress (its newer level, experience and the rest stay) and leaves a written one as it is.
                owner->sink_->save_friend_lists(owner->character_id_, owner->friends_, owner->friend_requests_);
            }
        }
        if (owner == this) {
            if (self_conn) send_friend_update(*self_conn);
        } else if (Connection* conn = owner->chat_entry_.connection) {
            owner->send_friend_update(*conn);
        }
        return true;
    }
    if (!sink_) return false;
    sink_->save_friend_lists(side.id, std::move(side.friends), std::move(side.requests));
    return true;
}

// ---- async completion & calls -----------------------------------------------------------------------------------------------

void PlayerSession::complete_send_request(Connection& conn, FriendSide& theirs) {
    FriendSide mine;
    if (!friend_load_self(mine)) return;
    if (friend_is_friend(mine.friends, theirs.id)) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: a request to {} is refused: it is a friend already", name(), friend_shown(theirs.name));
        return;
    }
    // both requested at once: the sender's own pending list already holds the target's request
    const auto pending = friend_find_request(mine.requests, theirs.id);
    if (pending != mine.requests.end()) {
        // (an entry a one-way removal left with still_friend false is put back in its place, so it is no new friend)
        const bool mine_new = friend_find(mine.friends, theirs.id) == mine.friends.end();
        const bool theirs_new = friend_find(theirs.friends, mine.id) == theirs.friends.end();
        if ((mine_new && mine.friends.size() >= bootstrap::kMaxFriends) || (theirs_new && theirs.friends.size() >= bootstrap::kMaxFriends)) {
            spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the request to {} is refused: the friendship would make a list 101 friends", name(),
                        friend_shown(theirs.name));
            return;
        }
        friend_add(mine.friends, friend_make(theirs.id, theirs.name, theirs.level, theirs.class_id));
        friend_add(theirs.friends, friend_make(mine.id, mine.name, mine.level, mine.class_id));
        if (friend_join_ticket_ != 0) friend_join_added_friends_.insert(friend_norm_guid(theirs.id));
        if (theirs.session && theirs.session->friend_join_ticket_ != 0) theirs.session->friend_join_added_friends_.insert(friend_norm_guid(mine.id));
        mine.requests.erase(pending);
        if (const auto at = friend_find_request(theirs.requests, mine.id); at != theirs.requests.end()) theirs.requests.erase(at);
        const size_t count = mine.friends.size();
        if (!friend_store(theirs, &conn, "two friends requested each other")) return;
        if (!friend_store(mine, &conn, "two friends requested each other")) return;
        spdlog::log(level_for(friend_logged_, 20), "[friends] {}: the two characters requested each other: they are friends ({} friend(s))", name(), count);
        return;
    }
    if (friend_find_request(theirs.requests, mine.id) != theirs.requests.end()) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the request to {} waits already", name(), friend_shown(theirs.name));
        return;
    }
    if (theirs.requests.size() >= bootstrap::kMaxFriendRequests) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the request to {} is refused: its pending list holds {}, the most there can be", name(),
                    friend_shown(theirs.name), theirs.requests.size());
        return;
    }
    svc::FriendRequest request;
    request.sender_guid = mine.id;
    request.sender_name = mine.name;
    request.recipient_guid = theirs.id;
    request.expires_at_ms = wall_ms() + kFriendRequestLifetimeMs;
    theirs.requests.push_back(std::move(request));
    const size_t count = theirs.requests.size();
    if (!friend_store(theirs, &conn, "a friend request")) return;
    spdlog::log(level_for(friend_logged_, 20), "[friends] {}: a friend request to {} is stored ({} pending request(s))", name(), friend_shown(theirs.name), count);
}

void PlayerSession::finish_send_by_name(Connection& conn, const std::string& target_name, const svc::CharacterResult& found, PendingFriendOp* next_offline_op) {
    if (found.status == svc::CallStatus::NotFound) {
        if (!failed_) {
            if (room_for(1)) {
                const std::string line = target_name + " does not exist.";
                queue("ClientReceiveChatMessages (friend request)", [line](bootstrap::PlayerBootstrap& pb) { return pb.chat_line(line, kFriendSysBroadcast, "Server"); }, conn,
                      /*must_build=*/false);
            } else if (++friend_lines_dropped_ == 1) {
                spdlog::warn("[friends] {}: the reply queue is full ({} steps): unknown-name line for \"{}\" is dropped", name(), replies_.size() + delayed_.size(),
                             friend_shown(target_name));
            }
        }
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: a request to \"{}\" is refused: no character has that name", name(), friend_shown(target_name));
        return;
    }
    if (found.status != svc::CallStatus::Ok) {
        spdlog::warn("[friends] {}: a request to \"{}\" cannot be answered: the character service says {}", name(), friend_shown(target_name),
                     svc::call_status_name(found.status));
        return;
    }
    if (found.character.id.empty() || friend_same_guid_text(found.character.id, character_id_)) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: a request to its own character is refused", name());
        return;
    }
    if (friend_is_friend(friends_, found.character.id)) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: a request to {} is refused: it is a friend already", name(), friend_shown(found.character.name));
        return;
    }
    const std::array<uint32_t, 4> key = friend_words(found.character.id);
    FriendSide theirs;
    if (friend_load_online_other(key, theirs)) {
        complete_send_request(conn, theirs);
        return;
    }
    const std::string target_id = key != std::array<uint32_t, 4>{} ? friend_hex(key) : friend_norm_guid(found.character.id);
    if (world_ && next_offline_op) {
        next_offline_op->kind = PendingFriendOp::Kind::SendById;
        next_offline_op->target_id = target_id;
        next_offline_op->target_name = found.character.name;
        if (world_->try_lock_offline_friend_target(target_id)) {
            next_offline_op->target_locked = true;
            next_offline_op->ticket = world_->submit_friend_lookup(target_id, /*by_name=*/false);
        }
        return;
    }
    if (!sink_) {
        spdlog::warn("[friends] {}: a request to {} cannot be stored: its character is not here and this session has no character service", name(), friend_shown(found.character.name));
        return;
    }
    const svc::CharacterResult by_id = sink_->character_by_id(target_id);
    if (by_id.status != svc::CallStatus::Ok) {
        spdlog::warn("[friends] {}: a request to {} cannot be stored: its character is not here and the character service did not answer", name(), friend_shown(found.character.name));
        return;
    }
    theirs.session = nullptr;
    theirs.id = by_id.character.id.empty() ? target_id : by_id.character.id;
    theirs.name = by_id.character.name;
    theirs.level = by_id.character.level;
    theirs.class_id = by_id.character.class_id;
    theirs.friends = by_id.character.friends;
    theirs.requests = by_id.character.friend_requests;
    complete_send_request(conn, theirs);
}

void PlayerSession::complete_accept_request(Connection& conn, const std::string& sender_name_arg, FriendSide& theirs) {
    FriendSide mine;
    if (!friend_load_self(mine)) return;
    const auto pending = friend_find_request_name(mine.requests, sender_name_arg);
    if (pending == mine.requests.end() || !friend_same_guid_text(pending->sender_guid, theirs.id)) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the accept of \"{}\" is refused: no request from that name waits", name(), friend_shown(sender_name_arg));
        return;
    }
    if (friend_is_friend(mine.friends, theirs.id) || friend_is_friend(theirs.friends, mine.id)) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the accept of {} is refused: the two are friends already", name(), friend_shown(theirs.name));
        return;
    }
    // (a still-friend-false entry from a one-way removal is restored in its place, not added again)
    const bool mine_new = friend_find(mine.friends, theirs.id) == mine.friends.end();
    const bool theirs_new = friend_find(theirs.friends, mine.id) == theirs.friends.end();
    if ((mine_new && mine.friends.size() >= bootstrap::kMaxFriends) || (theirs_new && theirs.friends.size() >= bootstrap::kMaxFriends)) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the accept of {} is refused: the friendship would make a list 101 friends", name(), friend_shown(theirs.name));
        return;
    }
    friend_add(mine.friends, friend_make(theirs.id, theirs.name, theirs.level, theirs.class_id));
    friend_add(theirs.friends, friend_make(mine.id, mine.name, mine.level, mine.class_id));
    if (friend_join_ticket_ != 0) friend_join_added_friends_.insert(friend_norm_guid(theirs.id));
    if (theirs.session && theirs.session->friend_join_ticket_ != 0) theirs.session->friend_join_added_friends_.insert(friend_norm_guid(mine.id));
    mine.requests.erase(pending);
    if (const auto at = friend_find_request(theirs.requests, mine.id); at != theirs.requests.end()) theirs.requests.erase(at);
    const size_t count = mine.friends.size();
    if (!friend_store(theirs, &conn, "a friend request accepted")) return;
    if (!friend_store(mine, &conn, "a friend request accepted")) return;
    spdlog::log(level_for(friend_logged_, 20), "[friends] {}: accepted {} ({} friend(s) on the list, at the end)", name(), friend_shown(theirs.name), count);
}

void PlayerSession::complete_remove_friend(Connection& conn, const std::string& hex, FriendSide& theirs) {
    FriendSide mine;
    if (!friend_load_self(mine)) return;
    const auto at = friend_find(mine.friends, hex);
    if (at == mine.friends.end()) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the removal of {} is refused: it is not on the list", name(), hex);
        return;
    }
    if (const auto other = friend_find(theirs.friends, mine.id); other != theirs.friends.end()) {
        other->still_friend = false;   // (one-way: the other side keeps the entry until it removes the character too)
        if (!friend_store(theirs, &conn, "a friend removed the character")) return;
    }
    mine.friends.erase(at);
    if (!friend_store(mine, &conn, "a friend removed")) return;
    spdlog::log(level_for(friend_logged_, 20), "[friends] {}: removed a friend ({} friend(s) on the list)", name(), mine.friends.size());
}

void PlayerSession::drain_friend_ops(Connection& conn) {
    if (!world_) return;
    if (friend_join_ticket_ != 0) {
        svc::CharacterResult found;
        if (world_->take_friend_lookup(friend_join_ticket_, found)) {
            friend_join_ticket_ = 0;
            friend_join_ready_ = true;
            const bool valid_db = found.status == svc::CallStatus::Ok && found.character.id == character_id_;
            if (friends_mutated_) {
                if (valid_db) {
                    merge_friend_join_refresh(found.character, conn);
                } else if (friend_lists_dirty_) {
                    friend_lists_dirty_ = false;
                    if (sink_) {
                        if (phase_in_done_) {
                            progress_changed_ = true;
                            hand_over_progress("friend join refresh fallback");
                        } else {
                            sink_->save_friend_lists(character_id_, friends_, friend_requests_);
                        }
                    }
                }
            } else if (valid_db) {
                const std::vector<svc::Friend> prev_friends = friends_;
                const std::vector<svc::FriendRequest> prev_requests = friend_requests_;
                apply_friend_lists(found.character.friends, found.character.friend_requests, /*log_trim=*/false);
                if (friends_ != prev_friends || friend_requests_ != prev_requests) {
                    friends_index_refresh();
                    send_friend_update(conn);
                }
            }
            friend_join_initial_friends_.clear();
            friend_join_initial_requests_.clear();
            friend_join_added_friends_.clear();
        }
    }

    const auto fill_offline = [](const std::string& fallback_id, const svc::Character& ch, FriendSide& side) {
        side.session = nullptr;
        side.id = ch.id.empty() ? fallback_id : ch.id;
        side.name = ch.name;
        side.level = ch.level;
        side.class_id = ch.class_id;
        side.friends = ch.friends;
        side.requests = ch.friend_requests;
    };

    for (size_t i = 0; i < friend_ops_.size();) {
        if (friend_ops_[i].ticket == 0) {
            // Waiting for the per-offline-target lock before submitting by_id.
            const PendingFriendOp::Kind kind = friend_ops_[i].kind;
            if (kind == PendingFriendOp::Kind::SendById && friend_is_friend(friends_, friend_ops_[i].target_id)) {
                spdlog::log(level_for(friend_refused_logged_), "[friends] {}: a request to {} is refused: it is a friend already", name(), friend_shown(friend_ops_[i].target_name));
                friend_ops_.erase(friend_ops_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (kind == PendingFriendOp::Kind::AcceptById && friend_find_request_name(friend_requests_, friend_ops_[i].target_name) == friend_requests_.end()) {
                spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the accept of \"{}\" is refused: no request from that name waits", name(),
                            friend_shown(friend_ops_[i].target_name));
                friend_ops_.erase(friend_ops_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (kind == PendingFriendOp::Kind::RemoveById && friend_find(friends_, friend_ops_[i].target_id) == friends_.end()) {
                spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the removal of {} is refused: it is not on the list", name(), friend_ops_[i].target_id);
                friend_ops_.erase(friend_ops_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            FriendSide theirs;
            if (friend_load_online_other(friend_words(friend_ops_[i].target_id), theirs)) {
                PendingFriendOp op = std::move(friend_ops_[i]);
                friend_ops_.erase(friend_ops_.begin() + static_cast<std::ptrdiff_t>(i));
                if (op.kind == PendingFriendOp::Kind::SendById) {
                    complete_send_request(conn, theirs);
                } else if (op.kind == PendingFriendOp::Kind::AcceptById) {
                    complete_accept_request(conn, op.target_name, theirs);
                } else if (op.kind == PendingFriendOp::Kind::RemoveById) {
                    complete_remove_friend(conn, op.target_id, theirs);
                }
                continue;
            }
            if (world_->try_lock_offline_friend_target(friend_ops_[i].target_id)) {
                friend_ops_[i].target_locked = true;
                friend_ops_[i].ticket = world_->submit_friend_lookup(friend_ops_[i].target_id, /*by_name=*/false);
            }
            ++i;
            continue;
        }

        svc::CharacterResult found;
        if (!world_->take_friend_lookup(friend_ops_[i].ticket, found)) {
            ++i;
            continue;
        }
        PendingFriendOp op = std::move(friend_ops_[i]);
        friend_ops_.erase(friend_ops_.begin() + static_cast<std::ptrdiff_t>(i));
        struct OfflineLockGuard {
            const PlayerWorld* world = nullptr;
            std::string        id;
            bool               locked = false;
            ~OfflineLockGuard() {
                if (locked && world) world->unlock_offline_friend_target(id);
            }
        } lock_guard{world_, op.target_id, op.target_locked};

        if (op.kind == PendingFriendOp::Kind::SendByName) {
            PendingFriendOp next_op;
            finish_send_by_name(conn, op.target_name, found, &next_op);
            if (!next_op.target_id.empty()) {
                friend_ops_.insert(friend_ops_.begin() + static_cast<std::ptrdiff_t>(i), std::move(next_op));
                ++i;
            }
            continue;
        }

        FriendSide theirs;
        bool have_other = friend_load_online_other(friend_words(op.target_id), theirs);
        if (!have_other && found.status == svc::CallStatus::Ok) {
            fill_offline(op.target_id, found.character, theirs);
            have_other = true;
        }
        if (op.kind == PendingFriendOp::Kind::SendById) {
            if (!have_other) {
                spdlog::warn("[friends] {}: a request to {} cannot be stored: its character is not here and the character service did not answer", name(),
                             friend_shown(op.target_name));
                continue;
            }
            complete_send_request(conn, theirs);
        } else if (op.kind == PendingFriendOp::Kind::AcceptById) {
            if (!have_other) {
                spdlog::warn("[friends] {}: the accept of {} cannot be stored: its character is not here and the character service did not answer", name(),
                             friend_shown(op.target_name));
                continue;
            }
            complete_accept_request(conn, op.target_name, theirs);
        } else if (op.kind == PendingFriendOp::Kind::RemoveById) {
            if (!have_other) {
                spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the removal of {} is refused: its character is not here and the character service did not answer",
                            name(), op.target_id);
                continue;
            }
            complete_remove_friend(conn, op.target_id, theirs);
        }
    }
}

void PlayerSession::on_send_friend_request(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    const std::optional<std::string> sent = friend_name_in(rpc, "RecipientCharacterName");
    if (!sent) {
        if (++friend_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[friends] {}: a ServerSendFriendRequest does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    const std::string target_name = *sent;
    if (target_name.empty()) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: a request with no name is refused", name());
        return;
    }
    if (friend_same_name(target_name, name())) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: a request to the character's own name is refused", name());
        return;
    }
    if (!sink_) {
        spdlog::warn("[friends] {}: a request by name needs the character service, and this session has none", name());
        return;
    }
    if (world_) {
        if (friend_ops_.size() >= kMaxPendingFriendOps) {
            if (++friend_ops_dropped_ == 1) {
                spdlog::warn("[friends] {}: {} friend operations wait for the character service: further ones are dropped", name(), friend_ops_.size());
            }
            return;
        }
        PendingFriendOp op;
        op.kind = PendingFriendOp::Kind::SendByName;
        op.target_name = target_name;
        op.ticket = world_->submit_friend_lookup(target_name, /*by_name=*/true);
        friend_ops_.push_back(std::move(op));
        return;
    }
    const svc::CharacterResult found = sink_->character_by_name(target_name);
    finish_send_by_name(conn, target_name, found, nullptr);
}

void PlayerSession::on_accept_friend_request(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    const std::optional<std::string> sent = friend_name_in(rpc, "SenderCharacterName");
    if (!sent) {
        if (++friend_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[friends] {}: a ServerAcceptFriendRequest does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    FriendSide mine;
    if (!friend_load_self(mine)) return;
    const auto pending = friend_find_request_name(mine.requests, *sent);
    if (pending == mine.requests.end()) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the accept of \"{}\" is refused: no request from that name waits", name(), friend_shown(*sent));
        return;
    }
    const std::array<uint32_t, 4> sender_guid = friend_words(pending->sender_guid);
    const std::string sender_id = sender_guid != std::array<uint32_t, 4>{} ? friend_hex(sender_guid) : friend_norm_guid(pending->sender_guid);
    if (sender_id.empty()) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the accept of \"{}\" is refused: pending request has no sender id", name(), friend_shown(*sent));
        return;
    }
    const std::string sender_name = pending->sender_name;
    FriendSide theirs;
    if (friend_load_online_other(sender_guid, theirs)) {
        complete_accept_request(conn, *sent, theirs);
        return;
    }
    if (!sink_) {
        spdlog::warn("[friends] {}: the accept of {} cannot be stored: its character is not here and this session has no character service", name(), friend_shown(sender_name));
        return;
    }
    if (world_) {
        if (friend_ops_.size() >= kMaxPendingFriendOps) {
            if (++friend_ops_dropped_ == 1) {
                spdlog::warn("[friends] {}: {} friend operations wait for the character service: further ones are dropped", name(), friend_ops_.size());
            }
            return;
        }
        PendingFriendOp op;
        op.kind = PendingFriendOp::Kind::AcceptById;
        op.target_name = *sent;
        op.target_id = sender_id;
        if (world_->try_lock_offline_friend_target(op.target_id)) {
            op.target_locked = true;
            op.ticket = world_->submit_friend_lookup(op.target_id, /*by_name=*/false);
        }
        friend_ops_.push_back(std::move(op));
        return;
    }
    const svc::CharacterResult found = sink_->character_by_id(sender_id);
    if (found.status != svc::CallStatus::Ok) {
        spdlog::warn("[friends] {}: the accept of {} cannot be stored: its character is not here and the character service did not answer", name(), friend_shown(sender_name));
        return;
    }
    theirs.session = nullptr;
    theirs.id = found.character.id.empty() ? sender_id : found.character.id;
    theirs.name = found.character.name;
    theirs.level = found.character.level;
    theirs.class_id = found.character.class_id;
    theirs.friends = found.character.friends;
    theirs.requests = found.character.friend_requests;
    complete_accept_request(conn, *sent, theirs);
}

void PlayerSession::on_decline_friend_request(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    const std::optional<std::string> sent = friend_name_in(rpc, "SenderCharacterName");
    if (!sent) {
        if (++friend_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[friends] {}: a ServerDeclineFriendRequest does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    FriendSide mine;
    if (!friend_load_self(mine)) return;
    const auto pending = friend_find_request_name(mine.requests, *sent);
    if (pending == mine.requests.end()) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the decline of \"{}\" is refused: no request from that name waits", name(), friend_shown(*sent));
        return;
    }
    const std::string whose = pending->sender_name;
    mine.requests.erase(pending);
    if (!friend_store(mine, &conn, "a friend request declined")) return;
    spdlog::log(level_for(friend_logged_, 20), "[friends] {}: declined the request of {} ({} pending request(s))", name(), friend_shown(whose), mine.requests.size());
}

void PlayerSession::on_remove_friend(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    const std::optional<std::array<uint32_t, 4>> guid = friend_guid_in(rpc, "FriendToRemoveGuid");
    if (!guid) {
        if (++friend_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[friends] {}: a ServerRemoveFriend does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    const std::string hex = friend_hex(*guid);
    FriendSide mine;
    if (!friend_load_self(mine)) return;
    const auto at = friend_find(mine.friends, hex);
    if (at == mine.friends.end()) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the removal of {} is refused: it is not on the list", name(), hex);
        return;
    }
    // The other side first: when its record cannot be read nothing changes.  Removing the entry here and leaving still-friend true on the other side would
    // break the one-way rule with no way to repair it.
    FriendSide theirs;
    if (friend_load_online_other(*guid, theirs)) {
        complete_remove_friend(conn, hex, theirs);
        return;
    }
    if (!sink_) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the removal of {} is refused: its character is not here and this session has no character service",
                    name(), hex);
        return;
    }
    if (world_) {
        if (friend_ops_.size() >= kMaxPendingFriendOps) {
            if (++friend_ops_dropped_ == 1) {
                spdlog::warn("[friends] {}: {} friend operations wait for the character service: further ones are dropped", name(), friend_ops_.size());
            }
            return;
        }
        PendingFriendOp op;
        op.kind = PendingFriendOp::Kind::RemoveById;
        op.target_id = hex;
        if (world_->try_lock_offline_friend_target(op.target_id)) {
            op.target_locked = true;
            op.ticket = world_->submit_friend_lookup(op.target_id, /*by_name=*/false);
        }
        friend_ops_.push_back(std::move(op));
        return;
    }
    const svc::CharacterResult found = sink_->character_by_id(hex);
    if (found.status != svc::CallStatus::Ok) {
        spdlog::log(level_for(friend_refused_logged_), "[friends] {}: the removal of {} is refused: its character is not here and the character service did not answer",
                    name(), hex);
        return;
    }
    theirs.session = nullptr;
    theirs.id = found.character.id.empty() ? hex : found.character.id;
    theirs.name = found.character.name;
    theirs.level = found.character.level;
    theirs.class_id = found.character.class_id;
    theirs.friends = found.character.friends;
    theirs.requests = found.character.friend_requests;
    complete_remove_friend(conn, hex, theirs);
}

void PlayerSession::on_check_character_name(Connection& conn, const repl::ClientRpc& rpc, Clock::time_point now) {
    (void)now;
    const std::optional<std::string> sent = friend_name_in(rpc, "CharacterNameToCheck");
    if (!sent) {
        if (++friend_unreadable_logged_ <= kLoggedPerKind) {
            spdlog::warn("[friends] {}: a ServerCheckIfCharacterNameExistsRequest does not read ({} parameter bits): ignored", name(), rpc.call.param_bits);
        }
        return;
    }
    bool exists = false;
    if (!sent->empty() && sink_) {
        if (world_) {
            // The lookup runs on the world's worker, off the network thread; drain_friend_checks queues the answer when it comes back.  Only so
            // many checks wait at once: when the cap is reached, the client gets an immediate false answer (bounded by room_for) and the first overflow is logged.
            if (friend_checks_.size() >= kMaxPendingFriendChecks) {
                if (++friend_checks_dropped_ == 1) {
                    spdlog::warn("[friends] {}: {} name checks wait for the character service: further checks are answered false immediately", name(), friend_checks_.size());
                }
                if (room_for(1)) {
                    queue("ClientCheckIfCharacterNameExistsResponse", [name = *sent](bootstrap::PlayerBootstrap& pb) { return pb.name_check_answer(name, false); }, conn,
                          /*must_build=*/false);
                }
                return;
            }
            friend_checks_.emplace_back(world_->submit_friend_lookup(*sent, /*by_name=*/true), *sent);
            return;
        }
        const svc::CharacterResult found = sink_->character_by_name(*sent);
        exists = found.status == svc::CallStatus::Ok;
        if (found.status != svc::CallStatus::Ok && found.status != svc::CallStatus::NotFound) {
            spdlog::warn("[friends] {}: the name check of \"{}\" has no answer: the character service says {}", name(), friend_shown(*sent), svc::call_status_name(found.status));
        }
    }
    if (room_for(1)) {
        queue("ClientCheckIfCharacterNameExistsResponse", [name = *sent, exists](bootstrap::PlayerBootstrap& pb) { return pb.name_check_answer(name, exists); }, conn,
              /*must_build=*/false);
    }
}

void PlayerSession::register_friends_rpcs(RpcTable& t) {
    t.add(RpcScope::PlayerController, "ServerSendFriendRequest", [](PlayerSession& s, const RpcContext& c) { s.on_send_friend_request(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerAcceptFriendRequest", [](PlayerSession& s, const RpcContext& c) { s.on_accept_friend_request(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerDeclineFriendRequest", [](PlayerSession& s, const RpcContext& c) { s.on_decline_friend_request(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerRemoveFriend", [](PlayerSession& s, const RpcContext& c) { s.on_remove_friend(c.conn, c.rpc, c.now); });
    t.add(RpcScope::PlayerController, "ServerCheckIfCharacterNameExistsRequest", [](PlayerSession& s, const RpcContext& c) { s.on_check_character_name(c.conn, c.rpc, c.now); });
}
