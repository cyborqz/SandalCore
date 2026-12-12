// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/gm_admin_commands_tests.inc  (included by test_worldd_gm_travel.cpp)
//
//  The GM command list and the run call (WorldAdminService ListCommands and RunCommand, session/admin_commands.h and session/gm_travel.cpp), and the game-master test commands it
//  dispatches: the list is complete (every WorldAdmin method, the travel tools and the NPC actions included), every listed command is dispatched, every field is held to the list's
//  own rules, a character that is not in the world is answered "not in the world", each command's effect is on a joined session with a fake client, and one log line is written per
//  run.  The quest commands use the real content.db's quests around a real quest worker, as the quest session tests do.
// ============================================================================
#include "content/content_db.h"
#include "dialogue/talk.h"
#include "quest/engine.h"
#include "quest/quest_book.h"
#include "quest/quest_service.h"
#include "session/admin_commands.h"
#include "svc/services.h"
#include "fake_node_store.h"
#include "world/node_store.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace gma = aoc::worldd::admin;
namespace qs = aoc::worldd::quest;

static constexpr int64_t kDodgeAbility = 107258680465016ll;   // General_Dodge: a 0.65 s cooldown the test's ability table gives it

// ---- the admin API over the harness's one player ----------------------------------------------------------------------------------------------------------------

struct AdminRun {
    grpc::Status                  status;
    adminv1::RunCommandResponse   response;
};

static AdminRun admin_run(Admin& a, const std::string& command, const std::map<std::string, std::string>& fields) {
    grpc::ClientContext ctx;
    Admin::authorize(ctx, kToken);
    adminv1::RunCommandRequest rq;
    rq.set_command(command);
    for (const auto& [name, value] : fields) (*rq.mutable_fields())[name] = value;
    adminv1::RunCommandResponse rs;
    const grpc::Status s = a.via_net_thread([&] { return a.stub->RunCommand(&ctx, rq, &rs); });
    return {s, std::move(rs)};
}

/// A RunCommand whose answer may land on a later tick (the online send-mail): the harness ticks while the call waits.
static AdminRun admin_run_ticking(Admin& a, const std::string& command, const std::map<std::string, std::string>& fields) {
    grpc::ClientContext ctx;
    Admin::authorize(ctx, kToken);
    adminv1::RunCommandRequest rq;
    rq.set_command(command);
    for (const auto& [name, value] : fields) (*rq.mutable_fields())[name] = value;
    adminv1::RunCommandResponse rs;
    const grpc::Status s = a.via_net_thread([&] { return a.stub->RunCommand(&ctx, rq, &rs); }, /*tick=*/true);
    return {s, std::move(rs)};
}

static std::vector<adminv1::AdminCommand> admin_command_list(Admin& a) {
    grpc::ClientContext ctx;
    Admin::authorize(ctx, kToken);
    adminv1::ListCommandsResponse rs;
    const grpc::Status s = a.via_net_thread([&] { return a.stub->ListCommands(&ctx, adminv1::ListCommandsRequest(), &rs); });
    if (!s.ok()) return {};
    return {rs.commands().begin(), rs.commands().end()};
}

static const adminv1::AdminCommand* admin_command_named(const std::vector<adminv1::AdminCommand>& commands, const std::string& name) {
    for (const adminv1::AdminCommand& c : commands) {
        if (c.name() == name) return &c;
    }
    return nullptr;
}

static const adminv1::CommandField* admin_field_named(const adminv1::AdminCommand& command, const std::string& name) {
    for (const adminv1::CommandField& f : command.fields()) {
        if (f.name() == name) return &f;
    }
    return nullptr;
}

static bool one_line(const std::string& s) { return !s.empty() && s.find('\n') == std::string::npos && s.find('\r') == std::string::npos; }

static size_t calls_named(const Harness& h, uint32_t channel, size_t from, const char* cls, const char* name) {
    size_t n = 0;
    for (const fake::Delivered* d : chains_on(h, channel, from)) {
        for (const repl::RpcCall& c : calls_of(*d, cls)) n += c.rpc && std::string(c.rpc->name) == name;
    }
    return n;
}

/// The game time of the last ClientSetTime the client received from `from` on (the caller has stepped).
static std::optional<double> last_clock_game_time(const Harness& h, size_t from) {
    for (size_t i = from; i < h.got.size(); ++i) {
        for (const repl::RpcCall& c : calls_of(h.got[i], "AoCPlayerControllerBP_C")) {
            if (!c.rpc || std::string(c.rpc->name) != "ClientSetTime") continue;
            const repl::Value* v = repl::rpcf::value_of(*c.rpc, c.params, "NewGameTime");
            if (v) {
                if (const auto* d = v->get_if<double>()) return *d;
            }
        }
    }
    return std::nullopt;
}

static double stat_of(const PlayerSession& s, int64_t record) {
    const stats::CharacterStats* st = s.character_stats();
    const stats::StatValue* v = st ? st->find(record) : nullptr;
    return v ? static_cast<double>(v->value) : -1.0;
}

// ---- a real quest to command ------------------------------------------------------------------------------------------------------------------------------------

/// Two quests of the real content.db with an awake first objective (a GM start activates it), the quests and dialogue the world needs.
struct QuestPick {
    std::optional<content::QuestData> quest_data;
    std::optional<dialogue::Book>     dialogue;
    struct One {
        int64_t     quest = 0;
        int64_t     objective = 0;
        std::string name;
    };
    One first, second;

    bool load(std::string* why) {
        auto db = content::ContentDb::open(real_db_path(), *why);
        if (!db) return false;
        auto d = db->dialogue_data(*why);
        if (!d) return false;
        auto q = db->quest_data(*why);
        if (!q) return false;
        for (const auto& [guid, row] : q->quests) {
            if (row.disabled || !row.default_activate || row.objectives.empty()) continue;
            if (!row.objectives.front().awake) continue;
            One* slot = first.quest == 0 ? &first : (second.quest == 0 ? &second : nullptr);
            if (!slot) break;
            slot->quest = guid;
            slot->objective = row.objectives.front().guid;
            slot->name = row.name;
        }
        if (first.quest == 0 || second.quest == 0) {
            *why = "the content.db has fewer than two quests that start with an awake objective";
            return false;
        }
        quest_data = std::move(*q);
        dialogue.emplace(std::move(*d));
        return true;
    }
};

/// The quest service in memory (the session's worker polls it; a start's save is read back by a relog, which these tests do not do).
struct QuestStub : svc::QuestApi {
    svc::QuestLogResult load_log(const std::string& id) override {
        std::lock_guard<std::mutex> lock(mu);
        svc::QuestLogResult r;
        r.status = svc::CallStatus::Ok;
        r.log = logs[id];
        return r;
    }
    svc::CallStatus save_log(const std::string& id, const svc::SavedQuestLog& log) override {
        std::lock_guard<std::mutex> lock(mu);
        logs[id] = log;
        ++saves;
        return svc::CallStatus::Ok;
    }
    svc::CallStatus take_commands(const std::string&, std::vector<svc::QuestCommand>&) override { return svc::CallStatus::Ok; }

    std::mutex mu;
    std::map<std::string, svc::SavedQuestLog> logs;
    size_t saves = 0;
};

// ---- the list ---------------------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_admin_command_list_is_complete() {
    std::printf("the GM command list: every command the server offers, with its fields\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    Admin a(h);
    const std::vector<adminv1::AdminCommand> commands = admin_command_list(a);
    CHECK(!commands.empty(), "ListCommands answers with the command list");
    if (commands.empty()) return;
    CHECK(commands.size() >= 48, "the list holds the travel tools, the NPC actions and the game-master test commands (48 at least)");
    std::set<std::string> names;
    for (const adminv1::AdminCommand& c : commands) CHECK(names.insert(c.name()).second, (std::string("the name ") + c.name() + " is in the list once").c_str());
    // every WorldAdminService method the server had before this change is still a command
    for (const char* name : {"list-players", "list-places", "teleport", "speed", "give-money", "give-item", "place-station", "remove-station", "finish-jobs", "teach-recipe",
                             "forget-recipe", "list-taught-recipes", "reset-tutorials", "weapon-xp", "npc-kill", "npc-respawn", "npc-reset", "npc-heal", "npc-despawn", "npc-move"}) {
        CHECK(admin_command_named(commands, name) != nullptr, (std::string("the existing command ") + name + " is in the list").c_str());
    }
    // and the game-master test commands of this change
    for (const char* name : {"heal", "set-health", "set-mana", "revive", "kill", "give-experience", "start-quest", "complete-quest", "complete-objective", "reset-quests",
                             "clear-cooldowns", "give-mount", "set-time", "node-xp", "set-max-health", "set-max-mana", "set-max-stamina", "set-stamina", "unkillable", "invulnerable",
                             "infinite-stamina", "set-consumption", "set-cooldowns", "set-level", "gm-state", "set-mayor", "give-node-currency"}) {
        CHECK(admin_command_named(commands, name) != nullptr, (std::string("the test command ") + name + " is in the list").c_str());
    }
    bool descriptions = true, groups = true, labels = true, rules = true, character_fields = true;
    for (const adminv1::AdminCommand& c : commands) {
        descriptions = descriptions && !c.description().empty() && c.description().back() == '.';
        groups = groups && !c.group().empty();
        std::set<std::string> field_names;
        for (const adminv1::CommandField& f : c.fields()) {
            labels = labels && !f.name().empty() && !f.label().empty() && !f.hint().empty() && f.type() != adminv1::COMMAND_FIELD_TYPE_UNSPECIFIED && field_names.insert(f.name()).second;
            rules = rules && (!f.has_minimum() || !f.has_maximum() || f.minimum() <= f.maximum()) && (f.type() != adminv1::COMMAND_FIELD_TYPE_CHOICE || f.choices_size() > 0);
        }
        if (c.acts_on_character()) {
            const adminv1::CommandField* f = admin_field_named(c, "character");
            character_fields = character_fields && f && f->type() == adminv1::COMMAND_FIELD_TYPE_CHARACTER && f->required();
        }
    }
    CHECK(descriptions, "every command has a one-sentence description");
    CHECK(groups, "every command has a group");
    CHECK(labels, "every field has a name, a label, a hint, a type, and no field name is used twice in a command");
    CHECK(rules, "every range is ordered and every choice has values");
    CHECK(character_fields, "every command that acts on a character has a required character field");
    const adminv1::AdminCommand* set_health = admin_command_named(commands, "set-health");
    const adminv1::CommandField* character = set_health ? admin_field_named(*set_health, "character") : nullptr;
    const adminv1::CommandField* value = set_health ? admin_field_named(*set_health, "value") : nullptr;
    CHECK(set_health && set_health->acts_on_character() && character && character->type() == adminv1::COMMAND_FIELD_TYPE_CHARACTER && value &&
              value->type() == adminv1::COMMAND_FIELD_TYPE_NUMBER && value->required() && value->has_minimum() && value->minimum() == 0,
          "set-health's example entry: a required character and a number value from 0");
    const adminv1::AdminCommand* teleport = admin_command_named(commands, "teleport");
    CHECK(teleport && admin_field_named(*teleport, "place") && admin_field_named(*teleport, "x") && admin_field_named(*teleport, "y") && admin_field_named(*teleport, "z") &&
              !admin_field_named(*teleport, "place")->required(),
          "teleport's entry: a place and a point, each optional (one of them is needed at run time)");
}
AOC_REGISTER_TEST(test_gm_admin_command_list_is_complete);

// ---- the run call's field rules ----------------------------------------------------------------------------------------------------------------------------------

static void test_gm_admin_run_checks_every_field() {
    std::printf("the run call: every field is checked against the list's rules before anything runs\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    CHECK(run("no-such-command", {}).status == GmStatus::InvalidArgument, "an unknown command is refused");
    CHECK(run("heal", {}).message.find("required") != std::string::npos, "a missing required field is refused, and the answer says so");
    CHECK(run("heal", {{"character", "cyb"}, {"colour", "red"}}).status == GmStatus::InvalidArgument,
          "a field the command does not have is refused (the caller's map is not trusted)");
    CHECK(run("speed", {{"character", "cyb"}, {"multiplier", "fast"}}).message.find("number") != std::string::npos, "a number that is not one is refused");
    CHECK(run("speed", {{"character", "cyb"}, {"multiplier", "11"}}).message.find("0.5 to 10") != std::string::npos, "a number outside the list's range is refused");
    CHECK(run("give-item", {{"character", "cyb"}, {"item", "anything"}, {"rarity", "Purple"}}).message.find("must be one of") != std::string::npos,
          "a choice that is not one of the list's values is refused");
    const GmRunResult nobody = run("heal", {{"character", "nobody"}});
    std::printf("  [info] heal on nobody: status %d, \"%s\"\n", static_cast<int>(nobody.status), nobody.message.c_str());
    CHECK(nobody.status == GmStatus::NotFound && nobody.message.find("not in the world") != std::string::npos, "a character that is not in the world is answered \"not in the world\"");
    // a command whose fields are all right is accepted, and a field a form leaves empty counts as no value
    CHECK(run("speed", {{"character", "cyb"}, {"multiplier", "2"}}).status == GmStatus::Ok, "a correct field set is accepted");
    CHECK(run("give-item", {{"character", "cyb"}, {"item", "anything"}, {"rarity", ""}}).message.find("must be one of") == std::string::npos,
          "an empty value is no value, not a choice to check");
    // every command of the list refuses a field it does not have, and accepts its own fields as its types say (the list is the only source of names)
    for (const gma::AdminCommand& c : gma::admin_commands()) {
        if (c.fields.empty()) continue;
        const GmRunResult wrong = run(c.name.c_str(), {{"not-a-field", "1"}});
        CHECK(wrong.status == GmStatus::InvalidArgument && wrong.message.find("has no field") != std::string::npos,
              (std::string("the command ") + c.name + " refuses a field it does not have").c_str());
    }
}
AOC_REGISTER_TEST(test_gm_admin_run_checks_every_field);

static void test_gm_admin_every_listed_command_is_dispatched() {
    std::printf("the run call: every command in the list reaches its handler\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    bool all = true;
    for (const gma::AdminCommand& c : gma::admin_commands()) {
        const GmRunResult r = travel.run_command(c.name, {}, "the test");
        // with no fields the command is refused for its required fields (or it runs: list-players, list-places); never as an unknown command
        const bool known = r.message.find("no command is named") == std::string::npos && r.message.find("no command is named \"" + c.name) == std::string::npos;
        if (!known) std::printf("  [info] %s: %s\n", c.name.c_str(), r.message.c_str());
        all = all && known;
    }
    CHECK(all, "every command the list shows is one the run call knows (no list entry without a handler)");
    CHECK(travel.run_command("heal", {{"character", "cyb"}}, "the test").status == GmStatus::Ok, "and a command from the list runs (heal)");
    CHECK(gma::find_command("HeAl") != nullptr && gma::find_command("heal") == gma::find_command("HeAl"), "a command's name is matched without case");
    CHECK(gma::find_command("no-such-command") == nullptr, "a name that is not in the list is not found");
}
AOC_REGISTER_TEST(test_gm_admin_every_listed_command_is_dispatched);

static void test_gm_admin_run_over_the_admin_api() {
    std::printf("the admin API: RunCommand behind the token, applied on the network thread\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    Admin a(h);
    const GoodPosition start = h.s->movement().good();
    {
        grpc::ClientContext ctx;   // no token
        adminv1::RunCommandRequest rq;
        rq.set_command("list-players");
        adminv1::RunCommandResponse rs;
        const grpc::Status s = a.via_net_thread([&] { return a.stub->RunCommand(&ctx, rq, &rs); });
        CHECK(s.error_code() == grpc::StatusCode::UNAUTHENTICATED, "a run with no token is refused (Unauthenticated)");
    }
    const AdminRun listed = admin_run(a, "list-players", {});
    CHECK(listed.status.ok() && listed.response.result().find("cyb") != std::string::npos && one_line(listed.response.result()), "RunCommand runs list-players and answers one line");
    CHECK(!a.directory_off_thread, "(the run was applied on the network thread)");
    const AdminRun moved = admin_run(a, "teleport", {{"character", "cyb"}, {"place", "joeva"}});
    const world::CityNodeInfo* joeva = g_nodes->by_name("Joeva");
    CHECK(moved.status.ok() && moved.response.character() == "cyb" && joeva && near_to(h.s->movement().good().x, joeva->x, 0.01),
          "RunCommand runs teleport to a place: the player moved");
    CHECK(moved.response.result().find("moved") != std::string::npos && one_line(moved.response.result()), "... and the answer is one plain line");
    const AdminRun bad = admin_run(a, "speed", {{"character", "cyb"}, {"multiplier", "99"}});
    CHECK(bad.status.error_code() == grpc::StatusCode::INVALID_ARGUMENT, "a bad field is InvalidArgument over the API, the same check as the direct call");
    CHECK(near_to(h.s->movement().good().x, joeva->x, 0.01), "(the refused run changed nothing)");
    const AdminRun nobody = admin_run(a, "heal", {{"character", "nobody"}});
    CHECK(nobody.status.error_code() == grpc::StatusCode::NOT_FOUND && nobody.status.error_message().find("not in the world") != std::string::npos,
          "an unknown character is NotFound, saying it is not in the world");
    CHECK(!a.directory_off_thread, "(no run touched the sessions off the network thread)");
}
AOC_REGISTER_TEST(test_gm_admin_run_over_the_admin_api);

// ---- the character commands -------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_admin_heal_and_set_values() {
    std::printf("heal, set-health and set-mana: the stats and the client's ability update\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    const double max_health = stat_of(*h.s, content::kGuidMaxHealth), max_mana = stat_of(*h.s, content::kGuidMaxMana);
    CHECK(max_health > 0 && max_mana > 0, "(the character has Health and Mana)");
    const size_t from = h.got.size();
    CHECK(run("set-health", {{"character", "cyb"}, {"value", "10"}}).status == GmStatus::Ok, "set-health sets Health");
    CHECK(near_to(stat_of(*h.s, content::kGuidHealth), 10.0, 0.01), "the session's Health is 10");
    h.step();
    CHECK(!chains_on(h, h.pawn_ch, from).empty(), "the client is sent the ability update of the Health change");
    CHECK(run("set-mana", {{"character", "cyb"}, {"value", "5"}}).status == GmStatus::Ok, "set-mana sets Mana");
    CHECK(near_to(stat_of(*h.s, content::kGuidMana), 5.0, 0.01), "the session's Mana is 5");
    const GmRunResult heal = run("heal", {{"character", "cyb"}});
    CHECK(heal.status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidHealth), max_health, 0.01) && near_to(stat_of(*h.s, content::kGuidMana), max_mana, 0.01),
          "heal puts Health and Mana back to their maximum");
    CHECK(heal.message.find("full Health and Mana") != std::string::npos, "... and says so in one line");
    CHECK(run("set-health", {{"character", "cyb"}, {"value", "9999999"}}).status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidHealth), max_health, 0.01),
          "a Health above the maximum is held at the maximum");
    CHECK(run("set-health", {{"character", "cyb"}, {"value", "-1"}}).status == GmStatus::InvalidArgument, "a Health below the list's range is refused");
    CHECK(run("set-health", {{"character", "cyb"}, {"value", "many"}}).status == GmStatus::InvalidArgument, "a Health that is not a number is refused");
    // a dead character is refused by both, and the revive is the door
    CHECK(run("kill", {{"character", "cyb"}}).status == GmStatus::Ok && h.s->dead(), "(the character is dead for the next check)");
    CHECK(run("heal", {{"character", "cyb"}}).status == GmStatus::FailedPrecondition && run("heal", {{"character", "cyb"}}).message.find("dead") != std::string::npos,
          "a dead character is not healed: it is revived first");
    CHECK(run("revive", {{"character", "cyb"}}).status == GmStatus::Ok && !h.s->dead(), "(revived afterward)");
}
AOC_REGISTER_TEST(test_gm_admin_heal_and_set_values);

static void test_gm_admin_kill_and_revive() {
    std::printf("kill and revive: the death's frames and the respawn's correction\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    const size_t from = h.got.size();
    const GmRunResult killed = run("kill", {{"character", "cyb"}});
    CHECK(killed.status == GmStatus::Ok && h.s->dead() && h.s->deaths() == 1, "kill kills the character (one death)");
    CHECK(killed.message.find("was killed") != std::string::npos, "... and says so");
    h.run(milliseconds(100));
    CHECK(calls_named(h, h.pc_ch, from, "AoCPlayerControllerBP_C", "ClientRestart") > 0, "the client is sent the death's ClientRestart");
    CHECK(calls_named(h, h.pawn_ch, from, "PlayerPawn_C", "ClientSetLastDeathLocation") > 0, "... and where it fell");
    const GmRunResult dead_again = run("kill", {{"character", "cyb"}});
    CHECK(dead_again.status == GmStatus::FailedPrecondition && dead_again.message.find("dead already") != std::string::npos, "killing a dead character is refused");
    const size_t before_revive = h.got.size();
    const GmRunResult revived = run("revive", {{"character", "cyb"}});
    CHECK(revived.status == GmStatus::Ok && !h.s->dead() && h.s->respawns() == 1, "revive brings it back (one respawn)");
    CHECK(revived.message.find("came back at") != std::string::npos && one_line(revived.message), "... at a named place, in one line");
    CHECK(near_to(stat_of(*h.s, content::kGuidHealth), stat_of(*h.s, content::kGuidMaxHealth), 0.01) &&
              near_to(stat_of(*h.s, content::kGuidMana), stat_of(*h.s, content::kGuidMaxMana), 0.01),
          "the revived character has full Health and Mana");
    h.run(milliseconds(100));
    CHECK(corrections_on(h, h.pawn_ch, before_revive, "PlayerPawn_C") > 0, "the client is sent the respawn correction");
    CHECK(run("revive", {{"character", "cyb"}}).status == GmStatus::FailedPrecondition, "reviving a living character is refused");
}
AOC_REGISTER_TEST(test_gm_admin_kill_and_revive);

static void test_gm_admin_give_experience() {
    std::printf("give-experience: the total, the level it crosses and the client's frames\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    CHECK(h.s->progress().level == 1 && h.s->progress().xp == 0, "(a new character is at level 1, 0 XP)");
    const size_t from = h.got.size();
    const GmRunResult r = run("give-experience", {{"character", "cyb"}, {"amount", "350"}});
    CHECK(r.status == GmStatus::Ok && h.s->progress().xp == 350, "give-experience adds 350 XP");
    CHECK(h.s->progress().level == 2 && h.s->levels_gained() == 1, "it crosses level 2 (the content.db's curve reaches it at 300)");
    CHECK(r.message.find("level 2") != std::string::npos && one_line(r.message), "... and the answer says which level it reached");
    h.run(milliseconds(100));
    CHECK(!chains_on(h, h.pc_ch, from).empty() || !chains_on(h, h.pawn_ch, from).empty(), "the client is sent the experience and level frames");
    CHECK(run("give-experience", {{"character", "cyb"}, {"amount", "0"}}).status == GmStatus::InvalidArgument, "0 experience is outside the list's range");
    CHECK(run("give-experience", {{"character", "nobody"}, {"amount", "1"}}).status == GmStatus::NotFound, "an unknown character is NotFound");
}
AOC_REGISTER_TEST(test_gm_admin_give_experience);

/// The last ClientShowCurrencyCallout the client got in `got[from..]`: its currency tier and its delta.
static std::optional<std::pair<int64_t, int64_t>> last_currency_callout(const Harness& h, size_t from) {
    std::optional<std::pair<int64_t, int64_t>> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        for (const repl::RpcCall& c : calls_of(h.got[i], "AoCPlayerControllerBP_C")) {
            if (!c.rpc || std::string(c.rpc->name) != "ClientShowCurrencyCallout") continue;
            const auto tier = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "CurrencyTierDefGuid"), 0);
            const auto delta = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "Delta"), 0);
            if (tier && delta) out = std::make_pair(*tier, *delta);
        }
    }
    return out;
}

static void test_gm_admin_give_node_currency() {
    std::printf("give-node-currency: the node currency in the purse, the client's callout, the cap and the refusals\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    const int64_t node = items::kNodeCurrency;
    const int64_t copper = h.s->wallet().copper();
    const gma::AdminCommand* def = gma::find_command("give-node-currency");
    CHECK(def != nullptr && def->acts_on_character && def->group == "items" && def->fields.size() == 2 && def->fields[0].name == "character" && def->fields[1].name == "amount" &&
              def->fields[1].required && def->fields[1].has_minimum && def->fields[1].minimum == 1 && def->fields[1].has_maximum && def->fields[1].maximum == 1e13,
          "the command is in the list beside give-money: a character and an amount from 1 to 10,000,000,000,000");
    CHECK(h.s->wallet().balance(node) == 0, "(the character holds no node currency)");
    const size_t from = h.got.size();
    const GmRunResult r = run("give-node-currency", {{"character", "cyb"}, {"amount", "5000"}});
    h.run(milliseconds(100));
    CHECK(r.status == GmStatus::Ok && h.s->wallet().balance(node) == 5000 && h.s->wallet().copper() == copper, "5,000 node currency is added to the purse and the copper is as it was");
    CHECK(r.message.find("+5000 node currency") != std::string::npos && r.message.find("holds 5000") != std::string::npos && r.message.find("was 0") != std::string::npos && one_line(r.message),
          "the answer is one line: what was added, what the purse holds and what it held");
    const auto callout = last_currency_callout(h, from);
    CHECK(calls_named(h, h.pc_ch, from, "AoCPlayerControllerBP_C", "ClientShowCurrencyCallout") == 1 && callout && callout->first == items::kNodeCurrencyTier && callout->second == 5000,
          "the client is shown one callout in the node currency tier, for +5000");
    CHECK(run("give-node-currency", {{"character", "cyb"}, {"amount", "250"}}).status == GmStatus::Ok && h.s->wallet().balance(node) == 5250, "a second grant adds to the first");
    // what the command refuses changes nothing
    CHECK(run("give-node-currency", {{"character", "cyb"}, {"amount", "0"}}).status == GmStatus::InvalidArgument, "an amount of 0 is outside the list's range");
    CHECK(run("give-node-currency", {{"character", "cyb"}, {"amount", "-5"}}).status == GmStatus::InvalidArgument, "a negative amount is outside the list's range");
    CHECK(run("give-node-currency", {{"character", "cyb"}, {"amount", "lots"}}).status == GmStatus::InvalidArgument, "an amount that is no number is refused");
    CHECK(run("give-node-currency", {{"character", "cyb"}, {"amount", "10000000000001"}}).status == GmStatus::InvalidArgument, "an amount over 10,000,000,000,000 is outside the list's range");
    CHECK(run("give-node-currency", {{"character", "cyb"}}).message.find("required") != std::string::npos, "a missing amount is refused, and the answer says so");
    CHECK(run("give-node-currency", {{"character", "nobody"}, {"amount", "10"}}).status == GmStatus::NotFound, "a character that is not in the world is NotFound");
    CHECK(h.s->wallet().balance(node) == 5250 && h.s->wallet().copper() == copper, "(the refusals changed nothing)");
    // the cap is the tier's largest quantity: a grant past it adds what fits, a full purse refuses
    const int64_t cap = items::kNodeCurrencyCap;
    CHECK(run("give-node-currency", {{"character", "cyb"}, {"amount", std::to_string(cap - 5250 - 5)}}).status == GmStatus::Ok && h.s->wallet().balance(node) == cap - 5, "a grant up to 5 below the cap is given whole");
    const GmRunResult past = run("give-node-currency", {{"character", "cyb"}, {"amount", "100"}});
    CHECK(past.status == GmStatus::Ok && h.s->wallet().balance(node) == cap && past.message.find("+5 node currency") != std::string::npos && past.message.find("full") != std::string::npos,
          "a grant past the cap adds only the 5 that fit, and the answer says the purse is full");
    const GmRunResult full = run("give-node-currency", {{"character", "cyb"}, {"amount", "1"}});
    CHECK(full.status == GmStatus::FailedPrecondition && full.message.find("full") != std::string::npos && h.s->wallet().balance(node) == cap, "at the cap a grant is refused: the purse is full");
}
AOC_REGISTER_TEST(test_gm_admin_give_node_currency);

static void test_gm_admin_clear_cooldowns() {
    std::printf("clear-cooldowns: a running cooldown ends and the pawn's Cooldowns follow\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    // the Dodge, triggered as the client triggers it on the pawn's ability component (a test character has not bought its rank: the GM teach gives it before the runtime is made)
    h.s->teach_ability(kDodgeAbility);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    h.s->set_current_value(content::kGuidStamina, 100.0f);
    h.client_sends({h.client.actor(h.pawn_ch, trigger_on(h, h.s->bootstrap().setup().guids.ability, kDodgeAbility, 1), true)});
    h.run(milliseconds(300));
    CHECK(h.s->ability_triggers() > 0, "(the Dodge trigger reached the session)");
    CHECK(h.s->abilities() && h.s->abilities()->dodge_cooldown_until() >= 0, "(the Dodge started its cooldown)");
    const size_t from = h.got.size();
    const GmRunResult cleared = run("clear-cooldowns", {{"character", "cyb"}});
    CHECK(cleared.status == GmStatus::Ok && h.s->abilities()->dodge_cooldown_until() < 0 && h.s->pipeline()->cooldowns_running() == 0,
          "clear-cooldowns ends every running cooldown");
    CHECK(cleared.message.find("cooldown group") != std::string::npos, "... and says how many");
    h.step();
    CHECK(!chains_on(h, h.pawn_ch, from).empty(), "the client is sent the ability update with the Cooldowns removed");
    CHECK(run("clear-cooldowns", {{"character", "cyb"}}).status == GmStatus::FailedPrecondition, "a character with no cooldown gets a FailedPrecondition");
}
AOC_REGISTER_TEST(test_gm_admin_clear_cooldowns);

static void test_gm_admin_give_mount() {
    std::printf("give-mount: the mount item lands in the bag\n");
    const std::string mount_name = "Mount_Grounded_Horse_0";
    const int64_t mount_item = g_other_mount_record;
    CHECK(mount_item != 0, "(the real data has the horse mount)");
    if (mount_item == 0) return;
    std::vector<svc::InventoryItem> items = kit();
    items.erase(std::remove_if(items.begin(), items.end(), [](const svc::InventoryItem& item) { return item.item_record_id == g_other_mount_record; }), items.end());
    Harness h(cyb_record(items), on_the_ground, {{mount_item, mount_name}});   // (the bag is the kit's; the horse's item row is added to the small content.db)
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    const size_t before = h.s->inventory().items().size();
    const GmRunResult r = run("give-mount", {{"character", "cyb"}, {"mount", mount_name}});
    size_t count = 0;
    for (const svc::InventoryItem& item : h.s->inventory().items()) count += item.item_record_id == mount_item ? 1 : 0;
    CHECK(r.status == GmStatus::Ok && count == 1 && h.s->inventory().items().size() == before + 1, "give-mount puts the mount item in the bag");
    CHECK(r.message.find("summon it") != std::string::npos && one_line(r.message), "... and says it is summoned as any mount");
    CHECK(run("give-mount", {{"character", "cyb"}, {"mount", "NoSuchMount"}}).status == GmStatus::NotFound, "an unknown mount is NotFound");
    CHECK(run("give-mount", {{"character", "nobody"}, {"mount", mount_name}}).status == GmStatus::NotFound, "an unknown character is NotFound");
}
AOC_REGISTER_TEST(test_gm_admin_give_mount);

// ---- the quest commands ------------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_admin_quest_commands() {
    std::printf("start-quest, complete-objective, complete-quest and reset-quests on the real quests\n");
    std::string why;
    QuestPick pick;
    const bool have = pick.load(&why);
    CHECK(have, "the real content.db has a quest with an awake first objective");
    if (!have) {
        std::printf("  [info] %s\n", why.c_str());
        return;
    }
    QuestStub api;
    qs::QuestWorker::Config wc;
    wc.poll_interval = milliseconds(20);
    auto worker = std::make_unique<qs::QuestWorker>(api, wc);
    svc::Character record = cyb_on_the_ground();
    record.quest_log = svc::SavedQuestLog{};
    Harness h(record, [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_dialogue(std::move(*pick.dialogue));
        w.set_quests(qs::QuestBook(std::move(*pick.quest_data)));
        w.set_quest_worker(worker.get());
    });
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    CHECK(h.s->quests_on(), "(the quest log loaded and the quests are on)");
    const size_t from = h.got.size();
    const GmRunResult started = run("start-quest", {{"character", "cyb"}, {"quest", pick.first.name}, {"bypass", "yes"}});
    CHECK(started.status == GmStatus::Ok && h.s->quest_log().find(pick.first.quest) != nullptr, "start-quest takes the quest (its rules bypassed)");
    CHECK(started.message.find("started " + pick.first.name) != std::string::npos && one_line(started.message), "... and answers one line");
    h.settle();
    CHECK(h.got.size() > from, "the client is sent the quest component's update");
    const GmRunResult objective = run("complete-objective", {{"character", "cyb"}, {"objective", std::to_string(pick.first.objective)}});
    CHECK(objective.status == GmStatus::Ok, "complete-objective completes the quest's active objective");
    const qs::QuestInstance* instance = h.s->quest_log().find(pick.first.quest);
    const bool completed_objective = instance && !instance->objectives.empty() && instance->objectives.front().completed;
    CHECK(completed_objective || h.s->quest_log().completions(pick.first.quest) > 0, "... the objective (or the quest it completes) is done");
    CHECK(run("complete-objective", {{"character", "cyb"}, {"objective", std::to_string(pick.first.objective)}}).status == GmStatus::FailedPrecondition,
          "a completed objective cannot be completed again");
    CHECK(run("complete-objective", {{"character", "cyb"}, {"objective", "42"}}).status == GmStatus::NotFound, "an objective no quest of the character has is NotFound");
    CHECK(run("complete-quest", {{"character", "cyb"}, {"quest", pick.second.name}}).status == GmStatus::NotFound, "completing a quest the character has not taken is NotFound");
    CHECK(run("start-quest", {{"character", "cyb"}, {"quest", pick.second.name}, {"bypass", "yes"}}).status == GmStatus::Ok, "(the second quest is taken)");
    const GmRunResult finished = run("complete-quest", {{"character", "cyb"}, {"quest", pick.second.name}});
    CHECK(finished.status == GmStatus::Ok && h.s->quest_log().completions(pick.second.quest) > 0, "complete-quest finishes it and counts the completion");
    CHECK(finished.message.find("completed " + pick.second.name) != std::string::npos, "... and answers one line");
    const size_t finished_before = h.s->quest_log().completed().size();
    CHECK(run("reset-quests", {{"character", "cyb"}}).status == GmStatus::Ok && finished_before > 0, "reset-quests forgets the finished quests");
    CHECK(h.s->quest_log().completed().empty(), "... the completed list is empty");
    CHECK(run("start-quest", {{"character", "cyb"}, {"quest", "No Such Quest"}, {"bypass", "yes"}}).status == GmStatus::NotFound, "an unknown quest is NotFound");
}
AOC_REGISTER_TEST(test_gm_admin_quest_commands);

// ---- the world commands -----------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_admin_time_of_day() {
    std::printf("set-time: the world clock and the ClientSetTime the players get\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return travel.run_command(command, fields, "the test"); };
    const size_t from = h.got.size();
    const GmRunResult evening = run("set-time", {{"hour", "20"}});
    CHECK(evening.status == GmStatus::Ok && near_to(h.fx.world->day_clock().hour(h.fx.world->world_clock()), 20.0, 0.01),
          "set-time puts the world clock at the hour asked for");
    CHECK(evening.message.find("8:00 PM") != std::string::npos && evening.message.find("1 player") != std::string::npos, "... and says the hour and how many players were told");
    h.run(milliseconds(100));
    const std::optional<double> game_time = last_clock_game_time(h, from);
    const auto hour_of = [](double t) { double hour = std::fmod(t, 86400.0) / 3600.0; return hour < 0 ? hour + 24 : hour; };
    CHECK(game_time && near_to(hour_of(*game_time), 20.0, 0.05), "the client's ClientSetTime carries the new game time");
    CHECK(run("set-time", {{"hour", "24"}}).status == GmStatus::Ok && near_to(h.fx.world->day_clock().hour(h.fx.world->world_clock()), 0.0, 0.01), "24 is midnight");
    CHECK(run("set-time", {{"hour", "25"}}).status == GmStatus::InvalidArgument, "an hour outside the list's range is refused");
    CHECK(run("set-time", {{"hour", "seven"}}).status == GmStatus::InvalidArgument, "an hour that is not a number is refused");
}
AOC_REGISTER_TEST(test_gm_admin_time_of_day);

namespace {

/// A node control that only remembers what it was asked (the node service itself is not this test's).
struct RecordingNodeControl : world::NodeControl {
    std::string node;
    int64_t     amount = 0;
    size_t      calls = 0;
    void set_level(const std::string&, int, bool, const std::string&) override {}
    void add_experience(const std::string& n, int64_t a, const std::string&) override {
        node = n;
        amount = a;
        ++calls;
    }
    void node_data(const std::string&, const std::string&) override {}
    void clock(const std::string&) override {}
    void advance_clock(int64_t, const std::string&) override {}
};

}  // namespace

static void test_gm_admin_node_xp() {
    std::printf("node-xp: the city node service is asked with the node and the amount\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    RecordingNodeControl control;
    h.fx.world->set_node_control(&control);
    GmTravel travel = make_travel(h);
    const GmRunResult r = travel.run_command("node-xp", {{"node", "Joeva"}, {"amount", "1200"}}, "the test");
    CHECK(r.status == GmStatus::Ok && control.calls == 1 && control.node == "Joeva" && control.amount == 1200, "node-xp asks the node service once, with the node and the amount");
    CHECK(r.message.find("1200") != std::string::npos && one_line(r.message), "... and answers one line");
    CHECK(travel.run_command("node-xp", {{"node", "Joeva"}, {"amount", "0"}}, "the test").status == GmStatus::InvalidArgument, "0 XP is outside the list's range");
    h.fx.world->set_node_control(nullptr);
    CHECK(travel.run_command("node-xp", {{"node", "Joeva"}, {"amount", "1"}}, "the test").status == GmStatus::FailedPrecondition, "a world without the node service refuses it");
}
AOC_REGISTER_TEST(test_gm_admin_node_xp);

// ---- set-mayor ------------------------------------------------------------------------------------------------------------------------------------------------------

namespace {

/// The node writer with short pauses: a test waits for its answers.
world::NodeStateWriter::Config quick_node_writer() {
    world::NodeStateWriter::Config c;
    c.retry_first = std::chrono::milliseconds(5);
    c.retry_max = std::chrono::milliseconds(20);
    c.load_every = std::chrono::milliseconds(5);
    c.flush_pause = std::chrono::milliseconds(5);
    return c;
}

/// cyb (account 3) a citizen of Joeva.  `stored`: the nodes are kept by a node state service in memory (the writer's thread makes its calls, a change answers on a later tick);
/// otherwise they are in memory only and a change is the node's at once.  `elections` false: a world that holds no elections.
struct MayorRig {
    Harness                               h;
    aoc::worldd::tests::FakeNodeStore     store;
    std::atomic<bool>                     hold{false};   // the store's saves wait while this is set
    world::Elections*                     el = nullptr;
    int64_t                               joeva = 0, aela = 0;
    world::ElectionPerson                 me;
    size_t                                saves_before = 0;   // the saves the store had made before the test's own change

    explicit MayorRig(bool stored, bool elections = true) : h(cyb_on_the_ground(), on_the_ground) {
        h.play();
        const world::CityNodeInfo* j = g_nodes->by_name("Joeva");
        const world::CityNodeInfo* a = g_nodes->by_name("New Aela");
        joeva = j ? j->guid : 0;
        aela = a ? a->guid : 0;
        me = world::ElectionPerson{h.record.account_id, h.record.id, "cyb", 1000};
        if (!elections) return;
        if (stored) {
            world::Elections seed{world::ElectionRules{}};
            seed.set_citizen(joeva, me);
            svc::NodeState s = world::to_node_state(joeva, *seed.node(joeva), 1);
            store.citizens[joeva] = s.citizens;
            s.citizens.clear();
            store.put(s);
            store.before_save = [this](int64_t) {
                while (hold) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            };
            h.fx.world->set_node_state_api(&store, quick_node_writer());
            h.fx.world->set_elections(world::ElectionRules{}, "");
            h.fx.world->flush_node_state(std::chrono::seconds(3));   // (what the world itself queued at the start is stored: a test's own save is the next one the store sees)
            saves_before = store.save_log.size();
        } else {
            h.fx.world->set_elections(world::ElectionRules{}, "");
            if (h.fx.world->elections()) h.fx.world->elections()->set_citizen(joeva, me);
        }
        el = h.fx.world->elections();
    }
    ~MayorRig() { hold = false; }

    /// Steps the session and the world (a store's answer lands on the writer's thread and is taken on a tick) until `done`, for at most 3 s of real time.
    bool pump(const std::function<bool()>& done) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (!done()) {
            if (std::chrono::steady_clock::now() > until) return false;
            h.step();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return true;
    }
    bool no_mayor() const { return el && el->mayor_node(me.account) == 0 && el->node(joeva) && el->node(joeva)->mayor.account == 0; }
    int64_t stored_mayor() { return store.snapshot().count(joeva) ? store.snapshot().at(joeva).mayor.account : -1; }
};

}  // namespace

static void test_gm_admin_set_mayor() {
    std::printf("set-mayor: a citizen of a node in the world becomes its mayor, as an election's result does\n");
    MayorRig r(/*stored=*/false);
    CHECK(r.el && r.joeva != 0 && r.aela != 0 && r.no_mayor(), "(Joeva has cyb as a citizen and no mayor)");
    if (!r.el) return;
    GmTravel travel = make_travel(r.h);
    const auto run = [&](std::map<std::string, std::string> fields) { return travel.run_command("set-mayor", fields, "the test"); };
    // each refusal says why in one line and changes nothing
    GmRunResult x = run({{"node", "Nowhere"}, {"character", "cyb"}});
    CHECK(x.status == GmStatus::NotFound && x.message.find("Nowhere") != std::string::npos && one_line(x.message) && r.no_mayor(), "an unknown node: NotFound, naming it, and nothing is changed");
    x = run({{"node", "Joeva"}, {"character", "nobody"}});
    CHECK(x.status == GmStatus::NotFound && x.message.find("not in the world") != std::string::npos && r.no_mayor(), "a character who is not in the world: NotFound, nothing changed");
    x = run({{"node", "New Aela"}, {"character", "cyb"}});
    CHECK(x.status == GmStatus::FailedPrecondition && x.message.find("citizen") != std::string::npos && one_line(x.message) && r.no_mayor() && r.el->mayor_node(r.me.account) == 0,
          "a character who is no citizen of the node: FailedPrecondition, nothing changed");
    CHECK(run({{"character", "cyb"}}).status == GmStatus::InvalidArgument && r.no_mayor(), "a command with no node is refused by the list's own rules");
    CHECK(run({{"node", "Joeva"}}).status == GmStatus::InvalidArgument && r.no_mayor(), "... and so is one with no character");
    {
        MayorRig none(/*stored=*/false, /*elections=*/false);
        GmTravel bare = make_travel(none.h);
        const GmRunResult y = bare.run_command("set-mayor", {{"node", "Joeva"}, {"character", "cyb"}}, "the test");
        CHECK(none.h.fx.world->elections() == nullptr && y.status == GmStatus::FailedPrecondition && y.message.find("elections") != std::string::npos,
              "a world that holds no elections refuses it: FailedPrecondition");
    }
    // the citizen becomes the mayor (the character is named in any case)
    x = run({{"node", "Joeva"}, {"character", "CYB"}});
    CHECK(x.status == GmStatus::Ok && !x.pending && x.character == "cyb" && one_line(x.message) && x.message.find("Joeva") != std::string::npos, "a citizen of Joeva in the world: Ok, one line");
    const world::NodeElection* joeva = r.el->node(r.joeva);
    CHECK(joeva && joeva->mayor.account == r.me.account && joeva->mayor.name == "cyb" && joeva->mayor.character_id == r.h.record.id && r.el->mayor_node(r.me.account) == r.joeva,
          "... the node's mayor is the citizen, in the world's elections");
    CHECK(r.h.s->mayor_node() == r.joeva, "... and the session knows it, so the client's MayorNode follows (run_elections)");
    CHECK(run({{"node", "Verra_RVR_Joeva"}, {"character", "cyb"}}).status == GmStatus::Ok && r.el->mayor_node(r.me.account) == r.joeva, "the node's record name takes the same, and the mayor stays the mayor");
}
AOC_REGISTER_TEST(test_gm_admin_set_mayor);

static void test_gm_admin_set_mayor_stored() {
    std::printf("set-mayor: with the nodes in the node state service, the answer comes when the store has the change\n");
    MayorRig r(/*stored=*/true);
    CHECK(r.el && !r.h.fx.world->node_records_off() && r.no_mayor() && r.stored_mayor() == 0, "(the nodes are read: Joeva has cyb as a citizen and no mayor, in the world and in the store)");
    if (!r.el) return;
    GmTravel travel = make_travel(r.h);
    const auto asked = [&](GmTravel::GmRunDone done) { return travel.run_command("set-mayor", {{"node", "Joeva"}, {"character", "cyb"}}, "the test", std::move(done)); };
    std::optional<GmRunResult> answer;
    size_t answers = 0;
    r.hold = true;   // (the store keeps the save until it is let go)
    GmRunResult first = asked([&](const GmRunResult& f) {
        answer = f;
        ++answers;
    });
    CHECK(first.status == GmStatus::Ok && first.pending && !answer, "the run is pending while the store has the change");
    CHECK(r.no_mayor() && r.h.s->node_job_in_flight(), "... the world's node is the old one until the store answers, and the player's change is in flight");
    // a second change of the same player, before the first is stored, is refused at once and changes nothing
    std::optional<GmRunResult> second_answer;
    const GmRunResult second = asked([&](const GmRunResult& f) { second_answer = f; });
    CHECK(second.status == GmStatus::FailedPrecondition && !second.pending && !second_answer && one_line(second.message) && second.message.find("nothing was changed") != std::string::npos,
          "a second run before the first is stored is refused at once, in one line, and the first is not touched");
    CHECK(!answer && r.no_mayor() && r.h.s->node_job_in_flight(), "... the first is still out");
    r.hold = false;
    CHECK(r.pump([&] { return answer.has_value(); }), "the answer comes on a later tick");
    CHECK(answers == 1 && answer && answer->status == GmStatus::Ok && answer->command == "set-mayor" && answer->character == "cyb" && one_line(answer->message) &&
              answer->message.find("Joeva") != std::string::npos,
          "... once, Ok, naming the command, the character and the node");
    CHECK(r.el->mayor_node(r.me.account) == r.joeva && r.h.s->mayor_node() == r.joeva && !r.h.s->node_job_in_flight(), "the world's node has the mayor now, the session knows it, and nothing is in flight");
    CHECK(r.stored_mayor() == r.me.account, "the node's save reached the node store: its mayor is the citizen's account");
    {
        std::lock_guard<std::mutex> lock(r.store.mu());
        CHECK(r.store.save_log.size() == r.saves_before + 1 && r.store.save_log.back().node == r.joeva && r.store.save_log.back().thread != std::this_thread::get_id(),
              "... in one save, made on the writer's thread");
    }
    // a store that fails leaves the node as it was, and the run says so
    {
        MayorRig f(/*stored=*/true);
        GmTravel ft = make_travel(f.h);
        std::optional<GmRunResult> failed;
        {
            std::lock_guard<std::mutex> lock(f.store.mu());
            f.store.fail_saves = 1;
        }
        const GmRunResult pending = ft.run_command("set-mayor", {{"node", "Joeva"}, {"character", "cyb"}}, "the test", [&](const GmRunResult& r2) { failed = r2; });
        CHECK(pending.pending, "(the run is pending)");
        CHECK(f.pump([&] { return failed.has_value(); }), "a store that is down answers the run too");
        CHECK(failed && failed->status == GmStatus::FailedPrecondition && one_line(failed->message) && failed->message.find("nothing was changed") != std::string::npos,
              "... FailedPrecondition, saying nothing was changed");
        CHECK(f.no_mayor() && f.stored_mayor() == 0 && f.h.s->mayor_node() == 0, "... and the world, the store and the session are as they were");
        const GmRunResult again = ft.run_command("set-mayor", {{"node", "Joeva"}, {"character", "cyb"}}, "the test");   // (no callback: the answer waits for take_run)
        GmRunResult taken;
        CHECK(again.pending && again.ticket != 0 && f.pump([&] { return ft.take_run(again.ticket, taken); }) && taken.status == GmStatus::Ok && f.el->mayor_node(f.me.account) == f.joeva &&
                  f.stored_mayor() == f.me.account,
              "the next try works (a caller with no callback takes the answer with take_run)");
    }
    // the character leaves the world while the store has the change: the run is answered, and the world still applies what the store took
    {
        MayorRig g(/*stored=*/true);
        GmTravel gt = make_travel(g.h);
        std::optional<GmRunResult> left;
        g.hold = true;
        const GmRunResult pending = gt.run_command("set-mayor", {{"node", "Joeva"}, {"character", "cyb"}}, "the test", [&](const GmRunResult& r2) { left = r2; });
        CHECK(pending.pending && !left, "(the run is pending)");
        g.h.s.reset();
        CHECK(left.has_value() && left->status == GmStatus::FailedPrecondition && one_line(left->message) && left->message.find("left the world") != std::string::npos,
              "a session that ends with the change out answers the run at once (the run never waits for ever)");
        g.hold = false;
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < until && !(g.stored_mayor() == g.me.account && g.el->mayor_node(g.me.account) == g.joeva)) {
            g.h.fx.world->poll_node_state();   // (the session is gone: the world's thread takes the writer's answer and applies the change itself)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(g.stored_mayor() == g.me.account && g.el->mayor_node(g.me.account) == g.joeva, "... and the world applies what the store took");
    }
}
AOC_REGISTER_TEST(test_gm_admin_set_mayor_stored);

static void test_gm_admin_set_mayor_over_the_admin_api() {
    std::printf("set-mayor: RunCommand over gRPC, with the service token, the command list and the node's options\n");
    MayorRig r(/*stored=*/true);
    if (!r.el) return;
    Admin a(r.h);
    const std::vector<adminv1::AdminCommand> commands = admin_command_list(a);
    const adminv1::AdminCommand* c = admin_command_named(commands, "set-mayor");
    const adminv1::CommandField* node = c ? admin_field_named(*c, "node") : nullptr;
    const adminv1::CommandField* character = c ? admin_field_named(*c, "character") : nullptr;
    CHECK(c && c->acts_on_character() && c->group() == "nodes" && node && node->required() && node->has_options() && character && character->required() &&
              character->type() == adminv1::COMMAND_FIELD_TYPE_CHARACTER,
          "ListCommands has set-mayor (group nodes) with a required node that has options and a required character");
    const AdminRun refused = admin_run(a, "set-mayor", {{"node", "New Aela"}, {"character", "cyb"}});
    CHECK(refused.status.error_code() == grpc::StatusCode::FAILED_PRECONDITION && r.no_mayor() && r.stored_mayor() == 0, "a character who is no citizen of the node: FailedPrecondition, nothing changed");
    const AdminRun unknown = admin_run(a, "set-mayor", {{"node", "Nowhere"}, {"character", "cyb"}});
    CHECK(unknown.status.error_code() == grpc::StatusCode::NOT_FOUND && r.no_mayor(), "an unknown node: NotFound");
    const AdminRun gone = admin_run(a, "set-mayor", {{"node", "Joeva"}, {"character", "nobody"}});
    CHECK(gone.status.error_code() == grpc::StatusCode::NOT_FOUND && r.no_mayor(), "a character who is not in the world: NotFound");
    const AdminRun ok = admin_run_ticking(a, "set-mayor", {{"node", "Joeva"}, {"character", "cyb"}});
    CHECK(ok.status.ok() && ok.response.command() == "set-mayor" && ok.response.character() == "cyb" && one_line(ok.response.result()), "RunCommand answers when the store has the change");
    CHECK(r.el->mayor_node(r.me.account) == r.joeva && r.stored_mayor() == r.me.account, "... the world and the store have the mayor");
}
AOC_REGISTER_TEST(test_gm_admin_set_mayor_over_the_admin_api);

// ---- the log ----------------------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_admin_logging() {
    std::printf("the admin log: one line per run, with the command, the character, the fields and the result\n");
    std::ostringstream log;
    auto previous = spdlog::default_logger();
    auto logger = std::make_shared<spdlog::logger>("gm_admin", std::make_shared<spdlog::sinks::ostream_sink_mt>(log));
    logger->set_level(spdlog::level::info);
    spdlog::set_default_logger(logger);
    {
        Harness h(cyb_on_the_ground(), on_the_ground);
        h.play();
        GmTravel travel = make_travel(h);
        log.str("");
        const GmRunResult ok = travel.run_command("heal", {{"character", "cyb"}}, "worldctl");
        const GmRunResult refused = travel.run_command("heal", {{"character", "nobody"}}, "worldctl");
        const GmRunResult forged = travel.run_command("teleport", {{"character", "cyb"}, {"place", "Atlantis\n[forged] a line of the caller's"}}, "worldctl");
        CHECK(ok.status == GmStatus::Ok && refused.status == GmStatus::NotFound && forged.status == GmStatus::NotFound, "(the three runs did what they were asked)");
        std::istringstream in(log.str());
        std::string line;
        size_t runs = 0, heal_lines = 0, forged_lines = 0, token_lines = 0, ok_results = 0, refused_results = 0, forged_start_lines = 0;
        while (std::getline(in, line)) {
            if (line.find("[admin] run ") == std::string::npos) continue;
            ++runs;
            if (line.find("[admin] run heal ") != std::string::npos) ++heal_lines;
            if (line.find("[admin] run teleport ") != std::string::npos) ++forged_lines;
            if (line.find(kToken) != std::string::npos) ++token_lines;
            if (line.find("healed to full Health and Mana") != std::string::npos) ++ok_results;
            if (line.find("not in the world") != std::string::npos) ++refused_results;
            if (line.rfind("[forged]", 0) == 0) ++forged_start_lines;
        }
        CHECK(runs == 3, "three runs write three [admin] run lines");
        CHECK(heal_lines == 2 && forged_lines == 1, "each line names the command");
        CHECK(log.str().find("character=\"cyb\"") != std::string::npos && log.str().find("character=\"nobody\"") != std::string::npos, "each line names the character");
        CHECK(ok_results == 1 && refused_results >= 1, "each line carries the result, the refusals too");
        CHECK(forged_start_lines == 0 && log.str().find("Atlantis?[forged]") != std::string::npos, "a control character in a field is shown as '?' and cannot start a line");
        CHECK(token_lines == 0 && log.str().find("Bearer") == std::string::npos, "no token or login value ever reaches the log");
    }
    spdlog::set_default_logger(previous);
}
AOC_REGISTER_TEST(test_gm_admin_logging);

// ---- the admin mail step -----------------------------------------------------------------------------------------------------------------------------------------

namespace {

/// The character service's mails in memory: the store behind both of the command's ways.  `made` keeps every create it was asked for, with the character it named.
struct AdminMailSink : PositionSink {
    void save(const std::string&, const svc::Position&) override {}
    svc::MailsResult load_mails(const std::string& character_id) override {
        svc::MailsResult r;
        r.status = svc::CallStatus::Ok;
        const auto it = mails.find(character_id);
        if (it != mails.end()) r.mails = it->second;
        return r;
    }
    svc::MailResult create_mail(const std::string& character_id, const svc::NewMail& mail) override {
        ++creates;
        made.emplace_back(character_id, mail);
        svc::MailResult r;
        if (refuse != svc::CallStatus::Ok) {
            r.status = refuse;
            r.reason = refuse_reason;
            return r;
        }
        svc::Mail stored;
        char id[33];
        std::snprintf(id, sizeof id, "%08x%08x%08x%08x", 0xB0000000u + next_id, 0x1000u, 0x2000u, next_id);
        ++next_id;
        stored.id = id;
        stored.sender = mail.sender;
        stored.subject = mail.subject;
        stored.body = mail.body;
        stored.expires_at_ms = mail.expires_in_ms;
        stored.items = mail.items;
        for (size_t i = 0; i < stored.items.size(); ++i) {   // what the real store gives every new attachment
            stored.items[i].item.instance_guid = guid_n(900 + static_cast<uint32_t>(i));
            stored.items[i].item.created_at_ms = 1'771'299'474'000ll + static_cast<int64_t>(i);
        }
        mails[character_id].insert(mails[character_id].begin(), stored);
        r.status = svc::CallStatus::Ok;
        r.mail = std::move(stored);
        return r;
    }
    svc::CharacterResult character_by_name(const std::string& name) override {
        ++lookups;
        lookup_thread = std::this_thread::get_id();
        {
            std::unique_lock<std::mutex> lock(gate_mu);
            gate_cv.wait_for(lock, std::chrono::seconds(3), [this] { return gate_open; });   // (the lookup can be held here to show the world goes on; a lookup that runs on the caller gives up after 3 s)
        }
        svc::CharacterResult r;
        const auto it = characters.find(name);
        if (it == characters.end()) {
            r.status = svc::CallStatus::NotFound;
            return r;
        }
        r.status = svc::CallStatus::Ok;
        r.character = it->second;
        return r;
    }

    std::map<std::string, std::vector<svc::Mail>>     mails;
    std::map<std::string, svc::Character>             characters;
    std::vector<std::pair<std::string, svc::NewMail>> made;
    std::atomic<size_t>                               creates{0}, lookups{0};
    std::thread::id                                   lookup_thread;
    std::mutex                                        gate_mu;
    std::condition_variable                           gate_cv;
    bool                                              gate_open = true;
    void block() {
        std::lock_guard<std::mutex> lock(gate_mu);
        gate_open = false;
    }
    void release() {
        {
            std::lock_guard<std::mutex> lock(gate_mu);
            gate_open = true;
        }
        gate_cv.notify_all();
    }
    svc::CallStatus                                   refuse = svc::CallStatus::Ok;
    std::string                                       refuse_reason;
    uint32_t                                          next_id = 1;
};

/// The character record the character service hands back for a name no session in this world has.
static svc::Character offline_hero() {
    svc::Character c;
    c.id = "cccccccccccccccccccccccccccccccc";
    c.name = "offline_hero";
    return c;
}

/// The final answer of a send-mail: a send to a character who is not in the world is pending (its lookup and create run on the mail worker), as is the online send; the harness ticks and
/// the answer is taken with take_run, as the network thread's loop hands it over.
static GmRunResult admin_finish(GmTravel& travel, Harness& h, GmRunResult first) {
    if (!first.pending) return first;
    GmRunResult done;
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < until) {
        h.settle();
        if (travel.take_run(first.ticket, done)) return done;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(false, "the pending send-mail was answered within five seconds");
    return first;
}

}  // namespace

static void test_gm_admin_send_mail_is_listed() {
    std::printf("send-mail: the listed command, its fields and the missing money field\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    Admin a(h);
    const std::vector<adminv1::AdminCommand> commands = admin_command_list(a);
    const adminv1::AdminCommand* found = admin_command_named(commands, "send-mail");
    CHECK(found != nullptr, "send-mail is in the command list");
    if (!found) return;
    CHECK(found->group() == "social", "send-mail's group is social");
    CHECK(!found->description().empty() && found->description().back() == '.', "send-mail has a one-sentence description");
    CHECK(!found->acts_on_character(), "send-mail does not act on a character in the world only");
    CHECK(found->fields_size() == 6, "send-mail has six fields");
    if (found->fields_size() != 6) return;
    struct Want {
        const char*               name;
        adminv1::CommandFieldType type;
        const char*               label;
        bool                      required;
    };
    const Want want[] = {
        {"character", adminv1::COMMAND_FIELD_TYPE_TEXT, "Character", true},
        {"sender", adminv1::COMMAND_FIELD_TYPE_TEXT, "Sender", true},
        {"subject", adminv1::COMMAND_FIELD_TYPE_TEXT, "Title", true},
        {"body", adminv1::COMMAND_FIELD_TYPE_TEXT, "Body", true},
        {"item", adminv1::COMMAND_FIELD_TYPE_ITEM, "Item", false},
        {"count", adminv1::COMMAND_FIELD_TYPE_WHOLE_NUMBER, "Count", false},
    };
    bool named = true, labels = true, hints = true;
    for (int i = 0; i < 6; ++i) {
        const adminv1::CommandField& f = found->fields(i);
        named = named && f.name() == want[i].name && f.type() == want[i].type;
        labels = labels && f.label() == want[i].label;
        hints = hints && !f.hint().empty();
    }
    CHECK(named, "the six fields in order, with their types: the character and the texts as free text, the item and the count as their kinds");
    CHECK(labels, "the labels are Character, Sender, Title, Body, Item and Count");
    CHECK(hints, "every field of send-mail has a hint");
    CHECK(found->fields(0).required() && found->fields(1).required() && found->fields(2).required() && found->fields(3).required() && !found->fields(4).required() &&
              !found->fields(5).required(),
          "the character, the sender, the title and the body are required; the item and the count are optional");
    const adminv1::CommandField* count = admin_field_named(*found, "count");
    CHECK(count && count->has_minimum() && count->minimum() == 1 && count->has_maximum() && count->maximum() == 100000, "the count is 1 to 100,000");
    const adminv1::CommandField* character = admin_field_named(*found, "character");
    CHECK(character && character->type() == adminv1::COMMAND_FIELD_TYPE_TEXT, "the character field is free text, so a character who is not in the world is reachable");
    CHECK(admin_field_named(*found, "copper") == nullptr, "send-mail has no copper field (it sends no money)");
    bool copper = false;
    for (const adminv1::CommandField& f : found->fields()) copper = copper || f.name().find("copper") != std::string::npos;
    CHECK(!copper, "no field of send-mail names copper");
    GmTravel travel = make_travel(h);
    const GmRunResult money =
        travel.run_command("send-mail", {{"character", "cyb"}, {"sender", "Fake Sender"}, {"subject", "Fake Subject"}, {"body", "Fake body"}, {"copper", "5"}}, "the test");
    CHECK(money.status == GmStatus::InvalidArgument && money.message == "the command send-mail has no field \"copper\"",
          "a copper field is refused as a field the command does not have");
}
AOC_REGISTER_TEST(test_gm_admin_send_mail_is_listed);

static void test_gm_admin_send_mail_online() {
    std::printf("send-mail online: the session's list, its unread count and the admin API\n");
    AdminMailSink sink;
    Harness h(cyb_on_the_ground(), [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_position_sink(&sink);
    });
    h.play();
    GmTravel travel = make_travel(h);
    const std::map<std::string, std::string> fields = {{"character", "cyb"}, {"sender", "Fake Sender"}, {"subject", "Fake Subject"},
                                                       {"body", "Fake body for the mail test"}, {"item", "Gear_Weapon_Sword_2H_Starter"}, {"count", "3"}};
    GmRunResult sent = travel.run_command("send-mail", fields, "the test");
    CHECK(sent.pending, "the create goes to the world's worker");
    h.settle();
    CHECK(travel.take_run(sent.ticket, sent), "the answer lands with the job");
    CHECK(sent.status == GmStatus::Ok && sent.character == "cyb", "send-mail to a character in the world is done");
    if (sent.status != GmStatus::Ok) return;
    CHECK(sink.creates == 1 && sink.made.size() == 1 && sink.made.front().first == kCyb, "the store was asked once, for the character's own id");
    if (sink.made.size() != 1) return;
    const svc::NewMail& mail = sink.made.front().second;
    CHECK(mail.sender == "Fake Sender" && mail.subject == "Fake Subject" && mail.body == "Fake body for the mail test" && mail.expires_in_ms == 0,
          "the store got the three texts and no expiry");
    CHECK(mail.items.size() == 3, "three sword attachments");
    if (mail.items.size() == 3) {
        bool stacks = true;
        for (const svc::MailItem& item : mail.items) {
            stacks = stacks && item.item.item_record_id == fi::kSword2H && item.item.quantity == 1 && !item.claimed && item.item.instance_guid.empty() &&
                     item.item.created_at_ms == 0;
        }
        CHECK(stacks, "each one is an unclaimed stack of the record, with no instance guid or creation time (the store gives them)");
    }
    CHECK(h.s->mails().size() == 1, "the new mail is in the session's list");
    CHECK(h.s->unread_mail_count() == 1, "the unread count rose by one");
    const auto mine = sink.mails.find(kCyb);
    CHECK(mine != sink.mails.end() && mine->second.size() == 1 && mine->second.front().id.size() == 32, "(the store holds the mail under the character's id)");
    if (mine == sink.mails.end() || mine->second.empty()) return;
    if (!h.s->mails().empty()) CHECK(h.s->mails().front().id == mine->second.front().id, "the session's list holds the store's mail");
    const std::string first_id = mine->second.front().id;
    CHECK(sent.message.find(first_id) != std::string::npos && sent.message.find("1 unread") != std::string::npos,
          "the answer names the new mail's id and the unread count");
    CHECK(one_line(sent.message), "... in one line");
    // the same send twice: two mails, each answer with its own id
    GmRunResult twice = travel.run_command("send-mail", fields, "the test");
    CHECK(twice.pending, "the second create goes to the worker");
    h.settle();
    CHECK(travel.take_run(twice.ticket, twice) && twice.status == GmStatus::Ok && sink.creates == 2, "the same send run twice sends twice");
    if (twice.status == GmStatus::Ok && mine->second.size() >= 2) {
        CHECK(h.s->mails().size() == 2 && h.s->unread_mail_count() == 2, "the session's list holds two mails and two unread");
        CHECK(mine->second.front().id != first_id && twice.message.find(mine->second.front().id) != std::string::npos, "each answer names its own mail's id");
    }
    // the same command over the real admin API (the answer waits for the mail job's tick)
    Admin a(h);
    const AdminRun api = admin_run_ticking(a, "send-mail", fields);
    CHECK(api.status.ok() && api.response.character() == "cyb", "RunCommand sends the mail and names the character");
    CHECK(api.status.ok() && one_line(api.response.result()) && api.response.result().find("3 unread") != std::string::npos,
          "... with the one-line answer and the unread count");
}
AOC_REGISTER_TEST(test_gm_admin_send_mail_online);

static void test_gm_admin_send_mail_offline() {
    std::printf("send-mail offline: the store's lookup, its create and the answer\n");
    AdminMailSink sink;
    sink.characters["offline_hero"] = offline_hero();
    Harness h(cyb_on_the_ground(), [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_position_sink(&sink);
    });
    h.play();
    GmTravel travel = make_travel(h);
    const GmRunResult first = travel.run_command("send-mail", {{"character", "offline_hero"}, {"sender", "Fake Sender"}, {"subject", "Fake Subject"},
                                                                {"body", "Fake offline body"}, {"item", "Test_Potion"}, {"count", "7"}}, "the test");
    CHECK(first.pending && first.ticket != 0, "the send is pending: the lookup and the create are the mail worker's, not this thread's");
    const GmRunResult sent = admin_finish(travel, h, first);
    CHECK(sent.status == GmStatus::Ok && sent.character == "offline_hero", "a character who is not in the world is found by name and mailed");
    if (sent.status != GmStatus::Ok) return;
    CHECK(sink.lookups == 1 && sink.creates == 1, "the store's name lookup and its create were each asked once");
    CHECK(sink.made.size() == 1 && sink.made.front().first == sink.characters["offline_hero"].id, "the store got the mail for the looked-up character's id");
    if (sink.made.size() != 1) return;
    const svc::NewMail& mail = sink.made.front().second;
    CHECK(mail.sender == "Fake Sender" && mail.subject == "Fake Subject" && mail.body == "Fake offline body" && mail.expires_in_ms == 0,
          "with the three texts and no expiry");
    CHECK(mail.items.size() == 1 && mail.items.front().item.item_record_id == fi::kPotion && mail.items.front().item.quantity == 7 && !mail.items.front().claimed,
          "and one unclaimed stack of seven potions");
    const svc::MailsResult loaded = sink.load_mails(sink.characters["offline_hero"].id);
    CHECK(loaded.status == svc::CallStatus::Ok && loaded.mails.size() == 1, "the store holds the mail a login would read");
    if (loaded.mails.empty()) return;
    const svc::Mail& stored = loaded.mails.front();
    CHECK(stored.id.size() == 32 && stored.sender == "Fake Sender" && stored.subject == "Fake Subject" && stored.body == "Fake offline body" && stored.items.size() == 1,
          "with its id, the three texts and its item");
    CHECK(sent.message.find(stored.id) != std::string::npos && sent.message.find("it waits for the character's next login") != std::string::npos,
          "the answer names the store's id and says the mail waits for the next login");
    CHECK(one_line(sent.message), "... in one line");
    // the same command over the real admin API
    Admin a(h);
    const AdminRun api = admin_run(a, "send-mail", {{"character", "offline_hero"}, {"sender", "Fake Sender"}, {"subject", "Fake Subject 2"},
                                                    {"body", "Fake offline body 2"}, {"item", "Test_Potion"}, {"count", "1"}});
    CHECK(api.status.ok() && api.response.character() == "offline_hero" && one_line(api.response.result()),
          "RunCommand finds a character who is not in the world and answers one line");
}
AOC_REGISTER_TEST(test_gm_admin_send_mail_offline);

static void test_gm_admin_offline_send_does_not_hold_the_world() {
    std::printf("send-mail offline: the lookup waits on the mail worker and the world goes on meanwhile\n");
    AdminMailSink sink;
    sink.characters["offline_hero"] = offline_hero();
    Harness h(cyb_on_the_ground(), [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_position_sink(&sink);
    });
    h.play();
    GmTravel travel = make_travel(h);
    sink.block();
    const std::thread::id here = std::this_thread::get_id();
    const GmRunResult first = travel.run_command("send-mail", {{"character", "offline_hero"}, {"sender", "Fake Sender"}, {"subject", "Fake Subject"}, {"body", "Fake body"}}, "the test");
    CHECK(first.status == GmStatus::Ok && first.pending && first.ticket != 0, "the command returns at once, pending, while the character service has not answered");
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (sink.lookups.load() == 0 && std::chrono::steady_clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    CHECK(sink.lookups == 1 && sink.creates == 0, "the worker is inside the lookup and nothing is created yet");
    CHECK(sink.lookup_thread != here, "the lookup runs on the mail worker, not on the network thread");
    h.run(milliseconds(400));   // the ticks of the world, while the lookup waits
    const GmRunResult other = travel.run_command("list-players", {}, "the test");
    CHECK(other.status == GmStatus::Ok && !other.pending, "another admin command is served while the lookup waits");
    GmRunResult done;
    CHECK(!travel.take_run(first.ticket, done), "no answer is there while the character service waits");
    sink.release();
    const GmRunResult answered = admin_finish(travel, h, first);
    CHECK(answered.status == GmStatus::Ok && answered.message.find("is in the store") != std::string::npos && sink.creates == 1, "the answer comes when the lookup and the create are done");
}
AOC_REGISTER_TEST(test_gm_admin_offline_send_does_not_hold_the_world);

static void test_gm_admin_send_mail_item_stacks() {
    std::printf("send-mail's item: the record's own stacks, its quality and durability, and the 20-stack cap\n");
    AdminMailSink sink;
    sink.characters["offline_hero"] = offline_hero();
    Harness h(cyb_on_the_ground(), [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_position_sink(&sink);
    });
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const std::string& item, const std::string& count) {
        return admin_finish(travel, h, travel.run_command("send-mail", {{"character", "offline_hero"}, {"sender", "Fake Sender"}, {"subject", "Fake Subject"}, {"body", "Fake body"},
                                                                         {"item", item}, {"count", count}}, "the test"));
    };
    const GmRunResult potions = run("Test_Potion", "21");
    CHECK(potions.status == GmStatus::Ok && sink.made.size() == 1, "21 potions are sent");
    if (sink.made.size() == 1) {
        const std::vector<svc::MailItem>& items = sink.made.front().second.items;
        CHECK(items.size() == 2, "they are two attachments (the record stacks to 20)");
        if (items.size() == 2) {
            CHECK(items[0].item.quantity == 20 && items[1].item.quantity == 1, "the first stack holds 20 and the last the remainder");
            bool same = true;
            for (const svc::MailItem& item : items) {
                same = same && item.item.item_record_id == fi::kPotion && !item.claimed && item.item.instance_guid.empty() && item.item.created_at_ms == 0 &&
                       item.item.quality == 1 && item.item.durability == 0;
            }
            CHECK(same, "each is the record's default quality (1), with no instance guid or creation time and no durability to wear");
        }
    }
    // the chest: its fixture record's durability is 11, so each attachment carries the record's full durability at its quality
    std::string error;
    const std::optional<content::ItemRecord> chest = h.fx.content->item(fi::kChest, error);
    CHECK(chest.has_value(), "(the fixture has the chest's record)");
    CHECK(chest && chest->max_durability_at(chest->default_quality) == 11, "(the chest's maximum durability at its default quality is the fixture's 11)");
    const GmRunResult coats = run("Gear_Armor_Light_Starter_Chest", "2");
    CHECK(coats.status == GmStatus::Ok && sink.made.size() == 2, "two chests are sent");
    if (sink.made.size() == 2) {
        const std::vector<svc::MailItem>& items = sink.made[1].second.items;
        CHECK(items.size() == 2, "the chest stacks to one: two attachments");
        bool full = items.size() == 2;
        for (const svc::MailItem& item : items) full = full && item.item.item_record_id == fi::kChest && item.item.quality == 1 && item.item.durability == 11 && !item.claimed;
        CHECK(full, "each carries the record's full durability at its default quality (11)");
    }
    // the cap itself: 20 one-item stacks are allowed
    const GmRunResult twenty = run("Gear_Weapon_Sword_2H_Starter", "20");
    CHECK(twenty.status == GmStatus::Ok && sink.made.size() == 3, "20 sword stacks are allowed (the cap itself)");
    if (sink.made.size() == 3) {
        const std::vector<svc::MailItem>& items = sink.made[2].second.items;
        CHECK(items.size() == 20, "twenty attachments");
        if (items.size() == 20) {
            bool one = true;
            for (const svc::MailItem& item : items) one = one && item.item.item_record_id == fi::kSword2H && item.item.quantity == 1;
            CHECK(one, "each is one sword (the record stacks to one)");
        }
    }
}
AOC_REGISTER_TEST(test_gm_admin_send_mail_item_stacks);

static void test_gm_admin_send_mail_refusals() {
    std::printf("send-mail's refusals: the stacks, the character, the items, the count and the store\n");
    AdminMailSink sink;
    sink.characters["offline_hero"] = offline_hero();
    Harness h(cyb_on_the_ground(), [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_position_sink(&sink);
    });
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const std::string& character, const std::string& sender, const std::string& subject, const std::string& body, const std::string& item,
                         const std::string& count) {
        std::map<std::string, std::string> fields = {{"character", character}, {"sender", sender}, {"subject", subject}, {"body", body}};
        if (!item.empty()) fields["item"] = item;
        if (!count.empty()) fields["count"] = count;
        return admin_finish(travel, h, travel.run_command("send-mail", fields, "the test"));
    };
    const auto normal = [&](const std::string& item, const std::string& count) {
        return run("offline_hero", "Fake Sender", "Fake Subject", "Fake body", item, count);
    };
    // more than 20 stacks: refused before the store is asked
    const size_t before = sink.creates;
    const GmRunResult over = normal("Gear_Weapon_Sword_2H_Starter", "21");
    CHECK(over.status == GmStatus::InvalidArgument && over.message == "a mail holds at most 20 stacks: the count needs 21 stacks (the item stacks to 1)" &&
              sink.creates == before,
          "more than 20 stacks is refused before the store call");
    // no such character
    const GmRunResult nobody = run("nobody_offline", "Fake Sender", "Fake Subject", "Fake body", "Test_Potion", "1");
    CHECK(nobody.status == GmStatus::NotFound && nobody.message == "no character is named \"nobody_offline\"" && sink.creates == before,
          "no character of that name is NotFound, and nothing is created");
    // an unknown item, by name and by Guid
    const GmRunResult no_name = normal("No_Such_Item", "1");
    CHECK(no_name.status == GmStatus::NotFound &&
              no_name.message == "no item is named \"No_Such_Item\" (the name is the record's, such as Consumable_Food_Regen_Rations_T1, or its Guid)" && sink.creates == before,
          "an item name no record has is NotFound");
    const GmRunResult no_guid = normal("999999999999", "1");
    CHECK(no_guid.status == GmStatus::NotFound && no_guid.message == "the data holds no item 999999999999" && sink.creates == before,
          "an item Guid the data does not hold is NotFound");
    // the item edge cases: record 0, a number too long for 64 bits and a name with spaces around it
    const GmRunResult zero = normal("0", "1");
    CHECK(zero.status == GmStatus::NotFound && zero.message == "the data holds no item 0" && sink.creates == before, "the item record 0 is no item");
    const GmRunResult long_number = normal("99999999999999999999", "1");
    CHECK(long_number.status == GmStatus::NotFound && long_number.message.find("no item is named \"99999999999999999999\"") != std::string::npos && sink.creates == before,
          "a number too long for 64 bits is no item name");
    const GmRunResult spaces = normal(" Test_Potion ", "1");
    CHECK(spaces.status == GmStatus::NotFound && spaces.message.find("no item is named \" Test_Potion \"") != std::string::npos && sink.creates == before,
          "spaces around an item name are not trimmed: no item has that name");
    // the count
    const GmRunResult zero_count = normal("Test_Potion", "0");
    CHECK(zero_count.status == GmStatus::InvalidArgument && zero_count.message == "\"Count\" must be 1 to 100000 (it is 0)" && sink.creates == before,
          "a count of 0 is refused by the count's range");
    const GmRunResult negative_count = normal("Test_Potion", "-3");
    CHECK(negative_count.status == GmStatus::InvalidArgument && negative_count.message == "\"Count\" must be 1 to 100000 (it is -3)" && sink.creates == before,
          "a count below 1 is refused by the count's range");
    const GmRunResult huge_count = normal("Test_Potion", "100001");
    CHECK(huge_count.status == GmStatus::InvalidArgument && huge_count.message == "\"Count\" must be 1 to 100000 (it is 100001)" && sink.creates == before,
          "a count above 100,000 is refused by the count's range");
    const GmRunResult word_count = normal("Test_Potion", "many");
    CHECK(word_count.status == GmStatus::InvalidArgument && word_count.message == "\"Count\" must be a whole number (it is \"many\")" && sink.creates == before,
          "a count that is not a whole number is refused");
    const GmRunResult count_no_item = run("offline_hero", "Fake Sender", "Fake Subject", "Fake body", "", "5");
    CHECK(count_no_item.status == GmStatus::InvalidArgument && count_no_item.message == "a count needs an item" && sink.creates == before, "a count with no item needs an item");
    // the reply's text fields: the store's limits are in the hints, and the field rule refuses over 256 characters
    const GmRunResult long_sender = run("offline_hero", std::string(257, 's'), "Fake Subject", "Fake body", "", "");
    CHECK(long_sender.status == GmStatus::InvalidArgument && long_sender.message == "\"Sender\" is longer than 256 characters" && sink.creates == before,
          "a sender over 256 characters is refused");
    const GmRunResult long_body = run("offline_hero", "Fake Sender", "Fake Subject", std::string(4097, 'b'), "", "");
    CHECK(long_body.status == GmStatus::InvalidArgument && long_body.message == "\"Body\" is longer than 256 characters" && sink.creates == before,
          "a body over 256 characters is refused, though the store would take 4,096");
    const GmRunResult long_character = run(std::string(257, 'c'), "Fake Sender", "Fake Subject", "Fake body", "", "");
    CHECK(long_character.status == GmStatus::InvalidArgument && long_character.message == "\"Character\" is longer than 256 characters" && sink.creates == before,
          "a character name over 256 characters is refused (the field is free text)");
    // the store's own refusal, offline then online
    sink.refuse = svc::CallStatus::Refused;
    sink.refuse_reason = "the mailbox is full (200 live mails)";
    const GmRunResult refused_offline = normal("Test_Potion", "1");
    CHECK(refused_offline.status == GmStatus::FailedPrecondition && refused_offline.message == "the mailbox is full (200 live mails)" && sink.creates == before + 1,
          "a store refusal reaches the answer word for word (the offline way)");
    CHECK(sink.mails.empty(), "... and the store keeps no mail");
    GmRunResult refused_online = run("cyb", "Fake Sender", "Fake Subject", "Fake body", "Test_Potion", "1");
    CHECK(refused_online.status == GmStatus::FailedPrecondition && refused_online.message == "the mailbox is full (200 live mails)" && h.s->mails().empty(),
          "a store refusal reaches the answer word for word on the online way too");
    sink.refuse = svc::CallStatus::NotFound;
    sink.refuse_reason = "no such character in the store";
    const GmRunResult missing = normal("Test_Potion", "1");
    CHECK(missing.status == GmStatus::NotFound && missing.message == "no such character in the store", "a NotFound from the store is NotFound, with the store's reason");
    sink.refuse = svc::CallStatus::Failed;
    sink.refuse_reason.clear();
    const GmRunResult failed = normal("Test_Potion", "1");
    CHECK(failed.status == GmStatus::FailedPrecondition && failed.message == "the character service refused the mail: failed",
          "a store answer with no reason gets a plain sentence, with the status");
    sink.refuse = svc::CallStatus::Ok;
    // a world with no character service
    h.fx.world->set_position_sink(nullptr);
    const size_t before_none = sink.creates;
    const GmRunResult no_service = normal("Test_Potion", "1");
    CHECK(no_service.status == GmStatus::FailedPrecondition &&
              no_service.message == "this world has no character service: a character who is not in the world cannot be mailed" && sink.creates == before_none,
          "a world with no character service refuses the offline send and creates nothing");
}
AOC_REGISTER_TEST(test_gm_admin_send_mail_refusals);

static void test_gm_admin_send_mail_online_and_offline_agree() {
    std::printf("send-mail: the same fields sent online and offline make the same mail\n");
    AdminMailSink sink;
    sink.characters["offline_hero"] = offline_hero();
    Harness h(cyb_on_the_ground(), [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_position_sink(&sink);
    });
    h.play();
    GmTravel travel = make_travel(h);
    // The online send creates on the world's mail worker: it is landed (and its answer taken) before the next send, so the worker
    // and this thread never write the sink at the same time.
    const auto send = [&](const std::string& character, const std::string& item, const std::string& count) {
        return admin_finish(travel, h, travel.run_command("send-mail", {{"character", character}, {"sender", "Fake Sender"}, {"subject", "Fake Subject"},
                                                                         {"body", "Fake body for the agreement"}, {"item", item}, {"count", count}}, "the test"));
    };
    const GmRunResult online = send("cyb", "Test_Potion", "21");
    const GmRunResult offline = send("offline_hero", "Test_Potion", "21");
    CHECK(online.status == GmStatus::Ok && offline.status == GmStatus::Ok, "the same fields are sent to the online and the offline character");
    if (online.status != GmStatus::Ok || offline.status != GmStatus::Ok) return;
    CHECK(sink.made.size() == 2, "the store was asked for two mails");
    if (sink.made.size() != 2) return;
    CHECK(sink.made[0].second == sink.made[1].second, "the online and the offline way build the same mail: the texts, the expiry and both stacks");
    CHECK(sink.made[0].second.items.size() == 2 && sink.made[0].second.items[0].item.quantity == 20 && sink.made[0].second.items[1].item.quantity == 1,
          "(21 potions are two stacks, 20 and 1)");
    // the chest's durability at its quality is the same on both ways, and it is the fixture's 11
    const GmRunResult online_chest = send("cyb", "Gear_Armor_Light_Starter_Chest", "2");
    const GmRunResult offline_chest = send("offline_hero", "Gear_Armor_Light_Starter_Chest", "2");
    CHECK(online_chest.status == GmStatus::Ok && offline_chest.status == GmStatus::Ok && sink.made.size() == 4, "the chest is sent both ways");
    if (sink.made.size() != 4) return;
    CHECK(sink.made[2].second == sink.made[3].second, "the chest's mail is the same both ways (its durability included)");
    CHECK(sink.made[2].second.items.size() == 2, "(two chests are two attachments)");
    if (sink.made[2].second.items.size() == 2) {
        bool full = true;
        for (const svc::MailItem& item : sink.made[2].second.items) full = full && item.item.durability == 11 && item.item.quality == 1;
        CHECK(full, "each chest carries the record's full durability at its default quality (11 on both ways)");
    }
    // A send left pending would be answered by the session's destructor into `travel`, which is destroyed first.
    CHECK(h.s->mail_pending() == 0, "no mail job is left pending when the test ends");
}
AOC_REGISTER_TEST(test_gm_admin_send_mail_online_and_offline_agree);

namespace {

struct AdminGuildWarSink final : PositionSink {
    std::mutex                                  mu;
    std::vector<svc::UpdateGuildWarStateRequest> state_updates;
    std::vector<svc::FinishGuildWarRequest>      finishes;
    std::vector<svc::GuildWarRecord>             history;
    std::vector<svc::GuildWarChargeRecord>       charges;

    void save(const std::string&, const svc::Position&) override {}
    bool keeps_guild_wars() const override { return true; }

    svc::ListGuildWarsResult list_guild_wars(int64_t, int64_t, const std::string&, bool) override {
        svc::ListGuildWarsResult r;
        r.status = svc::CallStatus::Ok;
        return r;
    }

    svc::UpdateGuildWarStateResult update_guild_war_state_now(const svc::UpdateGuildWarStateRequest& req) override {
        std::lock_guard<std::mutex> lock(mu);
        state_updates.push_back(req);
        svc::UpdateGuildWarStateResult r;
        r.status = svc::CallStatus::Ok;
        r.updated = true;
        return r;
    }

    svc::FinishGuildWarResult finish_guild_war_now(const svc::FinishGuildWarRequest& req) override {
        std::lock_guard<std::mutex> lock(mu);
        finishes.push_back(req);
        svc::GuildWarRecord rec;
        rec.war_guid = req.war_guid;
        rec.war_record_id = world::kGuildWarDeathmatchV2Guid;
        rec.war_type = 1;
        rec.declaring_guild_name = "WarCmd Alpha";
        rec.target_guild_name = "WarCmd Beta";
        rec.declaring_score = req.declaring_score;
        rec.target_score = req.target_score;
        rec.end_reason = req.end_reason;
        rec.date_ended_ms = req.date_ended_ms;
        rec.surrendering_guild_id = req.surrendering_guild_id;
        history.push_back(rec);
        svc::FinishGuildWarResult r;
        r.status = svc::CallStatus::Ok;
        r.transitioned = true;
        r.war = rec;
        return r;
    }

    svc::ListGuildWarHistoryResult list_guild_war_history_now(const svc::ListGuildWarHistoryRequest& req) override {
        std::lock_guard<std::mutex> lock(mu);
        svc::ListGuildWarHistoryResult r;
        r.status = svc::CallStatus::Ok;
        for (const auto& w : history) {
            if (!req.guild_id.empty() && w.declaring_guild_id != req.guild_id && w.target_guild_id != req.guild_id) continue;
            r.wars.push_back(w);
        }
        r.total_count = static_cast<int32_t>(r.wars.size());
        return r;
    }

    svc::RemoveGuildWarChargesResult remove_guild_war_charges_now(const svc::RemoveGuildWarChargesRequest& req) override {
        std::lock_guard<std::mutex> lock(mu);
        std::sort(charges.begin(), charges.end(), [](const svc::GuildWarChargeRecord& a, const svc::GuildWarChargeRecord& b) {
            return a.consumed_at_ms < b.consumed_at_ms;
        });
        int32_t removed = 0;
        std::vector<svc::GuildWarChargeRecord> kept;
        for (const auto& c : charges) {
            const bool match = req.guild_id.empty() || c.guild_id == req.guild_id;
            if (match && (req.count <= 0 || removed < req.count)) {
                ++removed;
                continue;
            }
            kept.push_back(c);
        }
        charges = std::move(kept);
        svc::RemoveGuildWarChargesResult r;
        r.status = svc::CallStatus::Ok;
        r.removed_count = removed;
        for (const auto& c : charges) {
            if (req.guild_id.empty() || c.guild_id == req.guild_id) r.remaining_charges.push_back(c);
        }
        return r;
    }
};

}  // namespace

static void test_gm_admin_guild_wars_commands() {
    std::printf("guild wars admin commands: list-wars, war-advance, war-end, and war-reset-charges\n");
    AdminGuildWarSink sink;
    int64_t wall_sec = 1'772'100'000ll;
    Harness h(cyb_on_the_ground(), [&](PlayerWorld& w) {
        on_the_ground(w);
        w.set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
        w.set_guild_war_job_config({1, std::chrono::milliseconds(0)});
        w.set_position_sink(&sink);
    });
    h.play();
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct Guard {
        PlayerWorld* world;
        ~Guard() {
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } guard{h.fx.world.get()};

    Admin a(h);
    const std::vector<adminv1::AdminCommand> commands = admin_command_list(a);
    for (const char* name : {"list-wars", "war-advance", "war-end", "war-reset-charges"}) {
        const adminv1::AdminCommand* cmd = admin_command_named(commands, name);
        CHECK(cmd && cmd->group() == "social" && !cmd->acts_on_character() && !cmd->description().empty() && cmd->description().back() == '.',
              (std::string(name) + " is registered in group social with acts_on_character=false").c_str());
    }

    GmTravel travel = make_travel(h);
    // Create WarCmd Alpha with cyb as leader
    const GmRunResult made_guild = travel.run_command("guild", {{"character", "cyb"}, {"action", "join"}, {"guild", "WarCmd Alpha"}, {"rank", "leader"}}, "the test");
    CHECK(made_guild.status == GmStatus::Ok, "cyb creates WarCmd Alpha");
    const std::array<uint32_t, 4> alpha_guid = h.s->guild_id();
    const std::array<uint32_t, 4> beta_guid{0x55551111u, 0x22223333u, 0x44445555u, 0x66667777u};
    char alpha_hex[33];
    std::snprintf(alpha_hex, sizeof alpha_hex, "%08x%08x%08x%08x", alpha_guid[0], alpha_guid[1], alpha_guid[2], alpha_guid[3]);

    const world::SupportedWarRule* dm = h.fx.world->guild_wars().supported_war(world::kGuildWarDeathmatchV2Guid);
    CHECK(dm != nullptr, "world has Deathmatch war rule");
    if (!dm) return;

    // Declare active war 1 (Phase 0 prep)
    const world::GuildWar war1 = h.fx.world->guild_wars().declare_war(*dm, alpha_guid, "WarCmd Alpha", beta_guid, "WarCmd Beta", wall_sec);
    PlayerSession::guild_sync_war_updates(h.fx.world.get(), alpha_guid, "test seed war 1");
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        sink.charges.push_back({alpha_hex, (wall_sec - 200) * 1000ll, "aaaa0000000000000000000000000001"});
        sink.charges.push_back({alpha_hex, wall_sec * 1000ll, "aaaa0000000000000000000000000002"});
    }
    h.fx.world->guild_wars().apply_db_remaining_charges(alpha_hex, sink.charges, wall_sec);
    PlayerSession::guild_sync_war_charges(h.fx.world.get(), alpha_guid, wall_sec, "seed charges");

    // 1. list-wars (active only)
    const GmRunResult listed = travel.run_command("list-wars", {{"guild", "WarCmd Alpha"}}, "the test");
    CHECK(listed.status == GmStatus::Ok && !listed.pending && one_line(listed.message) &&
              listed.message.find("WarCmd Alpha vs WarCmd Beta") != std::string::npos &&
              listed.message.find("phase=0") != std::string::npos &&
              listed.message.find("charges=2/3") != std::string::npos,
          "list-wars reports active war, phase, scores, and guild charges in one line");

    // 2. war-advance seconds=45 reschedules Phase 0 deadline; seconds=900 (>300s) clamps so DatePhaseStarted <= now
    const GmRunResult resched = travel.run_command("war-advance", {{"guild", "WarCmd Alpha"}, {"seconds", "45"}}, "the test");
    CHECK(resched.status == GmStatus::Ok && one_line(resched.message) && resched.message.find("45 s") != std::string::npos,
          "war-advance seconds=45 reschedules next phase event");
    const auto w1_resched = h.fx.world->guild_wars().find_active_war(war1.war_guid);
    CHECK(w1_resched && w1_resched->current_phase == 0 && w1_resched->date_phase_started_sec == (wall_sec + 45) - 300,
          "war-advance seconds=45 shifts DatePhaseStarted to match countdown");
    const GmRunResult resched_cap = travel.run_command("war-advance", {{"guild", "WarCmd Alpha"}, {"seconds", "900"}}, "the test");
    const auto w1_cap = h.fx.world->guild_wars().find_active_war(war1.war_guid);
    CHECK(resched_cap.status == GmStatus::Ok && one_line(resched_cap.message) && resched_cap.message.find("300 s") != std::string::npos &&
              w1_cap && w1_cap->date_phase_started_sec == wall_sec,
          "war-advance seconds=900 during 300s prep clamps to 300s so DatePhaseStarted is never in the future");

    // 3. war-advance (no seconds) skips Phase 0 prep -> Phase 1 Deathmatch
    const GmRunResult adv = travel.run_command("war-advance", {{"guild", "WarCmd Alpha"}, {"target", "WarCmd Beta"}}, "the test");
    CHECK(adv.status == GmStatus::Ok && one_line(adv.message) && adv.message.find("phase 1") != std::string::npos,
          "war-advance skips Phase 0 prep into Phase 1");
    const auto w1_p1 = h.fx.world->guild_wars().find_active_war(war1.war_guid);
    CHECK(w1_p1 && w1_p1->current_phase == 1 && w1_p1->flagged,
          "war is now Phase 1 flagged in GuildWarBook");

    // 4. war-end (default reason=gm) force-ends war, persists FinishGuildWar
    const GmRunResult ended_gm = travel.run_command("war-end", {{"guild", "WarCmd Alpha"}, {"target", "WarCmd Beta"}}, "the test");
    CHECK(ended_gm.status == GmStatus::Ok && one_line(ended_gm.message), "war-end force-ends active guild war");
    CHECK(h.fx.world->guild_wars().active_war_count_all() == 0, "no active guild war remains after war-end");

    // 5. war-end reason=surrender ends second war with Surrender
    h.fx.world->guild_wars().declare_war(*dm, alpha_guid, "WarCmd Alpha", beta_guid, "WarCmd Beta", wall_sec + 10);
    const GmRunResult ended_surr = travel.run_command("war-end", {{"guild", "WarCmd Alpha"}, {"reason", "surrender"}}, "the test");
    CHECK(ended_surr.status == GmStatus::Ok && one_line(ended_surr.message) && ended_surr.message.find("surrender") != std::string::npos,
          "war-end reason=surrender ends war by surrender");
    h.fx.world->settle_guild_wars(std::chrono::seconds(2));
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        CHECK(sink.finishes.size() == 2 && sink.finishes[0].end_reason == 5 && sink.finishes[1].end_reason == 4,
              "FinishGuildWar persisted GMForce(5) and Surrender(4)");
    }

    // 6. list-wars include_history=yes runs off-tick via Admin API and reports ended history
    const AdminRun hist_api = admin_run_ticking(a, "list-wars", {{"include_history", "yes"}});
    CHECK(hist_api.status.ok() && one_line(hist_api.response.result()) &&
              hist_api.response.result().find("0 active guild war(s)") != std::string::npos &&
              hist_api.response.result().find("history=2:") != std::string::npos,
          "list-wars include_history=yes queries DB off-tick and reports recent history in one line");

    // 7. war-reset-charges removes oldest 1 charge then clears all via Admin API and syncs online client
    const AdminRun reset_one = admin_run_ticking(a, "war-reset-charges", {{"guild", "WarCmd Alpha"}, {"count", "1"}});
    CHECK(reset_one.status.ok() && one_line(reset_one.response.result()) &&
              reset_one.response.result().find("removed 1 war declaration charge(s)") != std::string::npos &&
              h.fx.world->guild_wars().charges_for_guild(alpha_guid, wall_sec).size() == 1,
          "war-reset-charges count=1 removes oldest charge in DB+RAM and reports remaining count");

    const AdminRun reset_all = admin_run_ticking(a, "war-reset-charges", {{"guild", "*"}});
    CHECK(reset_all.status.ok() && one_line(reset_all.response.result()) &&
              reset_all.response.result().find("removed 1 war declaration charge(s) for all guilds") != std::string::npos &&
              h.fx.world->guild_wars().charges_for_guild(alpha_guid, wall_sec).empty(),
          "war-reset-charges guild=* clears remaining charges across all guilds");

    // Clean up guild cleanly
    const GmRunResult left_guild = travel.run_command("guild", {{"character", "cyb"}, {"action", "leave"}}, "the test");
    CHECK(left_guild.status == GmStatus::Ok, "cyb leaves WarCmd Alpha cleanly");
}
AOC_REGISTER_TEST(test_gm_admin_guild_wars_commands);
