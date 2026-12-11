// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/embersprings_first_home_tests.inc  (included by test_worldd_gm_travel.cpp, after tests/ground_placement_tests.inc)
//
//  A new character's first Emberspring, on the real content.db and the Riverlands as worldd builds them (the population's 24 Embersprings, the real walking map): the Aelan Divine Gate
//  is one of the 24 and stands within its own 120 m of the default spawn; a brand-new character (no saved position, nothing discovered, no home) discovers it on its first tick in the
//  world and is told in the chat; and wherever it dies after that, the death window offers the gate as the nearest Emberspring (the only place it knows) and no home.  Choosing the gate
//  brings the character back at the Emberspring, on the ground.  The character has no home until it attunes at an Emberspring and says yes (the game's rule).  The pawn a new character joins
//  with already holds place 1 (the game's default state, sent with the join), so the first discovery has nothing to add to what the client holds; a later discovery is sent as an update,
//  and the window then offers the nearer of the two places.
// ============================================================================
#include "respawn/embersprings.h"
#include "spawns/area.h"

#include <optional>

namespace {

/// The Aelan Divine Gate: its place (the attune point, number 1 of the master list) and the respawn definition the death window names for it.
constexpr int64_t kGatePlace = 6064631703410180096ll;
constexpr int64_t kGateRespawn = 6064632337032413186ll;

/// The real Riverlands the way worldd builds them, and one session on it (the harness of this file's tests; test_worldd_gm_travel's Harness is made on the fixture's small content.db).
struct GateRig {
    std::optional<content::ContentDb>  db;
    aoc::protocol::ServerGuidAllocator guids{kServerId, kRandomizer};
    std::unique_ptr<PlayerWorld>       world;
    RecordingSink                      sink;
    Connection conn{ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0};
    fake::Client client{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870};
    std::unique_ptr<PlayerSession> s;
    Clock::time_point              t = t0;
    std::vector<fake::Delivered>   got;
    std::string                    error;
    uint32_t                       pawn_ch = 0, pc_ch = 0;
    size_t                         ticks = 0;

    /// The real content.db, the Riverlands (load_area: the population's Embersprings), the five towns' platforms and the real walking map.
    bool open_world() {
        db = content::ContentDb::open(real_db_path(), error);
        if (!db) {
            std::printf("  [FAIL] the real content.db does not open: %s\n", error.c_str());
            return false;
        }
        world = std::make_unique<PlayerWorld>(&*db, "", bs::GameStateMode::Tier3, kServerId, guids);
        world->set_position_sink(&sink);
        world->set_city_nodes(g_nodes.get());
        if (!world->load_blueprints("dist/content/npc_motion.tsv", error) || !world->load_area(spawns::AreaConfig::riverlands(), error) ||
            !world->load_town_platforms("dist/content/town_platforms.bin", error)) {
            std::printf("  [FAIL] the Riverlands do not load: %s\n", error.c_str());
            return false;
        }
        auto nav = nav::AreaNav::load("dist/content/area_nav.bin", &error);
        if (!nav || !world->adopt_ground(std::move(nav), error)) {
            std::printf("  [FAIL] the real ground does not load: %s\n", error.c_str());
            return false;
        }
        return true;
    }

    /// A character joins (nothing is sent to it until the first step).
    bool join(svc::Character record) {
        s = PlayerSession::join(conn, *world, record, identity(), world_time_at(t), error);
        if (!s) {
            std::printf("  [FAIL] the session does not join: %s\n", error.c_str());
            return false;
        }
        pawn_ch = s->channel_of(bs::Role::Pawn);
        pc_ch = s->channel_of(bs::Role::PlayerController);
        return true;
    }

    void flush() {
        for (auto& pkt : conn.flush(t)) {
            const auto r = client.receive(pkt);
            for (const auto& d : r.delivered) got.push_back(d);
        }
    }
    void client_sends(std::vector<fake::Bunch> bunches) {
        const auto pkt = client.packet(std::move(bunches));
        const std::vector<InBunch> in = conn.receive(pkt, t);
        s->take_acks(conn);
        for (const InBunch& b : in) s->on_bunch(conn, b, t);
        s->end_of_datagram(conn);
    }
    void step(milliseconds d = milliseconds(20)) {
        t += d;
        ++ticks;
        world->tick_world(world_time_at(t));
        s->tick(conn, t);
        flush();
        s->take_acks(conn);
        client_sends({});
    }
    void run(milliseconds total) {
        for (milliseconds done{0}; done < total; done += milliseconds(20)) step();
    }
    /// Until the join's chains are all sent and the client has nothing more to be told.
    void settle() {
        for (int quiet = 0, i = 0; quiet < 5 && i < 600; ++i) {
            if (s->mail_pending() > 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            const size_t before = got.size();
            step();
            quiet = (got.size() == before && s->join_pending() == 0 && s->replies_pending() == 0 && s->mail_pending() == 0) ? quiet + 1 : 0;
        }
    }
    GmTravel travel() {
        return GmTravel(*world, [this] { return std::vector<PlayerHandle>{PlayerHandle{s.get(), &conn}}; }, [this] { return t; });
    }
};

/// One SendClientRespawnChoices as the client reads it.
struct GateChoices {
    std::vector<int64_t> closest;
    int64_t              home = 0;
    bool                 previous_invalid = false, home_on_cooldown = false;
};

/// Every SendClientRespawnChoices the client received on the pawn's channel from `from` on, in order.
std::vector<GateChoices> choices_since(const GateRig& r, size_t from) {
    std::vector<GateChoices> out;
    for (size_t i = from; i < r.got.size(); ++i) {
        const fake::Delivered& d = r.got[i];
        if (d.channel != r.pawn_ch || d.open || d.close) continue;
        for (const repl::RpcCall& c : calls_of(d, "PlayerPawn_C")) {
            if (!c.decoded || std::string(c.rpc->name) != "SendClientRespawnChoices") continue;
            GateChoices g;
            const repl::Value* list = repl::rpcf::value_of(*c.rpc, c.params, "RespawnChoices.ClosestLegalRespawns");
            if (const repl::ArrayValue* arr = list ? list->get_if<repl::ArrayValue>() : nullptr) {
                for (const repl::ElementState& e : arr->elements) {
                    const repl::Value* v = repl::rpcf::element_value(e, 1);
                    if (v && v->get_if<int64_t>()) g.closest.push_back(*v->get_if<int64_t>());
                }
            }
            const repl::Value* home = repl::rpcf::value_of(*c.rpc, c.params, "RespawnChoices.HomeRespawn");
            g.home = home && home->get_if<int64_t>() ? *home->get_if<int64_t>() : 0;
            const repl::Value* inv = repl::rpcf::value_of(*c.rpc, c.params, "RespawnChoices.bPreviousChoiceInvalid");
            g.previous_invalid = inv && inv->get_if<bool>() && *inv->get_if<bool>();
            const repl::Value* cool = repl::rpcf::value_of(*c.rpc, c.params, "RespawnChoices.bHomeAttuneOnCooldown");
            g.home_on_cooldown = cool && cool->get_if<bool>() && *cool->get_if<bool>();
            out.push_back(std::move(g));
        }
    }
    return out;
}

/// The chat lines (message, category) the client received on the PlayerController's channel from `from` on.
std::vector<std::pair<std::string, uint64_t>> chat_since(const GateRig& r, size_t from) {
    std::vector<std::pair<std::string, uint64_t>> out;
    for (size_t i = from; i < r.got.size(); ++i) {
        const fake::Delivered& d = r.got[i];
        if (d.channel != r.pc_ch || d.open || d.close) continue;
        for (const repl::RpcCall& c : calls_of(d, "AoCPlayerControllerBP_C")) {
            if (!c.decoded || std::string(c.rpc->name) != "ClientReceiveChatMessages") continue;
            const repl::Value* messages = repl::rpcf::value_of(*c.rpc, c.params, "Messages");
            const auto* list = messages ? messages->get_if<repl::ArrayValue>() : nullptr;
            if (!list) continue;
            for (const repl::ElementState& e : list->elements) {
                const repl::Value* m = repl::rpcf::element_value(e, 1);
                const repl::Value* cat = repl::rpcf::element_value(e, 3);
                const std::string* text = m ? m->get_if<std::string>() : nullptr;
                const uint64_t* category = cat ? cat->get_if<uint64_t>() : nullptr;
                if (text) out.emplace_back(*text, category ? *category : 0);
            }
        }
    }
    return out;
}

/// The places (blocks of numbers) a WorldAttunements value holds.
std::vector<std::vector<int>> blocks_in(const repl::Value* v) {
    std::vector<std::vector<int>> out;
    const repl::ArrayValue* outer = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!outer) return out;
    for (const repl::ElementState& block : outer->elements) {
        std::vector<int> numbers;
        const repl::Value* inner_value = repl::rpcf::element_value(block, 1);
        if (const repl::ArrayValue* inner = inner_value ? inner_value->get_if<repl::ArrayValue>() : nullptr) {
            for (const repl::ElementState& e : inner->elements) {
                const repl::Value* n = repl::rpcf::element_value(e, 1);
                if (n && n->get_if<uint64_t>()) numbers.push_back(static_cast<int>(*n->get_if<uint64_t>()));
                else if (n && n->get_if<int64_t>()) numbers.push_back(static_cast<int>(*n->get_if<int64_t>()));
            }
        }
        out.push_back(std::move(numbers));
    }
    return out;
}

/// The WorldAttunements the pawn's BaseCharacterInfo carries in the update chains the client received from `from` on (every update that has the field, in order).
std::vector<std::vector<std::vector<int>>> attunement_updates_since(const GateRig& r, size_t from) {
    std::vector<std::vector<std::vector<int>>> out;
    const uint64_t base = r.s->bootstrap().setup().guids.base_character_info.ObjectId;
    for (size_t i = from; i < r.got.size(); ++i) {
        const fake::Delivered& d = r.got[i];
        if (d.channel != r.pawn_ch || d.open || d.close) continue;
        const States st = states_of(d, r.s->bootstrap().pawn());
        const auto it = st.find(base);
        if (it == st.end() || !it->second.schema) continue;
        if (const repl::Value* v = it->second.state.get(*it->second.schema, "WorldAttunements.AttunedBlocks")) out.push_back(blocks_in(v));
    }
    return out;
}

/// The WorldAttunements the server's pawn holds now.
std::vector<std::vector<int>> attunements_on_pawn(const GateRig& r) {
    const repl::Subobject* base = r.s->bootstrap().pawn().find(r.s->bootstrap().setup().guids.base_character_info);
    if (!base || !base->obj.schema) return {};
    return blocks_in(base->obj.state.get(*base->obj.schema, "WorldAttunements.AttunedBlocks"));
}

double metres_between(double ax, double ay, double bx, double by) { return std::hypot(ax - bx, ay - by) / 100.0; }

/// The character dies where it stands: its Health goes to 0 and the session's tick takes the death.
void kill(GateRig& r) {
    r.s->set_current_value(content::kGuidHealth, 0.0f);
    r.run(milliseconds(400));
}

/// The client asks 6 s after the death where it may come back; the answer it was sent.
std::optional<GateChoices> ask_the_window(GateRig& r) {
    const size_t from = r.got.size();
    r.client_sends({r.client.actor(r.pawn_ch, gp_respawn_choices(), true)});
    r.run(milliseconds(300));
    const std::vector<GateChoices> answers = choices_since(r, from);
    if (answers.size() != 1) return std::nullopt;
    return answers.front();
}

}  // namespace

static void test_a_new_characters_first_emberspring_is_the_aelan_divine_gate() {
    std::printf("a new character's first Emberspring: the Aelan Divine Gate is discovered on the first tick and the death window offers it, wherever in the Riverlands the character dies\n");
    char line[420];
    GateRig r;
    CHECK(r.open_world(), "the real Riverlands load: the real content.db, the population's Embersprings, the towns' platforms and the walking map");
    if (!r.world) return;

    // ---- the 24 Embersprings of the Riverlands include the gate, and its actor stands within its own radius of the default spawn
    const respawn::ShrineBook* book = r.world->shrines();
    CHECK(book && book->all().size() == 24, "the area's book holds the Riverlands' 24 Embersprings");
    if (!book) return;
    const respawn::Shrine* gate = book->by_place(kGatePlace);
    CHECK(gate != nullptr, "the Aelan Divine Gate (the attune point of place 1) is one of them");
    if (!gate) return;
    size_t place_in_book = 0;
    for (size_t i = 0; i < book->all().size(); ++i) {
        if (&book->all()[i] == gate) place_in_book = i + 1;
    }
    const spawns::AreaConfig riverlands = spawns::AreaConfig::riverlands();
    const double flat = metres_between(gate->x, gate->y, bs::kDefaultSpawn.x, bs::kDefaultSpawn.y);
    const double solid = std::sqrt((gate->x - bs::kDefaultSpawn.x) * (gate->x - bs::kDefaultSpawn.x) + (gate->y - bs::kDefaultSpawn.y) * (gate->y - bs::kDefaultSpawn.y) +
                                   (gate->z - bs::kDefaultSpawn.z) * (gate->z - bs::kDefaultSpawn.z)) / 100.0;
    std::snprintf(line, sizeof line, "the gate is no. %zu of the book's 24 (nearest the default spawn first), \"%s\", place number %d, respawn %lld; its actor stands %.1f m from the default spawn (%.1f m in 3-D) and discovers within %.0f m",
                  place_in_book, gate->name.c_str(), gate->number, static_cast<long long>(gate->respawn), flat, solid, gate->radius / 100.0);
    CHECK(gate->name == "Aelan Divine Gate" && gate->number == 1 && gate->respawn == kGateRespawn && gate->radius == 12000.0, line);
    CHECK(solid * 100.0 <= gate->radius && riverlands.contains(gate->x, gate->y) && riverlands.contains(bs::kDefaultSpawn.x, bs::kDefaultSpawn.y),
          "the default spawn is inside the gate's discovery sphere (a character that joins there is within 120 m of it), and both are in the Riverlands");
    const world::WorldActor* actor = r.world->registry().find(gate->actor);
    CHECK(actor != nullptr && actor->shrine.place == kGatePlace && actor->shrine.number == 1, "the gate's actor stands in the world's registry, and names place 1");
    {   // the data the book was made from
        std::string error;
        const auto data = r.db->respawn_data(error);
        bool rows = false;
        if (data) {
            const auto place = data->places.find(kGatePlace);
            const auto def = data->respawns.find(kGateRespawn);
            rows = place != data->places.end() && def != data->respawns.end() && place->second.number == 1 && place->second.descriptor == "Aelan Divine Gate" && place->second.radius == 12000.0 &&
                   def->second.attune == kGatePlace && def->second.kind == respawn::kAttunedRespawnKind;
        }
        CHECK(rows, "(the rows: place 1 is the Aelan Divine Gate with a radius of 12,000 cm, and its respawn definition is an attuned one that names it)");
    }
    {   // wherever the gate is the only place a character knows, the window offers it: death on each of the 24 shrines' own ground
        respawn::Attunements only_the_gate;
        only_the_gate.discover(1);
        size_t offered = 0, with_home = 0;
        for (const respawn::Shrine& s : book->all()) {
            const respawn::Choices c = respawn::choices_for(*book, only_the_gate, s.x, s.y);
            offered += c.closest.size() == 1 && c.closest[0] == kGateRespawn;
            with_home += c.home != 0;
        }
        std::snprintf(line, sizeof line, "a character that knows only place 1, dead on any of the 24 Emberspring's own spots, is offered the gate's respawn (%zu of 24) and no home (%zu with one)", offered, with_home);
        CHECK(offered == 24 && with_home == 0, line);
    }

    // ---- a brand-new character joins: nothing discovered, no home, no saved position
    svc::Character fresh = cyb_record();
    CHECK(!fresh.has_position && fresh.attunements.empty() && fresh.home_attunement == 0, "(the character is brand new: no saved position, no discovered place, no home)");
    CHECK(r.join(fresh), "the new character joins the Riverlands");
    if (!r.s) return;
    CHECK(r.s->attunements().discovered.empty() && r.s->attunements().home == 0, "(it joins with nothing discovered and no home)");
    CHECK(near_to(r.s->movement().good().x, bs::kDefaultSpawn.x, 1.0) && near_to(r.s->movement().good().y, bs::kDefaultSpawn.y, 1.0), "(it joins at the default spawn)");
    g_pawn_ts = 0;
    r.settle();
    CHECK(r.s->discoveries() == 0 && r.s->attunements().discovered.empty(), "while the client is still loading nothing is discovered (the world is not around it yet)");
    const std::vector<std::vector<int>> only_one = {{1}};
    {   // the pawn a new character joins with is the game's default one, which already holds place 1: the client is sent it with the join, before the server has discovered anything
        const auto at_join = attunement_updates_since(r, 0);
        CHECK(!at_join.empty() && at_join.back() == only_one && attunements_on_pawn(r) == only_one,
              "the client's pawn carries place 1 from the join (the default state of a new character, sent before the server's own list has a place)");
    }

    // ---- its first tick in the world: the gate is discovered
    const size_t ready_from = r.got.size();
    const size_t ready_tick = r.ticks;
    r.client_sends({r.client.actor(r.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
    size_t discovered_after = 0;   // ticks after the client's ready call
    for (int i = 0; i < 400 && r.s->discoveries() == 0; ++i) {
        r.step();
        discovered_after = r.ticks - ready_tick;
    }
    const bool welcome_by_then = r.s->welcome_line_sent();
    r.settle();
    r.run(milliseconds(400));
    std::snprintf(line, sizeof line, "it discovers place 1 on its first tick in the world: %zu tick (of 20 ms) after the client's ready call, the tick that follows the phase-in (welcome line sent by then: %s); %zu discovery, places %zu",
                  discovered_after, welcome_by_then ? "yes" : "no", r.s->discoveries(), r.s->attunements().discovered.size());
    CHECK(r.s->discoveries() == 1 && r.s->attunements().discovered == std::vector<int>{1} && discovered_after >= 1 && discovered_after <= 3, line);
    CHECK(r.s->attunements().home == 0 && r.s->homes_set() == 0 && r.s->shrine_uses() == 0, "(the discovery sets no home: a home is the yes at an Emberspring, and nothing else)");
    {
        const auto chat = chat_since(r, ready_from);
        size_t gate_lines = 0, other_discovery_lines = 0;
        for (const auto& [text, category] : chat) {
            if (text == "You have discovered the Aelan Divine Gate Emberspring." && category == static_cast<uint64_t>(respawn::kChatCategory)) ++gate_lines;
            else if (text.rfind("You have discovered the ", 0) == 0) ++other_discovery_lines;
        }
        CHECK(gate_lines == 1 && other_discovery_lines == 0, "the chat reads \"You have discovered the Aelan Divine Gate Emberspring.\" once (the Emberspring chat category), and no other discovery");
    }
    {   // the client's list is place 1 before and after: the join already sent it, so the discovery changes nothing on the wire (the bootstrap says "nothing changed")
        const auto sent = attunement_updates_since(r, 0);
        CHECK(!sent.empty() && sent.back() == only_one && attunements_on_pawn(r) == only_one && r.s->attunements().discovered == std::vector<int>{1},
              "the client's WorldAttunements is place 1 after the first tick too, and the server's own list agrees with it");
    }

    // ---- death 1: where it stands, at the default spawn
    const double fell_x = r.s->movement().good().x, fell_y = r.s->movement().good().y;
    kill(r);
    CHECK(r.s->dead(), "(the character dies at the default spawn)");
    auto window = ask_the_window(r);
    CHECK(window.has_value(), "the death window is answered (one SendClientRespawnChoices)");
    if (!window) return;
    std::snprintf(line, sizeof line, "death at the default spawn: the window's closest is the gate's respawn record (%zu offered, %lld) and its home is %lld", window->closest.size(), window->closest.empty() ? 0ll : static_cast<long long>(window->closest[0]),
                  static_cast<long long>(window->home));
    CHECK(window->closest.size() == 1 && window->closest[0] == kGateRespawn && window->home == 0 && !window->previous_invalid && !window->home_on_cooldown, line);

    // ---- it chooses the gate: it comes back at the Emberspring, on the ground
    const auto came_back_at = [&](const respawn::Shrine& at_shrine, const char* when) {
        const GoodPosition at = r.s->movement().good();
        const double away = std::hypot(at.x - at_shrine.x, at.y - at_shrine.y);
        double ground = 0;
        const bool known = gp_ground_without_floors(*r.world, at.x, at.y, &ground);
        std::snprintf(line, sizeof line, "%s: it comes back %.1f m from the Emberspring (the respawn ring is %.0f to %.0f m), on the ground (%.0f cm over the surface; the capsule is %.0f)", when, away / 100.0, at_shrine.exclusion / 100.0,
                      std::min(at_shrine.box_x, at_shrine.box_y) / 100.0, known ? at.z - ground : -1.0, PlayerWorld::kCapsuleHalfHeightCm);
        CHECK(!r.s->dead() && known && away >= at_shrine.exclusion - 5.0 && away <= std::min(at_shrine.box_x, at_shrine.box_y) + 5.0 && near_to(at.z, ground + PlayerWorld::kCapsuleHalfHeightCm, 5.0), line);
    };
    r.client_sends({r.client.actor(r.pawn_ch, gp_respawn_choice(kGateRespawn), true)});
    r.run(milliseconds(500));
    CHECK(r.s->respawns() == 1, "the gate's respawn is accepted (the choices are not asked again, and the character is alive)");
    came_back_at(*gate, "the first death");
    CHECK(r.s->attunements().home == 0 && r.s->home_uses() == 0, "(it is still without a home: choosing the gate from the window is not attuning)");
    std::printf("    (it died %.1f m from the gate's Emberspring and came back at it)\n", metres_between(fell_x, fell_y, gate->x, gate->y));

    // ---- death 2: far away in the Riverlands, next to Joeva
    const world::CityNodeInfo* joeva = g_nodes->by_name("Joeva");
    CHECK(joeva != nullptr && riverlands.contains(joeva->x, joeva->y), "(Joeva's node is in the Riverlands)");
    if (!joeva) return;
    {
        const std::vector<const respawn::Shrine*> near_joeva = book->reaching(joeva->x, joeva->y, joeva->z + PlayerWorld::kPlaceLiftCm);
        CHECK(near_joeva.empty(), "(Joeva's recorded place is outside every Emberspring's discovery radius: the character discovers nothing there)");
    }
    GmTravel travel = r.travel();
    const GmTeleportResult moved = travel.teleport(to_place("joeva"), "the test");
    CHECK(moved.status == GmStatus::Ok && near_to(r.s->movement().good().x, joeva->x, 1.0) && near_to(r.s->movement().good().y, joeva->y, 1.0), "the character is next to Joeva");
    r.run(milliseconds(1000));
    CHECK(r.s->discoveries() == 1 && r.s->attunements().discovered == std::vector<int>{1}, "(it still knows only the gate: nothing is discovered at Joeva's node)");
    const double far_m = metres_between(r.s->movement().good().x, r.s->movement().good().y, gate->x, gate->y);
    kill(r);
    CHECK(r.s->dead(), "(the character dies next to Joeva)");
    window = ask_the_window(r);
    CHECK(window.has_value(), "the death window is answered (one SendClientRespawnChoices)");
    if (!window) return;
    std::snprintf(line, sizeof line, "death %.0f m from the gate, next to Joeva: the window's closest is the gate's respawn record (%zu offered, %lld) and its home is %lld", far_m, window->closest.size(),
                  window->closest.empty() ? 0ll : static_cast<long long>(window->closest[0]), static_cast<long long>(window->home));
    CHECK(window->closest.size() == 1 && window->closest[0] == kGateRespawn && window->home == 0 && !window->previous_invalid && !window->home_on_cooldown, line);
    r.client_sends({r.client.actor(r.pawn_ch, gp_respawn_choice(kGateRespawn), true)});
    r.run(milliseconds(500));
    CHECK(r.s->respawns() == 2, "the gate's respawn is accepted from there too");
    came_back_at(*gate, "the second death, from Joeva");
    CHECK(r.s->attunements().discovered == std::vector<int>{1} && r.s->attunements().home == 0 && r.s->discoveries() == 1 && r.s->homes_set() == 0 && r.s->home_uses() == 0,
          "(in the end it knows only the gate and still has no home: the first home is the character's own yes at an Emberspring)");

    // ---- a later discovery: the next Emberspring nearest the default spawn is discovered, its update is sent, and the window then offers the nearer of the two
    const respawn::Shrine* second = nullptr;
    for (const respawn::Shrine& sh : book->all()) {
        if (&sh != gate) {
            second = &sh;
            break;
        }
    }
    CHECK(second != nullptr && second->number > 1, "(the book has a second Emberspring)");
    if (!second) return;
    const size_t from_later = r.got.size();
    const GmTeleportResult to_second = travel.teleport(to_point(second->x + 500.0, second->y), "the test");
    r.run(milliseconds(1000));
    {
        const auto chat = chat_since(r, from_later);
        const std::string want = "You have discovered the " + second->name + " Emberspring.";
        size_t lines_for_it = 0;
        for (const auto& [text, category] : chat) lines_for_it += text == want && category == static_cast<uint64_t>(respawn::kChatCategory);
        std::snprintf(line, sizeof line, "a later discovery: %s (place %d) is discovered when the character stands 5 m from it, with its chat line (%zu discoveries, places %zu)", second->name.c_str(), second->number, r.s->discoveries(),
                      r.s->attunements().discovered.size());
        CHECK(to_second.status == GmStatus::Ok && r.s->discoveries() == 2 && r.s->attunements().discovered == std::vector<int>({1, second->number}) && lines_for_it == 1, line);
    }
    {
        const auto updates = attunement_updates_since(r, from_later);
        bool names_it = false;
        for (const auto& block : updates.empty() ? std::vector<std::vector<int>>() : updates.back()) names_it = names_it || std::find(block.begin(), block.end(), second->number) != block.end();
        CHECK(!updates.empty() && names_it, "... and its update reaches the client's WorldAttunements (a later discovery is sent as an update, which the first one did not need)");
    }
    kill(r);
    CHECK(r.s->dead(), "(the character dies at the second Emberspring)");
    window = ask_the_window(r);
    CHECK(window.has_value() && window->closest.size() == 1 && window->closest[0] == second->respawn && window->home == 0,
          "with two places discovered, the window offers the nearer one to the body (the second Emberspring's respawn record) and no home");
    r.client_sends({r.client.actor(r.pawn_ch, gp_respawn_choice(second->respawn), true)});
    r.run(milliseconds(500));
    CHECK(r.s->respawns() == 3, "the second Emberspring's respawn is accepted");
    came_back_at(*second, "the third death, at the second Emberspring");
}
AOC_REGISTER_TEST(test_a_new_characters_first_emberspring_is_the_aelan_divine_gate);
