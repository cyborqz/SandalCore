// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  session/player_group_lines.cpp  (social: the group's info lines)
//
//  A party and a raid read who joined, who left, who leads now, that the party became a raid (and back) and that the group was disbanded.  The lines are the game's own
//  words (world/group_info.h: seven recorded, ten in our wording because no recording shows that event) shown as callouts of the PlayerController: an item of its
//  CalloutQueueReplication, type 4, point size 32, every string empty, the words in TextMessage and the client's chat category in ChatCategory (16 a party, 20 a raid).
//  The client files such an item in its chat window and takes it off its screen; the server takes it off the array 3 s later, like the other callouts (gather_callouts_).
//
//  Who reads what, when:
//    the first invited player accepts   the leader: the party was created, who joined  /  the one who joined: he joined
//    a player joins                     every other member: who joined  /  the one who joined: he joined
//    a player leaves, is kicked, logs out   every member left: who left, then (a leader gone) who leads now, then (the group dropped to one) that it was disbanded
//                                       /  the one who leaves: he left, or was removed (a logout is sent nothing: the session is ending)
//    the leader gives the lead          every member, the new leader too: who leads now
//    the party becomes a raid, the raid a party   every member
//    the leader disbands                every member
//  A lone leader whose invitations all end was never told of a party and is told nothing of its end.  A group that drops to one member does not also name a new leader.
//
//  The lines of a change are collected before it (GroupNews: the names, the group's kind and the receivers as plain values), because the change can erase the group and
//  a logout is a session that is finishing, and handed to each receiver after it.  A member whose session is still loading or has ended is skipped.  Nothing is saved.
//
//  One line at a time: the client shows a callout of type 4 only when none was shown in the last 0.75 s and drops the others, so a player's lines wait in a small queue of
//  his own (at most 20, plain values: the line and the name, no pointer to a group or a session), and one goes out when no callout of that kind was sent to him in the last
//  second (the economy's interruption callout is the only other one; it is not delayed, and it counts).  The first of an event goes out at once.  The order of the events
//  is kept, and the lines keep going out after the player has left the group or the group is gone.  A session that ends drops its queue.  A line that finds the reply
//  queue full stays first and is tried again at the next tick; a line that finds the player's queue full is dropped and counted.  A line's 3 s on the screen begin when it is sent.
// ============================================================================
#include "session/player_session.h"

#include <spdlog/spdlog.h>

#include <chrono>

namespace aoc { namespace worldd {

namespace {

/// The callout of an info line: type 4, point size 32, as the game sends it; it stays on the player's screen as long as the other callouts do.
constexpr int32_t kInfoCalloutType = 4, kInfoCalloutPointSize = 32;
constexpr std::chrono::seconds kInfoCalloutLife{3};

using group_info::Line;

}  // namespace

void PlayerSession::receive_group_line(Line line, const std::string& player_name) {
    Connection* conn = chat_entry_.connection;
    if (!conn || !chat_entry_.reachable()) {   // (still loading, ended or going away)
        ++group_lines_skipped_;
        spdlog::debug("[party] {}: an info line is not kept: the session is loading or ending", name());
        return;
    }
    if (group_lines_.size() >= kMaxGroupLinesWaiting) {
        ++group_lines_skipped_;
        spdlog::debug("[party] {}: an info line is dropped: {} are waiting already", name(), group_lines_.size());
        return;
    }
    group_lines_.push_back({line, player_name});
    send_group_lines(*conn, last_now_);   // (at once when it is the first and the last callout of its kind is a second old)
}

void PlayerSession::drop_group_lines() {
    group_lines_skipped_ += group_lines_.size();
    group_lines_.clear();
}

void PlayerSession::send_group_lines(Connection& conn, Clock::time_point now) {
    if (group_lines_.empty()) return;
    if (!chat_entry_.reachable()) {   // (the connection is going away: nothing more is sent)
        drop_group_lines();
        return;
    }
    if (last_type4_callout_ && now < *last_type4_callout_ + kGroupLineSpacing) return;   // (the client would drop it)
    if (!room_for(2)) return;   // (the line and its taking off later: it stays first and is tried again at the next tick)
    const Line line = group_lines_.front().line;
    const std::string player_name = std::move(group_lines_.front().name);
    group_lines_.pop_front();
    const uint64_t category = group_info::info(line).category;
    const protocol::repl::TextValue text = group_info::text_of(line, player_name);
    const int64_t ticks = items::ticks_of_ms(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    const uint64_t key = (static_cast<uint64_t>(pb_.setup().player_id) << 32) | (0x40000000u + gather_callout_seq_++);   // (one key per line of this session, two in one tick too)
    queue("a group info line", [text, category, ticks, key](bootstrap::PlayerBootstrap& pb) {
        return pb.callout_add(std::string(), kInfoCalloutType, kInfoCalloutPointSize, ticks, key, std::string(), std::string(), category, text);
    }, conn);
    gather_callouts_.push_back({now + kInfoCalloutLife, key});
    last_type4_callout_ = now;
}

void PlayerSession::send_group_news(const GroupNews& news) {
    for (const GroupNews::Item& item : news.items()) item.to->receive_group_line(item.line, item.name);
}

void PlayerSession::announce_all(const std::vector<PlayerSession*>& to, Line line, const std::string& player_name) {
    GroupNews news;
    news.add_all(to, line, player_name);
    send_group_news(news);
}

void PlayerSession::announce_joined(const PartyGroup& group, bool group_is_new) {
    GroupNews news;
    news.add(this, group.raid ? Line::YouJoinedRaid : Line::YouJoinedParty);
    for (PlayerSession* member : group.members) {
        if (!member || member == this) continue;
        if (group_is_new) news.add(member, Line::CreateParty);   // the leader is told of the party when the first invited player accepts, not at the invitation
        news.add(member, group.raid ? Line::PlayerJoinedRaid : Line::PlayerJoinedParty, name());
    }
    send_group_news(news);
}

GroupNews PlayerSession::leaving_news(const PartyGroup& group, PlayerSession& who, GroupExit how) {
    GroupNews news;
    if (group.members.size() < 2) return news;   // a lone leader was never told of a party
    const bool raid = group.raid;
    std::vector<PlayerSession*> rest;
    for (PlayerSession* member : group.members) {
        if (member && member != &who) rest.push_back(member);
    }
    if (how == GroupExit::Left) news.add(&who, raid ? Line::YouLeftRaid : Line::YouLeftParty);
    if (how == GroupExit::Kicked) news.add(&who, raid ? Line::YouWereKickedRaid : Line::YouWereKickedParty);   // (a logout: the session is ending)
    news.add_all(rest, raid ? Line::PlayerLeftRaid : Line::PlayerLeftParty, who.name());
    if (rest.size() == 1) {
        news.add(rest.front(), raid ? Line::RaidDisbanded : Line::PartyDisbanded);   // the group drops to one member: it is over, and there is no new leader to name
        return news;
    }
    const auto& g = who.bootstrap().setup().character_guid;
    const std::array<uint32_t, 4> who_guid{g[0], g[1], g[2], g[3]};
    if (group.leader_guid == who_guid && !rest.empty()) {
        news.add_all(rest, raid ? Line::NewRaidLeader : Line::NewPartyLeader, rest.front()->name());   // the earliest member who remains takes the lead
    }
    return news;
}

}}  // namespace aoc::worldd
