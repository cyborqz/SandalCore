// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/gm_cheats_tests.inc  (included by test_worldd_gm_travel.cpp)
//
//  The game master tools that keep a tester alive in group content (session/player_gm_tools.cpp, session/members/gm_tools.inc): the commands of the list (set-max-health, set-max-mana,
//  set-max-stamina, set-stamina, unkillable, invulnerable, infinite-stamina, set-consumption, set-cooldowns, set-level, gm-state, heal with Stamina), the maxima the stat item and the
//  other players' pawn show, the scalars on a Dodge, the levels, the client's own 25 console calls (22 answered behind the GM switch, 3 named and never answered) and the rules that last
//  only as long as the session.  A creature hit, an effect tick and the creature list are checked in test_worldd_ability_pipeline and test_worldd_ability_session.
// ============================================================================
#include <sstream>

namespace {

/// What the pawn the client holds says of a stat now (-1: the pawn has no item for it).
double pawn_value(const Harness& h, int64_t record) {
    const std::map<int64_t, float> stats = h.s->bootstrap().current_stats();
    const auto it = stats.find(record);
    return it == stats.end() ? -1.0 : static_cast<double>(it->second);
}

/// A stat of the pawn the other players are shown (the registry's actor of the player), -1 when it has none.
double shown_value(const Harness& h, int64_t record) {
    const world::WorldActor* pawn = h.fx.world->registry().find(h.s->world_pawn_id());
    if (!pawn) return -1.0;
    for (const repl::Subobject& sub : pawn->actor.subobjects) {
        if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UAoCStatsComponent") continue;
        const schema::NetField* f = sub.obj.schema->field("StatRepInt32EveryoneProxy");
        const repl::FastArrayState* arr = f ? sub.obj.arrays.find(f->index) : nullptr;
        if (!arr) return -1.0;
        for (const repl::FastArrayItem& it : arr->items()) {
            const auto found = it.values.values.find(1);
            const auto* t = found != it.values.values.end() ? found->second.get_if<repl::StatInt32Inst>() : nullptr;
            if (t && t->record == record) return static_cast<double>(std::bit_cast<float>(t->value));
        }
    }
    return -1.0;
}

GmRunResult cheat(GmTravel& t, const char* command, std::map<std::string, std::string> fields) { return t.run_command(command, std::move(fields), "the test"); }

/// The client's Dodge (the second argument is the client's instance id): its Stamina cost and cooldown are what the scalars change.
void dodge(Harness& h, int32_t instance) {
    h.client_sends({h.client.actor(h.pawn_ch, trigger_on(h, h.s->bootstrap().setup().guids.ability, kDodgeAbility, instance), true)});
    h.run(milliseconds(40));
}

double stamina_of(const Harness& h) { return h.s->abilities() ? h.s->abilities()->stamina() : -1.0; }

/// One client call of the PlayerController with its parameters filled by `fill`, then 300 ms of play (the GM calls are paced at four in 250 ms).
void send_call(Harness& h, const char* name, const std::function<void(const schema::RpcSchema&, repl::RpcParams&)>& fill = [](const schema::RpcSchema&, repl::RpcParams&) {}) {
    h.client_sends({h.client.actor(h.pc_ch, gm_rpc(name, fill), true)});
    h.run(milliseconds(300));
}

std::function<void(const schema::RpcSchema&, repl::RpcParams&)> with_float(const char* param, float value) {
    return [=](const schema::RpcSchema& rpc, repl::RpcParams& p) { repl::set_rpc_param(rpc, p, param, repl::Value::f32(value)); };
}
std::function<void(const schema::RpcSchema&, repl::RpcParams&)> with_bool(const char* param, bool value) {
    return [=](const schema::RpcSchema& rpc, repl::RpcParams& p) { repl::set_rpc_param(rpc, p, param, repl::Value::boolean(value)); };
}
std::function<void(const schema::RpcSchema&, repl::RpcParams&)> with_int(const char* param, int64_t value) {
    return [=](const schema::RpcSchema& rpc, repl::RpcParams& p) { repl::set_rpc_param(rpc, p, param, repl::Value::i64(value)); };
}

/// The log of a scope, kept as text (the client calls write one line each).
struct LogCapture {
    std::ostringstream                 text;
    std::shared_ptr<spdlog::logger>    previous;
    LogCapture() {
        previous = spdlog::default_logger();
        auto logger = std::make_shared<spdlog::logger>("gm_cheats", std::make_shared<spdlog::sinks::ostream_sink_mt>(text));
        logger->set_level(spdlog::level::info);
        spdlog::set_default_logger(logger);
    }
    ~LogCapture() { spdlog::set_default_logger(previous); }
    size_t lines_with(const std::string& a, const std::string& b = std::string()) const {
        std::istringstream in(text.str());
        std::string line;
        size_t n = 0;
        while (std::getline(in, line)) n += line.find(a) != std::string::npos && (b.empty() || line.find(b) != std::string::npos) ? 1 : 0;
        return n;
    }
};

const char* const kTools[] = {"set-max-health", "set-max-mana", "set-max-stamina", "set-stamina", "unkillable", "invulnerable", "infinite-stamina", "set-consumption", "set-cooldowns",
                              "set-level", "gm-state"};

/// The fields a tool takes (a character is added by the caller): values that are in each field's range.
std::map<std::string, std::string> valid_fields(const std::string& tool) {
    if (tool == "set-max-health" || tool == "set-max-mana" || tool == "set-max-stamina" || tool == "set-stamina") return {{"value", "5"}};
    if (tool == "unkillable" || tool == "invulnerable" || tool == "infinite-stamina") return {{"state", "on"}};
    if (tool == "set-consumption") return {{"resource", "all"}, {"scalar", "1"}};
    if (tool == "set-cooldowns") return {{"scalar", "1"}};
    if (tool == "set-level") return {{"level", "5"}};
    return {};
}

}  // namespace

// ---- the command list ------------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_cheats_command_table() {
    std::printf("the game master tools are in the command list, each with its fields and ranges; every creature command takes a character\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    Admin a(h);
    const std::vector<adminv1::AdminCommand> commands = admin_command_list(a);
    CHECK(!commands.empty(), "ListCommands answers");
    for (const char* name : kTools) {
        const adminv1::AdminCommand* c = admin_command_named(commands, name);
        const adminv1::CommandField* who = c ? admin_field_named(*c, "character") : nullptr;
        CHECK(c && c->acts_on_character() && who && who->type() == adminv1::COMMAND_FIELD_TYPE_CHARACTER && who->required() && !c->group().empty() && !c->description().empty() &&
                  c->description().back() == '.',
              (std::string(name) + " is in the list: it acts on a character, with a required character field, a group and a description").c_str());
    }
    const auto field = [&](const char* command, const char* name) -> const adminv1::CommandField* {
        const adminv1::AdminCommand* c = admin_command_named(commands, command);
        return c ? admin_field_named(*c, name) : nullptr;
    };
    for (const char* name : {"set-max-health", "set-max-mana", "set-max-stamina"}) {
        const adminv1::CommandField* v = field(name, "value");
        CHECK(v && v->type() == adminv1::COMMAND_FIELD_TYPE_NUMBER && !v->required() && v->has_minimum() && v->minimum() == 1 && v->has_maximum() && v->maximum() == 10000000,
              (std::string(name) + "'s value is optional (empty puts the character's own maximum back), 1 to 10,000,000").c_str());
    }
    const adminv1::CommandField* stamina = field("set-stamina", "value");
    CHECK(stamina && stamina->required() && stamina->has_minimum() && stamina->minimum() == 0, "set-stamina's value is required, 0 or more");
    for (const char* name : {"unkillable", "invulnerable", "infinite-stamina"}) {
        const adminv1::CommandField* s = field(name, "state");
        CHECK(s && s->type() == adminv1::COMMAND_FIELD_TYPE_CHOICE && s->required() && s->choices_size() == 2 && s->choices(0) == "on" && s->choices(1) == "off",
              (std::string(name) + "'s state is a required choice, on or off").c_str());
    }
    const adminv1::CommandField* resource = field("set-consumption", "resource");
    CHECK(resource && resource->type() == adminv1::COMMAND_FIELD_TYPE_CHOICE && resource->required() && resource->choices_size() == 4 && resource->choices(0) == "health" &&
              resource->choices(1) == "mana" && resource->choices(2) == "stamina" && resource->choices(3) == "all",
          "set-consumption's resource is a choice: health, mana, stamina, all");
    for (const char* name : {"set-consumption", "set-cooldowns"}) {
        const adminv1::CommandField* s = field(name, "scalar");
        CHECK(s && s->type() == adminv1::COMMAND_FIELD_TYPE_NUMBER && s->required() && s->has_minimum() && s->minimum() == 0 && s->has_maximum() && s->maximum() == 10,
              (std::string(name) + "'s scalar is a required number from 0 to 10").c_str());
    }
    const adminv1::CommandField* level = field("set-level", "level");
    CHECK(level && level->type() == adminv1::COMMAND_FIELD_TYPE_WHOLE_NUMBER && level->required() && level->has_minimum() && level->minimum() == 2 && level->has_maximum() &&
              level->maximum() == content::kMaxLevel,
          "set-level's level is a required whole number from 2 to the game's maximum level");
    const adminv1::AdminCommand* heal = admin_command_named(commands, "heal");
    CHECK(heal && heal->description().find("Stamina") != std::string::npos, "heal's description says it fills Stamina too");
    // every creature command names a character like the other character commands (the control app hands the player it picked to a command that acts on a character, and to no other):
    // the character is required and the first field, and the creature id is optional, has a list of options and follows the character
    for (const char* name : {"npc-kill", "npc-respawn", "npc-reset", "npc-heal", "npc-despawn", "npc-move"}) {
        const adminv1::AdminCommand* c = admin_command_named(commands, name);
        const adminv1::CommandField* who = c ? admin_field_named(*c, "character") : nullptr;
        const adminv1::CommandField* id = c ? admin_field_named(*c, "id") : nullptr;
        CHECK(c && c->acts_on_character() && who && who->type() == adminv1::COMMAND_FIELD_TYPE_CHARACTER && who->required() && c->fields_size() >= 2 && c->fields(0).name() == "character" &&
                  c->fields(1).name() == "id",
              (std::string(name) + " acts on a character: a required character first, then the creature id").c_str());
        CHECK(id && !id->required() && id->has_options() && id->searchable() && id->depends_on_size() == 1 && id->depends_on(0) == "character",
              (std::string(name) + "'s creature id is optional and its options follow the character").c_str());
    }
    // the ranges are held on the run call too
    GmTravel travel = make_travel(h);
    CHECK(cheat(travel, "set-max-health", {{"character", "cyb"}, {"value", "0"}}).status == GmStatus::InvalidArgument, "a maximum of 0 is outside the list's range");
    CHECK(cheat(travel, "set-max-mana", {{"character", "cyb"}, {"value", "10000001"}}).status == GmStatus::InvalidArgument, "a maximum above 10,000,000 is outside it");
    CHECK(cheat(travel, "set-consumption", {{"character", "cyb"}, {"resource", "gold"}, {"scalar", "1"}}).status == GmStatus::InvalidArgument, "a resource that is not a choice is refused");
    CHECK(cheat(travel, "set-cooldowns", {{"character", "cyb"}, {"scalar", "11"}}).status == GmStatus::InvalidArgument, "a scalar above 10 is refused");
    CHECK(cheat(travel, "unkillable", {{"character", "cyb"}, {"state", "maybe"}}).status == GmStatus::InvalidArgument, "a state that is not on or off is refused");
    CHECK(cheat(travel, "set-level", {{"character", "cyb"}, {"level", "1"}}).status == GmStatus::InvalidArgument, "level 1 is outside the list's range");
    // the app's flow for a creature command, as the page models it for a command that acts on a character: the options query carries chosen.character and the run body carries
    // fields.character (and only that, for an empty creature id)
    for (const char* name : {"npc-kill", "npc-respawn", "npc-reset", "npc-heal", "npc-despawn", "npc-move"}) {
        const GmOptions options = travel.field_options(name, "id", {{"character", "cyb"}}, "", 0, 0);
        CHECK(options.status == GmStatus::Ok && options.options.empty() && !options.note.empty(),
              (std::string(name) + ": the options query with chosen.character is answered (no creature stands in this world)").c_str());
        std::map<std::string, std::string> body = {{"character", "cyb"}};
        if (std::string(name) == "npc-move") body.insert({{"x", "1"}, {"y", "2"}});
        const GmRunResult by_target = cheat(travel, name, body);
        CHECK(by_target.status == GmStatus::FailedPrecondition && by_target.message == "cyb targets no creature" && by_target.character == "cyb",
              (std::string(name) + ": the run body with only fields.character acts on the character's target (it has none: \"cyb targets no creature\")").c_str());
        const GmRunResult no_character = cheat(travel, name, std::string(name) == "npc-move" ? std::map<std::string, std::string>{{"id", "5"}, {"x", "1"}, {"y", "2"}} : std::map<std::string, std::string>{{"id", "5"}});
        CHECK(no_character.status == GmStatus::InvalidArgument && no_character.message.find("required") != std::string::npos,
              (std::string(name) + ": a run with no character is refused like every character command (the field is required)").c_str());
    }
    for (const char* name : kTools) {
        std::map<std::string, std::string> fields = valid_fields(name);
        fields["character"] = "nobody";
        const GmRunResult nobody = cheat(travel, name, fields);
        CHECK(nobody.status == GmStatus::NotFound && nobody.message.find("not in the world") != std::string::npos, (std::string(name) + " on a character that is not in the world is answered \"not in the world\"").c_str());
    }
}
AOC_REGISTER_TEST(test_gm_cheats_command_table);

// ---- the creature commands through the admin API ---------------------------------------------------------------------------------------------------------------------

static void test_gm_cheats_creature_commands_through_the_admin_api() {
    std::printf("the creature commands through the admin API: the options follow chosen.character, a run with only fields.character finds the creature the character targets\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    Admin a(h);
    // two creatures in the world's registry (no tick runs while they stand there: they are bare actors); the character targets the second
    const auto add = [&](uint64_t id, const char* name, double x, double y) {
        world::WorldActor w;
        w.id = id;
        w.kind = world::ActorKind::Npc;
        w.actor.guid.ObjectId = id;
        w.x = x;
        w.y = y;
        w.z = 1098.0;
        w.npc.name = name;
        w.npc.collision_cylinder = id + 1;
        return h.fx.world->registry().add(w);
    };
    CHECK(add(9010, "Wolf", 3000.0, 0.0) && add(9020, "Bear", 500.0, 0.0), "(a Wolf 30 m and a Bear 5 m from the character join the registry)");
    const auto options = [&](const std::map<std::string, std::string>& chosen) {
        grpc::ClientContext ctx;
        Admin::authorize(ctx, kToken);
        adminv1::ListFieldOptionsRequest rq;
        rq.set_command("npc-kill");
        rq.set_field("id");
        for (const auto& [k, v] : chosen) (*rq.mutable_chosen())[k] = v;
        adminv1::ListFieldOptionsResponse rs;
        const grpc::Status s = a.via_net_thread([&] { return a.stub->ListFieldOptions(&ctx, rq, &rs); });
        return std::make_pair(s, rs);
    };
    // nobody targeted: the nearest first, with the distances, and the note says the character targets nothing
    const auto nearest = options({{"character", "cyb"}});
    CHECK(nearest.first.ok() && nearest.second.options_size() == 2 && nearest.second.options(0).value() == "9020" && nearest.second.options(1).value() == "9010" &&
              nearest.second.options(0).label().find("(5 m)") != std::string::npos && nearest.second.note().find("targets no creature") != std::string::npos,
          "ListFieldOptions with chosen.character: the creatures nearest to the character first, 5 m then 30 m");
    const auto by_name = options({});
    CHECK(by_name.first.ok() && by_name.second.options_size() == 2 && by_name.second.options(0).value() == "9020" && by_name.second.options(0).label().find("(5 m)") == std::string::npos,
          "... without it, by name as before (Bear, Wolf; no distances)");
    // the run with only the character: no target
    const AdminRun none = admin_run(a, "npc-kill", {{"character", "cyb"}});
    CHECK(none.status.error_code() == grpc::StatusCode::FAILED_PRECONDITION && none.status.error_message() == "cyb targets no creature", "RunCommand npc-kill with only fields.character and no target: \"cyb targets no creature\"");
    CHECK(admin_run(a, "npc-kill", {}).status.error_code() == grpc::StatusCode::INVALID_ARGUMENT, "RunCommand npc-kill with no character: refused, the character is required");
    CHECK(admin_run(a, "npc-kill", {{"character", "nobody"}}).status.error_code() == grpc::StatusCode::NOT_FOUND, "RunCommand npc-kill for a character that is not in the world: NotFound");
    // the character targets the Wolf (the client's ServerSetActiveTarget; nothing ticks)
    {
        const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
        repl::RpcParams p;
        repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "Slot", repl::Value::u64(1));
        emit::FIntrepidNetworkGUID g;
        g.ObjectId = 9010;
        repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "InActiveTarget", repl::Value(g));
        h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(pawn, "ServerSetActiveTarget", p), true)});
    }
    CHECK(h.s->active_target(1) == 9010, "(the character targets the Wolf)");
    const auto with_target = options({{"character", "cyb"}});
    CHECK(with_target.first.ok() && with_target.second.options_size() == 2 && with_target.second.options(0).value() == "9010" && with_target.second.options(0).label().rfind("your target: ", 0) == 0 &&
              with_target.second.options(0).label().find("(30 m)") != std::string::npos && with_target.second.options(1).value() == "9020",
          "ListFieldOptions with chosen.character: the target first (\"your target: Wolf #9010 (30 m)\"), then the Bear");
    // the run finds the Wolf in the world that holds the character: the answer is the kill's own (this world has no fights), not "targets no creature" and not "no creature with the actor id"
    const AdminRun found = admin_run(a, "npc-kill", {{"character", "cyb"}});
    CHECK(found.status.error_code() == grpc::StatusCode::FAILED_PRECONDITION && found.status.error_message().find("fights are switched off") != std::string::npos,
          "RunCommand npc-kill with only fields.character reaches the Wolf the character targets (the world answers that its fights are off)");
    // an id given wins over the target
    const AdminRun by_id = admin_run(a, "npc-kill", {{"character", "cyb"}, {"id", "9999"}});
    CHECK(by_id.status.error_code() == grpc::StatusCode::NOT_FOUND && by_id.status.error_message().find("9999") != std::string::npos, "with an id too, the id wins (the answer names 9999, not the Wolf)");
    // a target that is no creature (the character's own pawn): refused
    {
        const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
        repl::RpcParams p;
        repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "Slot", repl::Value::u64(1));
        repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "InActiveTarget", repl::Value(h.s->bootstrap().setup().guids.pawn));
        h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(pawn, "ServerSetActiveTarget", p), true)});
    }
    CHECK(admin_run(a, "npc-heal", {{"character", "cyb"}}).status.error_message() == "cyb targets no creature", "a character that targets itself targets no creature");
}
AOC_REGISTER_TEST(test_gm_cheats_creature_commands_through_the_admin_api);

// ---- the maxima ------------------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_cheats_maxima() {
    std::printf("set-max-health, set-max-mana and set-max-stamina: the stat item, a lowered maximum, the engine's own maximum put back\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return cheat(travel, command, std::move(fields)); };
    const double own_health = stat_of(*h.s, content::kGuidMaxHealth), own_mana = stat_of(*h.s, content::kGuidMaxMana), own_stamina = stat_of(*h.s, content::kGuidMaxStamina);
    CHECK(own_health > 0 && own_mana > 0 && own_stamina > 0 && own_health < 10000 && own_mana < 10000, "(the character has Health, Mana and Stamina of its own)");

    // ---- Health
    const size_t from = h.got.size();
    const GmRunResult raised = run("set-max-health", {{"character", "cyb"}, {"value", "50000"}});
    CHECK(raised.status == GmStatus::Ok && one_line(raised.message) && raised.message.find("50000") != std::string::npos && raised.message.find("maximum Health") != std::string::npos,
          "set-max-health 50000: one plain line that says the new maximum");
    CHECK(near_to(stat_of(*h.s, content::kGuidMaxHealth), 50000.0, 0.01) && near_to(pawn_value(h, content::kGuidMaxHealth), 50000.0, 0.01), "the stat item (the engine's and the client's pawn) says 50,000");
    CHECK(near_to(stat_of(*h.s, content::kGuidHealth), own_health, 0.01), "a raised maximum does not fill Health");
    h.step();
    CHECK(!chains_on(h, h.pawn_ch, from).empty(), "the client is sent the ability update that carries the new maximum");
    CHECK(near_to(shown_value(h, content::kGuidMaxHealth), 50000.0, 0.01), "the pawn the other players are shown carries it too (their nameplate)");
    const GmRunResult healed = run("heal", {{"character", "cyb"}});
    CHECK(healed.status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidHealth), 50000.0, 0.01) && near_to(pawn_value(h, content::kGuidHealth), 50000.0, 0.01), "heal fills Health to 50,000");
    h.s->take_damage(h.conn, 1000.0, h.t);
    CHECK(near_to(stat_of(*h.s, content::kGuidHealth), 49000.0, 0.01), "a hit takes from 50,000: 49,000 are left");
    const GmRunResult lowered = run("set-max-health", {{"character", "cyb"}, {"value", "100"}});
    CHECK(lowered.status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidMaxHealth), 100.0, 0.01) && near_to(stat_of(*h.s, content::kGuidHealth), 100.0, 0.01) &&
              near_to(pawn_value(h, content::kGuidHealth), 100.0, 0.01),
          "a maximum of 100 with Health at 49,000: Health is held at 100 (the engine's and the client's)");
    CHECK(lowered.message.find("went from 49000 to 100") != std::string::npos, "... and the answer says what Health went from and to");
    h.step();
    CHECK(near_to(shown_value(h, content::kGuidHealth), 100.0, 0.01), "(the other players are shown the held Health)");
    // the engine's own maximum back: no value
    run("set-max-health", {{"character", "cyb"}, {"value", "50000"}});
    run("heal", {{"character", "cyb"}});
    const GmRunResult own = run("set-max-health", {{"character", "cyb"}});
    CHECK(own.status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidMaxHealth), own_health, 0.01) && near_to(pawn_value(h, content::kGuidMaxHealth), own_health, 0.01),
          "no value: the character's own maximum is back (the stat item too)");
    CHECK(near_to(stat_of(*h.s, content::kGuidHealth), own_health, 0.01) && own.message.find("its own again") != std::string::npos, "... and Health, which stood at 50,000, is held at it; the answer says so");
    const GmRunResult empty_text = run("set-max-health", {{"character", "cyb"}, {"value", ""}});
    CHECK(empty_text.status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidMaxHealth), own_health, 0.01), "an empty value counts as no value (a form sends one)");

    // ---- Mana
    CHECK(run("set-max-mana", {{"character", "cyb"}, {"value", "40000"}}).status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidMaxMana), 40000.0, 0.01) &&
              near_to(pawn_value(h, content::kGuidMaxMana), 40000.0, 0.01) && near_to(stat_of(*h.s, content::kGuidMana), own_mana, 0.01),
          "set-max-mana 40000: the stat item says it, Mana is not filled");
    run("heal", {{"character", "cyb"}});
    CHECK(near_to(stat_of(*h.s, content::kGuidMana), 40000.0, 0.01), "heal fills Mana to 40,000");
    CHECK(run("set-max-mana", {{"character", "cyb"}, {"value", "50"}}).status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidMana), 50.0, 0.01) && near_to(pawn_value(h, content::kGuidMana), 50.0, 0.01),
          "a maximum of 50: Mana is held at 50");
    CHECK(run("set-max-mana", {{"character", "cyb"}}).status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidMaxMana), own_mana, 0.01), "no value: the character's own Mana maximum is back");

    // ---- Stamina (the owner-only array, the ability runtime's own value)
    const GmRunResult sp = run("set-max-stamina", {{"character", "cyb"}, {"value", "500"}});
    CHECK(sp.status == GmStatus::Ok && h.s->abilities() && near_to(h.s->abilities()->max_stamina(), 500.0, 0.01) && near_to(stat_of(*h.s, content::kGuidMaxStamina), 500.0, 0.01) &&
              near_to(pawn_value(h, content::kGuidMaxStamina), 500.0, 0.01),
          "set-max-stamina 500: the runtime's maximum, the engine's and the client's stat item (the owner-only array) say 500");
    CHECK(near_to(stamina_of(h), own_stamina, 0.5), "a raised maximum does not fill Stamina");
    const GmRunResult set_sp = run("set-stamina", {{"character", "cyb"}, {"value", "400"}});
    CHECK(set_sp.status == GmStatus::Ok && near_to(stamina_of(h), 400.0, 0.01) && near_to(pawn_value(h, content::kGuidStamina), 400.0, 0.01) && one_line(set_sp.message),
          "set-stamina 400: the runtime's Stamina and the client's item are 400");
    CHECK(run("set-stamina", {{"character", "cyb"}, {"value", "9999"}}).status == GmStatus::Ok && near_to(stamina_of(h), 500.0, 0.01), "a Stamina above the maximum is held at the maximum");
    CHECK(run("set-max-stamina", {{"character", "cyb"}, {"value", "300"}}).status == GmStatus::Ok && near_to(stamina_of(h), 300.0, 0.01) && near_to(pawn_value(h, content::kGuidStamina), 300.0, 0.01),
          "a maximum of 300 with Stamina at 500: Stamina is held at 300");
    CHECK(run("set-max-stamina", {{"character", "cyb"}}).status == GmStatus::Ok && near_to(h.s->abilities()->max_stamina(), own_stamina, 0.01) && near_to(stat_of(*h.s, content::kGuidMaxStamina), own_stamina, 0.01),
          "no value: the character's own Stamina maximum is back");
    CHECK(near_to(stamina_of(h), std::min(300.0, own_stamina), 0.01), "(Stamina stays where it was, held under the maximum)");

    // ---- heal fills Stamina too
    run("set-stamina", {{"character", "cyb"}, {"value", "1"}});
    const GmRunResult heal_all = run("heal", {{"character", "cyb"}});
    CHECK(heal_all.status == GmStatus::Ok && near_to(stamina_of(h), own_stamina, 0.01) && heal_all.message.find("Stamina") != std::string::npos && heal_all.message.find("healed to full Health and Mana") != std::string::npos,
          "heal fills Stamina too, and says so");

    // ---- a dead character is revived first
    run("kill", {{"character", "cyb"}});
    CHECK(h.s->dead() && run("set-max-health", {{"character", "cyb"}, {"value", "5"}}).message.find("dead") != std::string::npos && run("set-stamina", {{"character", "cyb"}, {"value", "5"}}).status != GmStatus::Ok,
          "a dead character's maximum and Stamina are not changed: it is revived first");
    run("revive", {{"character", "cyb"}});

    // ---- gm-state says what is held
    run("set-max-health", {{"character", "cyb"}, {"value", "777"}});
    const GmRunResult state = run("gm-state", {{"character", "cyb"}});
    CHECK(state.status == GmStatus::Ok && one_line(state.message) && state.message.find("maximum Health 777 (set by a game master)") != std::string::npos &&
              state.message.find("maximum Mana") != std::string::npos && state.message.find("(its own)") != std::string::npos && state.message.find("unkillable off") != std::string::npos,
          "gm-state lists the maxima (the one set and the character's own), the switches and the scalars in one line");
}
AOC_REGISTER_TEST(test_gm_cheats_maxima);

// ---- unkillable and invulnerable ---------------------------------------------------------------------------------------------------------------------------------

static void test_gm_cheats_unkillable() {
    std::printf("unkillable: a loss leaves 1 Health, kill and set-health 0 are refused, the CombatInfo bool is set, off lets the next blow kill\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return cheat(travel, command, std::move(fields)); };
    CHECK(!h.s->bootstrap().gm_flags().unkillable && !h.s->gm_rules().unkillable, "(a new character is killable)");
    const size_t from = h.got.size();
    const GmRunResult on = run("unkillable", {{"character", "cyb"}, {"state", "on"}});
    CHECK(on.status == GmStatus::Ok && one_line(on.message) && on.message.find("unkillable is on") != std::string::npos && h.s->gm_rules().unkillable, "unkillable on: the character holds the rule and the answer says it is on");
    CHECK(h.s->bootstrap().gm_flags().unkillable && !h.s->bootstrap().gm_flags().invulnerable && !h.s->bootstrap().gm_flags().infinite_stamina, "CombatInfo.bUnkillable is set on the pawn (and no other flag)");
    h.step();
    CHECK(!chains_on(h, h.pawn_ch, from).empty(), "... and the pawn's update is sent to the client");
    CHECK(run("unkillable", {{"character", "cyb"}, {"state", "on"}}).message.find("already") != std::string::npos, "turning it on again says so");
    h.s->take_damage(h.conn, 1.0e9, h.t);
    h.step();
    CHECK(!h.s->dead() && near_to(stat_of(*h.s, content::kGuidHealth), 1.0, 0.001) && near_to(pawn_value(h, content::kGuidHealth), 1.0, 0.001), "a loss far bigger than the Health leaves 1 Health (the engine's and the client's), and no death");
    h.s->take_damage(h.conn, 5.0, h.t);
    CHECK(!h.s->dead() && near_to(stat_of(*h.s, content::kGuidHealth), 1.0, 0.001) && h.s->deaths() == 0, "a second loss at 1 Health leaves 1 again");
    const GmRunResult kill = run("kill", {{"character", "cyb"}});
    CHECK(kill.status == GmStatus::FailedPrecondition && kill.message.find("is unkillable") != std::string::npos && kill.message.find("turn it off first") != std::string::npos && !h.s->dead(),
          "kill is refused: \"cyb is unkillable: turn it off first\"");
    const GmRunResult zero = run("set-health", {{"character", "cyb"}, {"value", "0"}});
    CHECK(zero.status == GmStatus::FailedPrecondition && zero.message.find("is unkillable") != std::string::npos && !h.s->dead(), "set-health 0 is refused with the same words");
    CHECK(run("set-health", {{"character", "cyb"}, {"value", "20"}}).status == GmStatus::Ok && near_to(stat_of(*h.s, content::kGuidHealth), 20.0, 0.001), "set-health 20 still works");
    run("heal", {{"character", "cyb"}});
    // a Health set to 0 through set_current_value (the duels, the respawns ...) is held at 1
    h.s->set_current_value(content::kGuidHealth, 0.0f);
    h.step();
    CHECK(!h.s->dead() && near_to(stat_of(*h.s, content::kGuidHealth), 1.0, 0.001), "a Health set to 0 through set_current_value is held at 1 and the character does not die");
    // the last net: a Health that fell to 0 by a path nobody thought of (the engine's copy written directly) is put back to 1 at the next check, with no death
    run("heal", {{"character", "cyb"}});
    const_cast<stats::CharacterStats*>(h.s->character_stats())->set_current(content::kGuidHealth, 0.0f);
    h.step();
    CHECK(!h.s->dead() && h.s->deaths() == 0 && near_to(stat_of(*h.s, content::kGuidHealth), 1.0, 0.001), "a Health at 0 by any other path is put back to 1 by the death check: the character does not die");
    // off: the next blow kills
    const GmRunResult off = run("unkillable", {{"character", "cyb"}, {"state", "off"}});
    CHECK(off.status == GmStatus::Ok && !h.s->gm_rules().unkillable && !h.s->bootstrap().gm_flags().unkillable, "unkillable off: the rule and the CombatInfo bool go down");
    h.s->take_damage(h.conn, 1.0e9, h.t);
    h.step();
    CHECK(h.s->dead() && h.s->deaths() == 1, "off, the next big loss kills");
    CHECK(run("unkillable", {{"character", "cyb"}, {"state", "on"}}).message.find("dead") != std::string::npos, "a dead character cannot be made unkillable: it is revived first");
}
AOC_REGISTER_TEST(test_gm_cheats_unkillable);

static void test_gm_cheats_invulnerable() {
    std::printf("invulnerable: a loss changes nothing, kill and set-health 0 are refused, the CombatInfo bool is set\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return cheat(travel, command, std::move(fields)); };
    const double health = stat_of(*h.s, content::kGuidHealth);
    const GmRunResult on = run("invulnerable", {{"character", "cyb"}, {"state", "on"}});
    CHECK(on.status == GmStatus::Ok && h.s->gm_rules().invulnerable && h.s->bootstrap().gm_flags().invulnerable && !h.s->bootstrap().gm_flags().unkillable, "invulnerable on: the rule and CombatInfo.bInvulnerable");
    h.s->take_damage(h.conn, 1.0e9, h.t);
    h.step();
    CHECK(!h.s->dead() && near_to(stat_of(*h.s, content::kGuidHealth), health, 0.001) && near_to(pawn_value(h, content::kGuidHealth), health, 0.001), "a huge loss takes nothing: Health is as it was");
    const GmRunResult kill = run("kill", {{"character", "cyb"}});
    CHECK(kill.status == GmStatus::FailedPrecondition && kill.message.find("is invulnerable") != std::string::npos && kill.message.find("turn it off first") != std::string::npos && !h.s->dead(),
          "kill is refused: \"cyb is invulnerable: turn it off first\"");
    CHECK(run("set-health", {{"character", "cyb"}, {"value", "0"}}).status == GmStatus::FailedPrecondition, "set-health 0 is refused too");
    run("unkillable", {{"character", "cyb"}, {"state", "on"}});
    CHECK(run("kill", {{"character", "cyb"}}).message.find("unkillable and invulnerable") != std::string::npos, "with both on the refusal names both");
    CHECK(run("gm-state", {{"character", "cyb"}}).message.find("unkillable on, invulnerable on") != std::string::npos, "gm-state lists both switches");
    run("invulnerable", {{"character", "cyb"}, {"state", "off"}});
    run("unkillable", {{"character", "cyb"}, {"state", "off"}});
    h.s->take_damage(h.conn, 10.0, h.t);
    CHECK(near_to(stat_of(*h.s, content::kGuidHealth), health - 10.0, 0.01), "off, losses land again");
}
AOC_REGISTER_TEST(test_gm_cheats_invulnerable);

// ---- the scalars and infinite stamina ---------------------------------------------------------------------------------------------------------------------------

static void test_gm_cheats_scalars() {
    std::printf("set-consumption, set-cooldowns and infinite-stamina: a Dodge's Stamina and cooldown, and the CombatInfo bool\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.s->teach_ability(kDodgeAbility);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return cheat(travel, command, std::move(fields)); };
    int32_t id = 0;
    const auto fill = [&] {
        run("set-max-stamina", {{"character", "cyb"}, {"value", "1000"}});
        run("set-stamina", {{"character", "cyb"}, {"value", "1000"}});
    };
    const auto spent_by_one_dodge = [&] {
        fill();
        h.run(milliseconds(1700));   // (the last Dodge's cooldown and exertion pause are over)
        const double before = stamina_of(h);
        dodge(h, ++id);
        return before - stamina_of(h);
    };
    CHECK(near_to(spent_by_one_dodge(), 50.0, 0.5), "a Dodge takes 50 Stamina (the game's own number)");
    CHECK(run("set-consumption", {{"character", "cyb"}, {"resource", "stamina"}, {"scalar", "0.5"}}).status == GmStatus::Ok && near_to(spent_by_one_dodge(), 25.0, 0.5), "Stamina costs x0.5: a Dodge takes 25");
    const GmRunResult none = run("set-consumption", {{"character", "cyb"}, {"resource", "stamina"}, {"scalar", "0"}});
    CHECK(none.status == GmStatus::Ok && one_line(none.message) && none.message.find("x0 now (were x0.5)") != std::string::npos && near_to(spent_by_one_dodge(), 0.0, 0.01), "Stamina costs x0: a Dodge takes nothing, and the answer says what it was");
    run("set-consumption", {{"character", "cyb"}, {"resource", "stamina"}, {"scalar", "1"}});
    CHECK(near_to(spent_by_one_dodge(), 50.0, 0.5), "back at x1: a Dodge takes 50 again");
    // a Sprint charge too
    // infinite stamina
    const size_t from = h.got.size();
    const GmRunResult infinite = run("infinite-stamina", {{"character", "cyb"}, {"state", "on"}});
    CHECK(infinite.status == GmStatus::Ok && h.s->gm_rules().infinite_stamina && h.s->bootstrap().gm_flags().infinite_stamina && !h.s->bootstrap().gm_flags().unkillable,
          "infinite-stamina on: the rule and CombatInfo.bInfiniteStamina");
    h.step();
    CHECK(!chains_on(h, h.pawn_ch, from).empty(), "... sent to the client with the pawn's update");
    CHECK(near_to(spent_by_one_dodge(), 0.0, 0.01), "with infinite stamina a Dodge takes nothing");
    run("set-stamina", {{"character", "cyb"}, {"value", "0"}});
    h.run(milliseconds(1700));
    const double before_poor = stamina_of(h);
    dodge(h, ++id);
    CHECK(before_poor < 20.0 && h.s->abilities()->evading(), "with next to no Stamina a Dodge still starts while Stamina is infinite");
    run("infinite-stamina", {{"character", "cyb"}, {"state", "off"}});
    h.run(milliseconds(1700));
    dodge(h, ++id);
    CHECK(before_poor < 20.0 && !h.s->abilities()->evading(), "... and without infinite stamina the same Dodge is refused: the Stamina is not there");
    run("infinite-stamina", {{"character", "cyb"}, {"state", "on"}});
    run("infinite-stamina", {{"character", "cyb"}, {"state", "off"}});
    CHECK(!h.s->bootstrap().gm_flags().infinite_stamina && near_to(spent_by_one_dodge(), 50.0, 0.5), "infinite-stamina off: the bool goes down and a Dodge takes 50 again");

    // the Dodge's cooldown: 0.65 s; a second Dodge 0.4 s after the first is refused, and accepted when the cooldowns are x0.5 (0.325 s) or none
    const auto two_dodges_spend = [&](double gap_ms) {
        fill();
        h.run(milliseconds(1700));
        const double before = stamina_of(h);
        dodge(h, ++id);
        h.run(milliseconds(static_cast<int>(gap_ms) - 40));
        dodge(h, ++id);
        return before - stamina_of(h);
    };
    CHECK(near_to(two_dodges_spend(400), 50.0, 0.5), "cooldowns x1: a second Dodge 0.4 s after the first is refused (one Dodge's Stamina is spent)");
    const GmRunResult half = run("set-cooldowns", {{"character", "cyb"}, {"scalar", "0.5"}});
    CHECK(half.status == GmStatus::Ok && one_line(half.message) && half.message.find("x0.5 now") != std::string::npos && near_to(two_dodges_spend(400), 100.0, 0.5),
          "cooldowns x0.5: the Dodge's cooldown is 0.325 s, so the second Dodge 0.4 s later is accepted (two Dodges' Stamina)");
    run("set-cooldowns", {{"character", "cyb"}, {"scalar", "1"}});
    fill();
    h.run(milliseconds(1700));
    dodge(h, ++id);
    const GmRunResult zero = run("set-cooldowns", {{"character", "cyb"}, {"scalar", "0"}});
    CHECK(zero.status == GmStatus::Ok && h.s->abilities()->dodge_cooldown_until() < 0 && h.s->pipeline()->cooldowns_running() == 0 && zero.message.find("ended") != std::string::npos,
          "cooldowns x0: the running Dodge cooldown ends at once, and the answer says how many ended");
    CHECK(near_to(two_dodges_spend(100), 100.0, 0.5), "cooldowns x0: a second Dodge 0.1 s after the first is accepted");
    run("set-cooldowns", {{"character", "cyb"}, {"scalar", "1"}});
    CHECK(near_to(two_dodges_spend(400), 50.0, 0.5), "back at x1: the cooldown holds again");
    CHECK(run("gm-state", {{"character", "cyb"}}).message.find("cooldowns x1") != std::string::npos, "gm-state shows the scalars");
}
AOC_REGISTER_TEST(test_gm_cheats_scalars);

// ---- levels ----------------------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_cheats_set_level() {
    std::printf("set-level: raised to a level by the experience it lacks; a level at or below the current one and one past the cap are refused\n");
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.play();
    GmTravel travel = make_travel(h);
    const auto run = [&](const char* command, std::map<std::string, std::string> fields) { return cheat(travel, command, std::move(fields)); };
    const leveling::LevelCurve* curve = h.fx.world->level_curve();
    CHECK(curve != nullptr && curve->cap() >= 20, "(the world has the level curve, with a cap of 20 or more)");
    if (!curve || curve->cap() < 20) return;
    CHECK(h.s->progress().level == 1, "(a new character is level 1)");
    const size_t from = h.got.size();
    const GmRunResult ten = run("set-level", {{"character", "cyb"}, {"level", "10"}});
    CHECK(ten.status == GmStatus::Ok && h.s->progress().level == 10 && h.s->progress().xp == curve->xp_for(10) && one_line(ten.message) && ten.message.find("level 1 to level 10") != std::string::npos,
          "set-level 10: level 10 with the experience that level needs; the answer says level 1 to level 10");
    CHECK(h.s->levels_gained() == 9, "the level-up path ran for the nine levels (the ranks, the effects and the save are its)");
    h.run(milliseconds(100));
    CHECK(!chains_on(h, h.pc_ch, from).empty() || !chains_on(h, h.pawn_ch, from).empty(), "the client is sent the experience and level frames");
    const GmRunResult twenty = run("set-level", {{"character", "cyb"}, {"level", "20"}});
    CHECK(twenty.status == GmStatus::Ok && h.s->progress().level == 20 && twenty.message.find("level 10 to level 20") != std::string::npos, "set-level 20 from 10: level 20");
    CHECK(run("set-level", {{"character", "cyb"}, {"level", "20"}}).status == GmStatus::FailedPrecondition && run("set-level", {{"character", "cyb"}, {"level", "20"}}).message.find("level 20 already") != std::string::npos,
          "set-level to the level it has is refused");
    CHECK(run("set-level", {{"character", "cyb"}, {"level", "5"}}).status == GmStatus::FailedPrecondition && h.s->progress().level == 20, "set-level below its level is refused and nothing changes");
    if (curve->cap() < content::kMaxLevel) {
        const GmRunResult past = run("set-level", {{"character", "cyb"}, {"level", std::to_string(curve->cap() + 1)}});
        CHECK(past.status == GmStatus::FailedPrecondition && past.message.find("level cap is " + std::to_string(curve->cap())) != std::string::npos && h.s->progress().level == 20, "a level past the game's cap is refused, and the answer names the cap");
    }
    // a debt does not leave the level short
    Harness d(cyb_on_the_ground(), on_the_ground);
    d.play();
    GmTravel travel2 = make_travel(d);
    cheat(travel2, "set-level", {{"character", "cyb"}, {"level", "12"}});
    cheat(travel2, "kill", {{"character", "cyb"}});
    CHECK(d.s->progress().debt > 0, "(a death left an experience debt)");
    cheat(travel2, "revive", {{"character", "cyb"}});
    CHECK(cheat(travel2, "set-level", {{"character", "cyb"}, {"level", "15"}}).status == GmStatus::Ok && d.s->progress().level == 15, "with an experience debt the character still reaches the level asked (the debt is paid by the grant)");
}
AOC_REGISTER_TEST(test_gm_cheats_set_level);

// ---- the client's own calls --------------------------------------------------------------------------------------------------------------------------------------

namespace {

/// The 25 calls of the PlayerController's table this feature names, each with a value that would change something.
struct ClientCase {
    const char*                                                          name;
    std::function<void(const schema::RpcSchema&, repl::RpcParams&)>      fill;
    bool                                                                 answered;   // 22 of the 25
};

std::vector<ClientCase> client_cases() {
    const auto str_and_float = [](const char* sname, const char* s, const char* fname, float f) {
        return [=](const schema::RpcSchema& rpc, repl::RpcParams& p) {
            repl::set_rpc_param(rpc, p, sname, repl::Value::str(s));
            repl::set_rpc_param(rpc, p, fname, repl::Value::f32(f));
        };
    };
    const auto none = [](const schema::RpcSchema&, repl::RpcParams&) {};
    return {
        {"ServerSetHealth", with_float("Health", 5.0f), true},
        {"ServerSetMaxHealth", with_float("MaxHealth", 7777.0f), true},
        {"ServerMaxHealth", none, true},
        {"ServerSetMana", with_float("Mana", 5.0f), true},
        {"ServerSetMaxMana", with_float("MaxMana", 5555.0f), true},
        {"ServerMaxMana", none, true},
        {"ServerSetStamina", with_float("Stamina", 5.0f), true},
        {"ServerSetMaxStamina", with_float("MaxStamina", 444.0f), true},
        {"ServerMaxStamina", none, true},
        {"ServerSetInfiniteStamina", with_bool("bInfinite", true), true},
        {"ServerSetHealthConsumption", with_float("scalar", 0.5f), true},
        {"ServerSetManaConsumption", with_float("scalar", 0.25f), true},
        {"ServerSetStaminaConsumption", with_float("scalar", 0.75f), true},
        {"ServerSetStatConsumption", with_float("scalar", 0.1f), true},
        {"ServerSetUnkillable", with_bool("Unkillable", true), true},
        {"ServerSetInvulnerable", with_bool("Invulnerable", true), true},
        {"ServerSetCooldowns", with_float("scalar", 0.5f), true},
        {"ServerSetSpeed", with_float("SpeedMultiplier", 2.0f), true},
        {"ServerSetLevel", with_int("Level", 9), true},
        {"ServerAddLevels", with_int("numLevels", 2), true},
        {"ServerAddExperience", with_int("XPAmount", 100), true},
        {"ServerToggleMaxLevel", none, true},
        {"ServerSetStat", str_and_float("StatName", "Health", "StatValue", 5.0f), false},
        {"ServerSetForceLoot", with_bool("bForce", true), false},
        {"ServerSampleRewardsOfTargetCheat", with_int("SampleCount", 3), false},
    };
}

/// The client targets `object` in slot 1 (ServerSetActiveTarget on the pawn); an object of 0 clears the slot.
void client_targets(Harness& h, uint64_t object) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    repl::RpcParams p;
    repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "Slot", repl::Value::u64(1));
    if (object != 0) {
        emit::FIntrepidNetworkGUID g;
        g.ObjectId = object;
        repl::set_rpc_param(*pawn.rpc("ServerSetActiveTarget"), p, "InActiveTarget", repl::Value(g));
    }
    h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(pawn, "ServerSetActiveTarget", p), true)});
    h.run(milliseconds(300));
}

}  // namespace

static void test_gm_cheats_client_calls_off() {
    std::printf("the client's GM tool calls with the switch off: each of the 25 is logged and none is answered\n");
    LogCapture log;
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.s->teach_ability(kDodgeAbility);
    h.play();
    GmTravel travel = make_travel(h);
    h.fx.world->set_gm_port(&travel);
    CHECK(!h.fx.world->gm_commands(), "(the GM switch is off by default)");
    const std::vector<ClientCase> cases = client_cases();
    CHECK(cases.size() == 25, "(the 25 calls)");
    const double health = stat_of(*h.s, content::kGuidMaxHealth), mana = stat_of(*h.s, content::kGuidMaxMana);
    const size_t before = h.s->gm_rpcs_received();
    log.text.str("");
    for (const ClientCase& c : cases) send_call(h, c.name, c.fill);
    CHECK(h.s->gm_rpcs_received() == before + 25, "all 25 are received and counted");
    CHECK(h.s->gm_rpcs_answered() == 0 && h.s->gm_tool_calls_answered() == 0, "... and none is answered");
    bool logged = true;
    for (const ClientCase& c : cases) logged = logged && log.lines_with(std::string("the client sent ") + c.name + " (", "refused: GM commands are off") == 1;
    CHECK(logged, "each call is logged once, with its name and that the GM switch is off");
    CHECK(near_to(stat_of(*h.s, content::kGuidMaxHealth), health, 0.01) && near_to(stat_of(*h.s, content::kGuidMaxMana), mana, 0.01) && near_to(stat_of(*h.s, content::kGuidHealth), health, 0.01),
          "Health, Mana and the maxima are as they were");
    CHECK(h.s->gm_rules() == GmRules{} && h.s->gm_speed() == 1.0 && h.s->progress().level == 1 && h.s->progress().xp == 0, "no rule, no speed, no level, no experience changed");
    CHECK(!h.s->bootstrap().gm_flags().unkillable && !h.s->bootstrap().gm_flags().invulnerable && !h.s->bootstrap().gm_flags().infinite_stamina, "the pawn's three CombatInfo bools stay down");
    CHECK(log.lines_with("is not answered") == 3, "the three calls that are never answered are named once each, with the reason, even with the switch off");
}
AOC_REGISTER_TEST(test_gm_cheats_client_calls_off);

static void test_gm_cheats_client_calls_on() {
    std::printf("the client's GM tool calls with the switch on: each family changes what its admin command changes\n");
    LogCapture log;
    Harness h(cyb_on_the_ground(), on_the_ground);
    h.s->teach_ability(kDodgeAbility);
    h.play();
    GmTravel travel = make_travel(h);
    h.fx.world->set_gm_port(&travel);
    h.fx.world->set_gm_commands(true);
    const double own_health = stat_of(*h.s, content::kGuidMaxHealth);
    const auto call = [&](const char* name, const std::function<void(const schema::RpcSchema&, repl::RpcParams&)>& fill = [](const schema::RpcSchema&, repl::RpcParams&) {}) {
        const size_t before = h.s->gm_tool_calls_answered();
        send_call(h, name, fill);
        return h.s->gm_tool_calls_answered() - before;
    };
    // the maxima and the values
    CHECK(call("ServerSetMaxHealth", with_float("MaxHealth", 7777.0f)) == 1 && near_to(stat_of(*h.s, content::kGuidMaxHealth), 7777.0, 0.01) && near_to(pawn_value(h, content::kGuidMaxHealth), 7777.0, 0.01),
          "ServerSetMaxHealth: the maximum Health is 7,777 (the stat item too)");
    CHECK(call("ServerSetHealth", with_float("Health", 5.0f)) == 1 && stat_of(*h.s, content::kGuidHealth) >= 4.99 && stat_of(*h.s, content::kGuidHealth) < 60.0,
          "ServerSetHealth: Health is 5 (the regeneration of the 300 ms that followed may have added a little)");
    CHECK(call("ServerMaxHealth") == 1 && near_to(stat_of(*h.s, content::kGuidHealth), 7777.0, 0.01), "ServerMaxHealth: Health is filled to the maximum");
    CHECK(call("ServerSetMaxMana", with_float("MaxMana", 5555.0f)) == 1 && near_to(stat_of(*h.s, content::kGuidMaxMana), 5555.0, 0.01), "ServerSetMaxMana: the maximum Mana is 5,555");
    CHECK(call("ServerSetMana", with_float("Mana", 5.0f)) == 1 && stat_of(*h.s, content::kGuidMana) >= 4.99 && stat_of(*h.s, content::kGuidMana) < 60.0, "ServerSetMana: Mana is 5 (plus the regeneration of the 300 ms that followed)");
    CHECK(call("ServerMaxMana") == 1 && near_to(stat_of(*h.s, content::kGuidMana), 5555.0, 0.01), "ServerMaxMana: Mana is filled");
    CHECK(call("ServerSetMaxStamina", with_float("MaxStamina", 444.0f)) == 1 && h.s->abilities() && near_to(h.s->abilities()->max_stamina(), 444.0, 0.01), "ServerSetMaxStamina: the maximum Stamina is 444");
    CHECK(call("ServerSetStamina", with_float("Stamina", 100.0f)) == 1 && stamina_of(h) >= 99.99 && stamina_of(h) < 130.0, "ServerSetStamina: Stamina is 100 (plus the regeneration of the 300 ms that followed)");
    CHECK(call("ServerMaxStamina") == 1 && near_to(stamina_of(h), 444.0, 0.01), "ServerMaxStamina: Stamina is filled");
    CHECK(call("ServerSetMaxHealth", [](const schema::RpcSchema&, repl::RpcParams&) {}) == 0 && near_to(stat_of(*h.s, content::kGuidMaxHealth), 7777.0, 0.01), "a maximum of 0 (no parameter on the wire) is refused");
    // the switches
    CHECK(call("ServerSetUnkillable", with_bool("Unkillable", true)) == 1 && h.s->gm_rules().unkillable && h.s->bootstrap().gm_flags().unkillable, "ServerSetUnkillable true: unkillable, CombatInfo.bUnkillable");
    CHECK(call("ServerSetUnkillable") == 1 && !h.s->gm_rules().unkillable && !h.s->bootstrap().gm_flags().unkillable, "ServerSetUnkillable with no value (false is not on the wire): off");
    CHECK(call("ServerSetInvulnerable", with_bool("Invulnerable", true)) == 1 && h.s->gm_rules().invulnerable && h.s->bootstrap().gm_flags().invulnerable, "ServerSetInvulnerable true: invulnerable");
    CHECK(call("ServerSetInvulnerable") == 1 && !h.s->gm_rules().invulnerable, "ServerSetInvulnerable false: off");
    CHECK(call("ServerSetInfiniteStamina", with_bool("bInfinite", true)) == 1 && h.s->gm_rules().infinite_stamina && h.s->bootstrap().gm_flags().infinite_stamina, "ServerSetInfiniteStamina true: infinite stamina");
    CHECK(call("ServerSetInfiniteStamina") == 1 && !h.s->gm_rules().infinite_stamina, "ServerSetInfiniteStamina false: off");
    // the scalars
    CHECK(call("ServerSetHealthConsumption", with_float("scalar", 0.5f)) == 1 && h.s->gm_rules().health_cost == 0.5, "ServerSetHealthConsumption 0.5");
    CHECK(call("ServerSetManaConsumption", with_float("scalar", 0.25f)) == 1 && h.s->gm_rules().mana_cost == 0.25, "ServerSetManaConsumption 0.25");
    CHECK(call("ServerSetStaminaConsumption", with_float("scalar", 0.75f)) == 1 && h.s->gm_rules().stamina_cost == 0.75, "ServerSetStaminaConsumption 0.75");
    CHECK(call("ServerSetStatConsumption", with_float("scalar", 2.0f)) == 1 && h.s->gm_rules().health_cost == 2.0 && h.s->gm_rules().mana_cost == 2.0 && h.s->gm_rules().stamina_cost == 2.0,
          "ServerSetStatConsumption 2: all three");
    CHECK(call("ServerSetStatConsumption", with_float("scalar", 11.0f)) == 0 && h.s->gm_rules().health_cost == 2.0, "a scalar above 10 is refused and nothing changes");
    CHECK(call("ServerSetCooldowns", with_float("scalar", 0.5f)) == 1 && h.s->gm_rules().cooldown == 0.5, "ServerSetCooldowns 0.5");
    // the speed
    CHECK(call("ServerSetSpeed", with_float("SpeedMultiplier", 2.0f)) == 1 && h.s->gm_speed() == 2.0, "ServerSetSpeed 2: the GM run speed");
    CHECK(call("ServerSetSpeed", with_float("SpeedMultiplier", 20.0f)) == 0 && h.s->gm_speed() == 2.0, "ServerSetSpeed 20 (outside 0.5 to 10) is refused");
    // levels and experience
    CHECK(call("ServerSetLevel", with_int("Level", 9)) == 1 && h.s->progress().level == 9, "ServerSetLevel 9: level 9");
    CHECK(call("ServerAddLevels", with_int("numLevels", 2)) == 1 && h.s->progress().level == 11, "ServerAddLevels 2: level 11");
    const int64_t xp = h.s->progress().xp;
    CHECK(call("ServerAddExperience", with_int("XPAmount", 100)) == 1 && h.s->progress().xp == xp + 100, "ServerAddExperience 100: +100 experience");
    CHECK(call("ServerAddExperience", [](const schema::RpcSchema& rpc, repl::RpcParams& p) {
              repl::set_rpc_param(rpc, p, "XPAmount", repl::Value::i64(100));
              repl::set_rpc_param(rpc, p, "Debt", repl::Value::boolean(true));
          }) == 0 && h.s->progress().xp == xp + 100,
          "ServerAddExperience with Debt is refused (experience debt is not built)");
    CHECK(call("ServerAddExperience", [](const schema::RpcSchema& rpc, repl::RpcParams& p) {
              repl::set_rpc_param(rpc, p, "XPAmount", repl::Value::i64(100));
              repl::set_rpc_param(rpc, p, "bGiveNodeExperience", repl::Value::boolean(true));
          }) == 0 && h.s->progress().xp == xp + 100,
          "... and so is one with bGiveNodeExperience");
    // bApplyToTarget: no target, the player's own pawn as the target, a target that is no player
    const auto add_levels_to_target = [](const schema::RpcSchema& rpc, repl::RpcParams& p) {
        repl::set_rpc_param(rpc, p, "numLevels", repl::Value::i64(1));
        repl::set_rpc_param(rpc, p, "bApplyToTarget", repl::Value::boolean(true));
    };
    CHECK(call("ServerAddLevels", add_levels_to_target) == 0 && h.s->progress().level == 11, "bApplyToTarget with no target: refused, nothing changes");
    client_targets(h, h.s->bootstrap().setup().guids.pawn.ObjectId);
    CHECK(h.s->active_target(1) == h.s->bootstrap().setup().guids.pawn.ObjectId, "(the client targets its own pawn)");
    CHECK(call("ServerAddLevels", add_levels_to_target) == 1 && h.s->progress().level == 12, "bApplyToTarget on a targeted player (the character itself): that player gets the level");
    client_targets(h, 987654321ull);
    CHECK(call("ServerAddLevels", add_levels_to_target) == 0 && h.s->progress().level == 12, "a target that is no actor of the world leaves the slot empty: refused");
    const int cap = h.fx.world->level_curve() ? h.fx.world->level_curve()->cap() : 0;
    CHECK(call("ServerToggleMaxLevel") == 1 && h.s->progress().level == cap && cap >= 20, "ServerToggleMaxLevel: the game's maximum level");
    CHECK(call("ServerToggleMaxLevel") == 0, "... and at the maximum already it is refused");
    // the three that are never answered
    const size_t answered = h.s->gm_tool_calls_answered();
    for (const char* name : {"ServerSetStat", "ServerSetForceLoot", "ServerSampleRewardsOfTargetCheat"}) {
        for (const ClientCase& c : client_cases()) {
            if (std::string(c.name) == name) {
                send_call(h, name, c.fill);
                send_call(h, name, c.fill);
            }
        }
    }
    CHECK(h.s->gm_tool_calls_answered() == answered && log.lines_with("is not answered") == 3, "ServerSetStat, ServerSetForceLoot and ServerSampleRewardsOfTargetCheat change nothing, and each is named once a session (sent twice)");
    CHECK(log.lines_with("ServerSetHealth answered") >= 1 && log.lines_with("ServerAddExperience refused") == 2, "every answered call logs one line with its result, and a refused one says so");
    CHECK(near_to(stat_of(*h.s, content::kGuidMaxHealth), 7777.0, 0.01) && own_health != 7777.0, "(the 22 calls were the only ones to change anything)");
}
AOC_REGISTER_TEST(test_gm_cheats_client_calls_on);

// ---- session only -------------------------------------------------------------------------------------------------------------------------------------------------

static void test_gm_cheats_last_only_the_session() {
    std::printf("nothing the tools set lasts: a relog, and a second login of the same character, start with none of it\n");
    svc::Character record = cyb_on_the_ground();
    double own_health = 0, own_mana = 0, own_stamina = 0;
    {
        Harness h(record, on_the_ground);
        h.s->teach_ability(kDodgeAbility);
        h.play();
        GmTravel travel = make_travel(h);
        own_health = stat_of(*h.s, content::kGuidMaxHealth);
        own_mana = stat_of(*h.s, content::kGuidMaxMana);
        own_stamina = stat_of(*h.s, content::kGuidMaxStamina);
        for (const auto& [command, fields] : std::vector<std::pair<const char*, std::map<std::string, std::string>>>{
                 {"set-max-health", {{"value", "50000"}}}, {"set-max-mana", {{"value", "40000"}}}, {"set-max-stamina", {{"value", "900"}}}, {"unkillable", {{"state", "on"}}},
                 {"invulnerable", {{"state", "on"}}}, {"infinite-stamina", {{"state", "on"}}}, {"set-consumption", {{"resource", "all"}, {"scalar", "0"}}}, {"set-cooldowns", {{"scalar", "0"}}},
                 {"set-level", {{"level", "10"}}}, {"speed", {{"multiplier", "2"}}}}) {
            std::map<std::string, std::string> f = fields;
            f["character"] = "cyb";
            CHECK(cheat(travel, command, f).status == GmStatus::Ok, (std::string("(") + command + " is set)").c_str());
        }
        CHECK(h.s->gm_rules().any() && near_to(stat_of(*h.s, content::kGuidMaxHealth), 50000.0, 0.01), "(the first session holds everything)");
    }
    Harness again(record, on_the_ground);   // a relog: a new session of the same character record
    again.s->teach_ability(kDodgeAbility);
    again.play();
    GmTravel travel = make_travel(again);
    CHECK(!again.s->gm_rules().any() && again.s->gm_rules() == GmRules{} && again.s->gm_speed() == 1.0, "the new session holds no switch and no scalar");
    CHECK(!again.s->bootstrap().gm_flags().unkillable && !again.s->bootstrap().gm_flags().invulnerable && !again.s->bootstrap().gm_flags().infinite_stamina, "its pawn's CombatInfo bools are down");
    CHECK(near_to(stat_of(*again.s, content::kGuidMaxHealth), own_health, 0.01) && near_to(stat_of(*again.s, content::kGuidMaxMana), own_mana, 0.01) &&
              near_to(pawn_value(again, content::kGuidMaxHealth), own_health, 0.01) && near_to(pawn_value(again, content::kGuidMaxStamina), own_stamina, 0.01),
          "its maxima are the engine's own (the stats and the client's pawn)");
    CHECK(near_to(stat_of(*again.s, content::kGuidHealth), own_health, 0.01) && near_to(stat_of(*again.s, content::kGuidMana), own_mana, 0.01),
          "it joins with Health and Mana full at the character's own maximum (the current values are not saved: a value above the maximum cannot come back)");
    const GmRunResult state = cheat(travel, "gm-state", {{"character", "cyb"}});
    CHECK(state.message.find("set by a game master") == std::string::npos && state.message.find("unkillable off, invulnerable off, infinite stamina off") != std::string::npos && state.message.find("cooldowns x1") != std::string::npos,
          "gm-state of the new session says nothing is set");
    // a second login of the same character: the new session starts with none of it, whatever the first still holds
    Harness first(record, on_the_ground);
    first.play();
    GmTravel first_travel = make_travel(first);
    cheat(first_travel, "unkillable", {{"character", "cyb"}, {"state", "on"}});
    Harness second(record, on_the_ground);
    second.play();
    CHECK(first.s->gm_rules().unkillable && !second.s->gm_rules().unkillable, "a second session of the same character does not take the first one's rules");
}
AOC_REGISTER_TEST(test_gm_cheats_last_only_the_session);
