// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/session_group_loot_corpse_tests.inc
//
//  Registered tests of test_worldd_session: who may open a mob's corpse and take from it (social, group chat and group loot).  Whole sessions on the real content.db, a world with
//  ground and creatures, and reward tables of the tests' own, so that each corpse holds the stacks the test names: copper and oak (Common, Round Robin's) and a Glint certificate.
//
//    who shares      the members of a group within 300 m of the corpse (x and y) whether or not they hit the creature, 299 m and 301 m, a dead member, a player in no group
//    the turn        the first corpse of a new group is the leader's, the second the next member's; a member who presses F on a corpse that holds nothing of his gets one line and no
//                    window (the game's window lists only the stacks a player may take and closes itself when there are none); after 60 s it is free and F opens it; both windows
//                    lose a stack that one of them takes and the last take closes them both
//    the window      a window is open only while something in it is the player's: a mixed corpse (the master looter's stacks and the Glint of the turn) closes the turn holder's
//                    window when he has taken his Glint; Free for All keeps a window open while a stack is left and closes both with the last one, and closes the window of a
//                    member who has nothing left that is his; a member who was 168 m away at the death opens the corpse he walks up to (the actor's open carries the loot
//                    component, the container and the interaction offered to him) and takes from it
//    the rules       a master looter's stacks are his alone, after 60 s too while he is in the world; Free for All and Need or Greed (no rolls yet) leave a stack free, Glint
//                    stays with the turn
//    whose kill      the side with the most damage gets the corpse: two players alone, a player against a party, two members whose sum beats a stronger stranger, the killing blow
//                    of the loser, a tie; the loser has no prompt, no window and no take, and keeps his experience; a player who left takes his damage with him
//    as before       a player alone and a game master's kill: every right and every stack as it was
// ============================================================================
#include "npc/area_npcs.h"
#include "protocol/repl/block_reader.h"
#include "spawns/captured_spawns.h"
#include "world/interaction_state.h"

#ifndef NPC_MOTION_PATH
#define NPC_MOTION_PATH "dist/content/npc_motion.tsv"
#endif

namespace {

constexpr int64_t kGlCopper = 109162169652920ll;      // Resource_Raw_Metal_Copper
constexpr int64_t kGlOak = 109162169652924ll;         // Resource_Raw_Wood_Oak
constexpr int64_t kGlIron = 109162169652928ll;        // Resource_Raw_Metal_Iron
constexpr int64_t kGlGlintT1 = 6064628753953390592ll; // Certificate_T1_Glint

/// A window the client was shown (ClientReceiveLootStoragePayload), of the chains from `from` on.
std::vector<repl::LootPayload> gl_windows_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<repl::LootPayload> out;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientReceiveLootStoragePayload");
        if (!call) continue;
        if (auto w = repl::parse_loot_payload(*call)) out.push_back(std::move(*w));
    }
    return out;
}

/// The slots the client was told left the loot container since chain `from`: each is a type-3 removal that names a slot of the container.
std::vector<int32_t> gl_removed_slots_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    std::vector<int32_t> out;
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientReceiveStorageEvent");
        if (!call) continue;
        const auto ev = repl::parse_storage_event(*call);
        if (!ev || ev->type != static_cast<uint8_t>(repl::StorageEventType::Remove) || ev->targets.size() != 1 || ev->targets[0].slots.empty()) continue;
        out.push_back(ev->targets[0].slots[0].slot);
    }
    return out;
}

/// The index of the first chain from `from` on that is a removal from the loot container, SIZE_MAX when there is none.
size_t gl_removal_index_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    for (size_t i = from; i < got.size(); ++i) {
        const auto call = party_single_rpc(got[i], pc_cls, "ClientReceiveStorageEvent");
        if (!call) continue;
        const auto ev = repl::parse_storage_event(*call);
        if (ev && ev->type == static_cast<uint8_t>(repl::StorageEventType::Remove)) return i;
    }
    return SIZE_MAX;
}

/// How many times the client was told to drop the window of a loot actor since chain `from`.
size_t gl_listeners_removed_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, size_t from) {
    size_t n = 0;
    for (size_t i = from; i < got.size(); ++i) n += party_single_rpc(got[i], pc_cls, "ClientRemoveListenerFromStorage") ? 1 : 0;
    return n;
}

/// The index of the first chain from `from` on that carries the client call `name`, SIZE_MAX when there is none.
size_t gl_first_call_in(const std::vector<fake::Delivered>& got, const schema::ClassSchema& pc_cls, const char* name, size_t from) {
    for (size_t i = from; i < got.size(); ++i) {
        if (party_single_rpc(got[i], pc_cls, name)) return i;
    }
    return SIZE_MAX;
}

/// The state of one subobject class as a connection that opens the actor now receives it: the block decoded from the bits of the open.  `shown` is the actor as the view draws it for
/// that connection (the registry's actor with the connection's player in the interaction maps).
bool gl_open_state_of(const repl::Actor& shown, const char* cls, repl::ObjectState& out) {
    repl::ActorShadow shadow;
    std::vector<repl::ContentBlock> blocks;
    if (!repl::collect_open_blocks(shown, shadow, blocks)) return false;
    for (const repl::ContentBlock& b : blocks) {
        if (!b.sub || !b.sub->obj.schema || std::string(b.sub->obj.schema->name) != cls) continue;
        std::string why;
        auto state = repl::load_object_state(*b.sub->obj.schema, b.payload.data(), b.payload.bit_pos(), b.has_rep_layout, &why);
        if (!state) return false;
        out = std::move(*state);
        return true;
    }
    return false;
}

/// The first input of a decoded interactable: its state (EInteractionPointPermissionStates, 2: available; -1 when absent) and the first word of each CharacterGuid in StateGuids.
struct GlFirstInput {
    int64_t              state = -1;
    std::vector<int64_t> players;
};
GlFirstInput gl_first_input_of(const repl::ObjectState& o) {
    GlFirstInput out;
    const repl::Value* v = o.schema ? o.state.get(*o.schema, "CurrentInputStates") : nullptr;
    const auto* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!arr || arr->elements.empty()) return out;
    const auto st = arr->elements[0].values.find(1);   // CurrentInputStates.CurrentState.State
    if (st != arr->elements[0].values.end()) {
        if (const uint64_t* u = st->second.get_if<uint64_t>()) out.state = static_cast<int64_t>(*u);
        else if (const int64_t* i = st->second.get_if<int64_t>()) out.state = *i;
    }
    const auto it = arr->elements[0].values.find(2);   // CurrentInputStates.CurrentState.StateGuids
    const auto* list = it != arr->elements[0].values.end() ? it->second.get_if<repl::ArrayValue>() : nullptr;
    if (!list) return out;
    for (const repl::ElementState& g : list->elements) {
        const auto w = g.values.find(1);
        const int64_t* word = w != g.values.end() ? w->second.get_if<int64_t>() : nullptr;
        out.players.push_back(word ? *word : -1);
    }
    return out;
}

/// A client bunch of an RPC with object parameters (the loot request's container, the interaction's component): the codec's inline objects, as the game client writes them.
BunchWriter gl_bunch(const schema::ClassSchema& cls, const char* name, const repl::RpcParams& params) {
    BunchWriter out;
    const schema::RpcSchema* rpc = cls.rpc(name);
    if (!rpc) return out;
    repl::CodecOptions options;
    options.inline_objects = true;
    BunchWriter field;
    bool failed = false;
    if ((repl::write_rpc_field(cls, *rpc, params, field, options, &failed) == 0 && !params.values.empty()) || failed) {
        std::printf("  [FAIL] %s does not write\n", name);
        return out;
    }
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

/// Made reward tables: each gives its items, one of each, always.
struct GlTables {
    std::map<int64_t, content::LootTable> tables;
    int64_t next = 7300000000ll;
    int64_t table_of(const std::vector<int64_t>& items) {
        content::LootTable t;
        t.guid = ++next;
        content::LootContainer c;
        c.grant = "Always";
        c.algo = "All";
        for (const int64_t item : items) {
            content::LootReward r;
            r.items.push_back({item, 0, 0});
            c.rewards.push_back(std::move(r));
        }
        t.containers.push_back(std::move(c));
        const int64_t guid = t.guid;
        tables[guid] = std::move(t);
        return guid;
    }
};

/// A world on the real content.db with ground, creatures and aftermath, and up to ten players.
struct GlRig {
    PartyWorld                          w;
    std::optional<spawns::CapturedData> captured;
    std::string                         wolf_path;
    std::vector<uint64_t>               wolves;   // the creatures made at the start, each used for one kill
    size_t                              used = 0;
    uint64_t                            next_id = 9000000;
    double                              clock = 100.0;
    GlTables                            tables;
    int64_t                             copper_oak_glint = 0, copper_only = 0, copper_oak_iron = 0;

    explicit GlRig(const std::string& db) : w(db) {}

    bool prepare(size_t wolf_count) {
        std::string err;
        if (!w.fx.world->load_blueprints(NPC_MOTION_PATH, err)) return std::printf("  [FAIL] the Blueprint table: %s\n", err.c_str()), false;
        auto nav = nav::AreaNav::from_file(navfix::build_file(), &err);
        if (!nav || !w.fx.world->adopt_ground(std::move(nav), err)) return std::printf("  [FAIL] the ground: %s\n", err.c_str()), false;
        captured = spawns::CapturedData::load(err);
        if (!captured) return std::printf("  [FAIL] the captured data: %s\n", err.c_str()), false;
        for (const auto& [p, row] : w.fx.world->blueprints().rows()) {
            if (p.find("/Beast/Canine/Wolf.Default__Wolf_C") != std::string::npos) wolf_path = p;
        }
        if (wolf_path.empty() || !w.fx.world->combat() || !w.fx.world->aftermath()) return std::printf("  [FAIL] the world has no Wolf, fights or loot\n"), false;
        copper_oak_glint = tables.table_of({kGlCopper, kGlOak, kGlGlintT1});
        copper_only = tables.table_of({kGlCopper});
        copper_oak_iron = tables.table_of({kGlCopper, kGlOak, kGlIron});   // (three stacks that go by the rules alone: no Glint, which goes by turn)
        const abilities::Catalog* catalog = w.fx.world->ability_catalog();
        if (!catalog) return std::printf("  [FAIL] no ability tables\n"), false;
        w.fx.world->set_rewards_for_test(combat::RewardBook(*catalog, tables.tables, 0));   // (only these tables roll: the Wolf's own are not in the book)
        for (size_t i = 0; i < wolf_count; ++i) {
            const uint64_t id = spawn(kChatX + 150.0 + 20.0 * static_cast<double>(i), kChatY - 150.0, kChatZ);
            if (!id) return std::printf("  [FAIL] a Wolf is not made\n"), false;
            wolves.push_back(id);
        }
        w.fx.world->tick_world(clock);
        return true;
    }

    uint64_t spawn(double x, double y, double z) {
        const spawns::OpenTemplate* t = captured->template_for(wolf_path);
        if (!t) {
            for (const spawns::OpenTemplate& o : captured->opens()) {
                if (o.category == "npc" && o.archetype_path.find("/Wolf.Default__Wolf_C") != std::string::npos) t = &o;
            }
        }
        if (!t) return 0;
        const spawns::Minter mint = [this]() {
            emit::FIntrepidNetworkGUID g;
            g.ObjectId = next_id;
            g.ServerId = 60;
            g.Randomizer = 0x6ee87ee4u;
            next_id += 2;
            return g;
        };
        spawns::InstanceParams p;
        p.x = x;
        p.y = y;
        p.z = z;
        p.level = 10;
        p.server_id = 60;
        p.seed = next_id;
        std::string err;
        auto actor = spawns::instantiate(*t, mint, p, err);
        if (!actor) return 0;
        actor->npc.archetype = wolf_path;
        actor->npc.level = 10;
        actor->npc.home_x = x;
        actor->npc.home_y = y;
        actor->npc.home_z = z;
        actor->npc.aggro_radius_cm = 1.0;
        const uint64_t id = actor->id;
        if (!w.fx.world->registry().add(std::move(*actor))) return 0;
        npc::NpcMotionSetup setup;
        setup.ambient = npc::Ambient::Stationary;
        setup.foot_offset = 88.0;
        w.fx.world->npcs()->add(id, setup);
        return id;
    }

    /// The next unused creature, made to drop the stacks of `table`.
    uint64_t next_wolf(int64_t table) {
        if (used >= wolves.size()) return 0;
        const uint64_t id = wolves[used++];
        w.fx.world->registry().modify(id, world::Change::State, [&](world::WorldActor& a) { a.npc.loot_tables = {table}; });
        return id;
    }

    uint64_t pawn(size_t i) { return w[i].s->bootstrap().setup().guids.pawn.ObjectId; }

    /// A hit of player `by` that takes `damage` Health.
    void hit(uint64_t npc, size_t by, double damage) {
        combat::Resolved r;
        r.mods.push_back({1, content::kGuidHealth, -damage});
        r.threat = 1.0;
        w.fx.world->combat()->apply_hit_to_npc(npc, pawn(by), r, clock);
    }
    /// The killing blow of player `by`: what the creature has left is the damage it does, however much the blow is "worth".
    void kill(uint64_t npc, size_t by) { hit(npc, by, 1.0e9); }
    /// A fight that shares the creature's Health out: each pair is (player, share of its Health at the start), in the order of the hits; the last hit takes whatever is left, and is the
    /// killing blow.
    void fight(uint64_t npc, const std::vector<std::pair<size_t, double>>& shares) {
        // (a creature has no Health to read before the first hit has made it a combatant: the first player's first blow is a small one, and the shares are of what the creature had before it)
        hit(npc, shares[0].first, kSmallBlow);
        const double health = w.fx.world->combat()->health_of(npc) + kSmallBlow;
        std::ostringstream log;
        const auto previous = spdlog::default_logger();
        auto logger = std::make_shared<spdlog::logger>("gl_fight", std::make_shared<spdlog::sinks::ostream_sink_mt>(log));
        logger->set_level(spdlog::level::info);
        spdlog::set_default_logger(logger);
        for (size_t i = 0; i < shares.size(); ++i) {
            const double amount = i + 1 == shares.size() ? w.fx.world->combat()->health_of(npc) : shares[i].second * health - (i == 0 ? kSmallBlow : 0.0);
            hit(npc, shares[i].first, amount);
        }
        logger->flush();
        spdlog::set_default_logger(previous);
        last_death_line.clear();
        std::istringstream lines(log.str());
        for (std::string line; std::getline(lines, line);) {
            if (line.find(" died:") != std::string::npos) last_death_line = line.substr(0, 700);
        }
    }
    std::string last_death_line;   // the log's line of the last fight's death: who fought and the sides
    static constexpr double kSmallBlow = 0.5;
    const combat::Corpse* corpse(uint64_t npc) { return w.fx.world->aftermath()->corpse_of(npc); }
    /// `seconds` on: the world's clock and the sessions' ticks.
    void advance(double seconds) {
        clock += seconds;
        w.fx.world->tick_world(clock);
        w.t += std::chrono::milliseconds(static_cast<int64_t>(seconds * 1000.0));
        w.settle();
    }
    /// Player `who` clicks the corpse's interaction.
    void open(size_t who, uint64_t npc) {
        const combat::Corpse* c = corpse(npc);
        if (!c || !c->parts) return;
        repl::InteractRequest q;
        q.interactable.ObjectId = c->parts->interactable;
        q.interactable.ServerId = 60;
        q.interactable.Randomizer = 0x6ee87ee4u;
        q.counter = 1;
        const schema::ClassSchema& pawn_cls = class_named("PlayerPawn_C");
        const schema::RpcSchema* rpc = pawn_cls.rpc("ServerInteractWithInteractableComponent");
        const auto params = rpc ? repl::interact_params(*rpc, q) : std::nullopt;
        if (!params) return;
        w.client_sends(w[who], {w[who].client.actor(w[who].s->channel_of(bs::Role::Pawn), gl_bunch(pawn_cls, "ServerInteractWithInteractableComponent", *params), true)});
        w.settle();
    }
    /// Player `who` asks for the stacks in `slots` of the window of corpse `npc` he was last shown, as the client does (the stack's own record and GUID); `window_of`: the request is
    /// made from the window another player was shown (a forged request).
    bool take(size_t who, uint64_t npc, const std::vector<size_t>& slots, size_t window_of = SIZE_MAX) {
        const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
        const auto windows = gl_windows_in(w[window_of == SIZE_MAX ? who : window_of].got, pc_cls, 0);
        const combat::Corpse* c = corpse(npc);
        if (windows.empty() || !c || !c->parts) return false;
        const repl::LootPayload& win = windows.back();
        repl::ArrayValue events;
        for (const size_t slot : slots) {
            if (slot >= win.data.storage.size()) return false;
            repl::ItemStorageEvent e;
            e.type = static_cast<uint8_t>(repl::StorageEventType::Fill);
            e.move_source.object = c->parts->container_guid;
            e.item = win.data.storage[slot].item;
            e.move_source.slots.push_back({static_cast<int32_t>(slot), static_cast<int32_t>(e.item.quantity), e.item.guid});
            repl::StorageEventContainer bag;
            bag.object = w[who].s->bootstrap().setup().guids.backpack;
            e.targets.push_back(bag);
            repl::ElementState es;
            es.values[1] = repl::Value(e);
            events.elements.push_back(std::move(es));
        }
        const schema::RpcSchema* rpc = class_named("AoCPlayerControllerBP_C").rpc("ServerRequestLootStorageEvents");
        repl::RpcParams params;
        if (!rpc || !repl::set_rpc_param(*rpc, params, "ItemEvents", repl::Value(std::move(events)))) return false;
        w.client_sends(w[who], {w[who].client.actor(w[who].s->channel_of(bs::Role::PlayerController), gl_bunch(class_named("AoCPlayerControllerBP_C"), "ServerRequestLootStorageEvents", params), true)});
        w.settle();
        return true;
    }
};

/// The real content.db the corpse tests run on.
std::string gl_db() { return party_real_db(); }

/// `n` players (p1..pN) who enter the world at the spawn, each wearing the Sanctus resource bag in Equipment slot 23 (a resource has no home without one): a Glint certificate, copper
/// and oak go into it.
/// The character record of player `i` (p1 is 0): his name and GUID, and the Sanctus resource bag in Equipment slot 23 unless `with_bag` is false (a resource has no home without one).
svc::Character gl_record(size_t i, bool with_bag = true) {
    const std::string name = "p" + std::to_string(i + 1);
    const std::array<uint32_t, 4> words{0x51a00000u + static_cast<uint32_t>(i), 0x1000u + static_cast<uint32_t>(i), 0x2000u + static_cast<uint32_t>(i), 0x3000u + static_cast<uint32_t>(i)};
    svc::Character record = party_record(name.c_str(), words);
    if (!with_bag) return record;
    svc::InventoryItem bag;
    bag.container = svc::ItemContainer::Equipment;
    bag.slot = 23;
    bag.item_record_id = 6064629382556287782ll;   // Bag_Resource_Sanctus
    char guid[40];
    std::snprintf(guid, sizeof guid, "%08x%08x%08x%08x", 0x7000u + static_cast<uint32_t>(i), 0x11u, 0x22u, 0x33u);
    bag.instance_guid = guid;
    bag.quantity = 1;
    bag.quality = 1;
    bag.created_at_ms = 1700000000000ll;
    record.items.push_back(bag);
    return record;
}

/// `bagless`: the one player (0 for p1) who wears no resource bag.
bool gl_enter(GlRig& rig, size_t n, size_t bagless = SIZE_MAX) {
    for (size_t i = 0; i < n; ++i) {
        if (!rig.w.enter(i, gl_record(i, i != bagless), identity())) return false;
    }
    return true;
}

/// The held count of an item in a player's bag.
int64_t gl_held(const PlayerSession& s, int64_t record) {
    int64_t n = 0;
    for (const svc::InventoryItem& it : s.inventory().items()) n += it.item_record_id == record ? it.quantity : 0;
    return n;
}

/// A vote that passes on all the others' yes: p1 proposes `r` (a party's) and everybody answers yes.
bool gl_vote_in(GlRig& rig, size_t n, const Rules& r) {
    if (!gloot_propose(rig.w, 0, r)) return false;
    rig.w.settle();
    for (size_t i = 1; i < n; ++i) gloot_answer(rig.w, i, true, r);
    rig.w.settle();
    gl_run(rig.w, 100);
    return !rig.w[0].s->loot_vote_running();
}

std::string gl_perm(const repl::LootPayload& win, size_t slot, const std::array<uint32_t, 4>& a, const std::array<uint32_t, 4>& b) {
    if (slot >= win.data.storage.size()) return "no slot";
    const repl::StorageSlot& s = win.data.storage[slot];
    if (!s.check_loot_permission) return "check off";
    if (s.loot_permission.size() != 1) return std::to_string(s.loot_permission.size()) + " permissions";
    const repl::GuidValue g = s.loot_permission[0];
    const std::array<uint32_t, 4> words{g.a, g.b, g.c, g.d};
    return words == a ? "first" : words == b ? "second" : "other";
}

}  // namespace

// -------------------------------------------------------------------------------------------------------------------------------
//  who shares a corpse
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_who_shares_a_corpse() {
    std::printf("who may open a corpse: the members of the group within 300 m whether or not they hit the creature (299 m and 301 m), a dead member, never a player in no group\n");
    const std::string db = gl_db();
    CHECK(fs::exists(db), ("the real content.db is there: " + db).c_str());
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(6), "a world with ground, the aftermath and six Wolves");
    if (rig.wolves.size() != 6) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 4) && gl_group(rig.w, 3, false, pc_cls), "p1 leads a party of p1, p2 and p3; p4 stands with them in no party");
    if (!rig.w[3].s) return;
    CHECK(rig.w.fx.world->combat()->find_player(rig.pawn(0)) != nullptr && rig.w.fx.world->combat()->find_player(rig.pawn(2)) != nullptr, "(the sessions are players of the fights)");
    const auto at_distance = [&](uint64_t wolf, size_t who, double metres) {
        const world::WorldActor* a = rig.w.fx.world->registry().find(wolf);
        return a && rig.w[who].s->gm_teleport(rig.w[who].conn, a->x + metres * 100.0, a->y, kChatZ, rig.w.t, "the loot test").status == PlayerSession::GmMoveResult::Status::Moved;
    };
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    CHECK(at_distance(a, 2, 299.0), "p3 stands 299 m from the first Wolf");
    rig.w.settle();
    rig.hit(a, 0, 10.0);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->parts && ca->loot.size() == 3, "the Wolf died by p1's hand and left copper, oak and Glint");
    if (!ca || ca->loot.size() != 3) return;
    CHECK(ca->rights == std::set<uint64_t>({rig.pawn(0), rig.pawn(1), rig.pawn(2)}), "p1 who hit it, p2 who never did and p3 at 299 m may open it: p4 in no party may not");
    const uint64_t b = rig.next_wolf(rig.copper_oak_glint);
    CHECK(at_distance(b, 2, 301.0), "p3 stands 301 m from the second Wolf");
    rig.w.settle();
    rig.kill(b, 0);
    const combat::Corpse* cb = rig.corpse(b);
    CHECK(cb && cb->rights == std::set<uint64_t>({rig.pawn(0), rig.pawn(1)}), "301 m is too far: p3 has no right to the second corpse");
    // a dead member still counts; the third corpse is where he fell
    const uint64_t c = rig.next_wolf(rig.copper_oak_glint);
    CHECK(rig.w[1].s->gm_kill(rig.w[1].conn, rig.w.t, "the loot test").ok && rig.w[1].s->dead(), "p2 dies beside the third Wolf");
    rig.w.settle();
    rig.kill(c, 0);
    const combat::Corpse* cc = rig.corpse(c);
    CHECK(cc && cc->rights.count(rig.pawn(1)) == 1 && cc->rights.count(rig.pawn(0)) == 1 && cc->rights.count(rig.pawn(3)) == 0, "a dead member counts: p2 shares the third corpse");
    // the turn: the first corpse of a new group is its leader's, the second the next member's, and the third the one after (p3 was too far for the second, p2 was dead for the third)
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1), g2 = rig.w.guid_of(2);
    bool first_is_leaders = true, second_is_p2s = true;
    for (const combat::LootStack& s : ca->loot) first_is_leaders = first_is_leaders && s.claim.holder == g0 && s.claim.free_at == ca->died_at + 60.0 && !s.claim.kept;
    for (const combat::LootStack& s : cb->loot) second_is_p2s = second_is_p2s && s.claim.holder == g1;
    CHECK(first_is_leaders, "the first corpse's three stacks are p1's, the leader's, free for the others after 60 s");
    CHECK(second_is_p2s, "the second corpse's are p2's: the next member in turn");
    bool third_is_p1s = true;
    for (const combat::LootStack& s : cc->loot) third_is_p1s = third_is_p1s && s.claim.holder == g0;
    CHECK(third_is_p1s, "the third: p3 was out of range for the second, so the turn went on from p2 to p3, who does not share the third corpse either, and wrapped round to p1");
    (void)g2;
    // the member in no party is refused at the window
    rig.w.settle();
    const size_t opens = rig.w[3].s->loot_opens(), refused = rig.w[3].s->loot_refused();
    rig.open(3, a);
    CHECK(rig.w[3].s->loot_opens() == opens && rig.w[3].s->loot_refused() == refused + 1 && rig.w[3].s->loot_actor() == 0, "p4 clicks the first corpse: no window, one refusal");
}

AOC_REGISTER_TEST(test_group_loot_who_shares_a_corpse);

// -------------------------------------------------------------------------------------------------------------------------------
//  the window and the take
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_turn_window_and_take() {
    std::printf("the turn at the window: F on a corpse with nothing his gives one line and no window, a request made without a window changes nothing, after 60 s it is free; both windows lose a stack, the last take closes both\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(4), "a world with ground and four Wolves");
    if (rig.wolves.size() != 4) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls), "p1 leads a party of three");
    if (!rig.w[2].s) return;
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1);
    const uint64_t first = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(first, 0);
    // (the corpse is looked up again at every check: the world's tick closes an emptied corpse, and a regression must fail a check and not read a corpse that is gone)
    const auto c1p = [&]() -> const combat::Corpse* { return rig.corpse(first); };
    const auto left = [&]() { const combat::Corpse* k = c1p(); return k ? k->remaining() : SIZE_MAX; };
    const auto taken0 = [&]() { const combat::Corpse* k = c1p(); return k && !k->loot.empty() && k->loot[0].taken; };
    const auto qty0 = [&]() -> int64_t { const combat::Corpse* k = c1p(); return k && !k->loot.empty() ? k->loot[0].quantity : 0; };
    CHECK(c1p() && c1p()->loot.size() == 3, "the first Wolf dies by p1's hand: copper, oak and Glint, all p1's");
    if (!c1p() || c1p()->loot.size() != 3) return;
    rig.w.settle();
    // p2, who never hit it, presses F on it: every stack is p1's, so the game's window would list none and closes itself: nothing is sent, the server holds no window of his, he reads one line
    const std::string belongs = "124 Server: That loot belongs to another member of your group.";
    const size_t opens2 = rig.w[1].s->loot_opens(), refused2 = rig.w[1].s->loot_refused();
    const GcMarks gc_open(rig.w);
    rig.open(1, first);
    CHECK(gl_windows_in(rig.w[1].got, pc_cls, 0).empty() && rig.w[1].s->loot_opens() == opens2 && rig.w[1].s->loot_actor() == 0 && rig.w[1].s->loot_refused() == refused2 + 1,
          "p2 presses F: no payload is sent, no window of his is open on the server, and the press is refused");
    std::string why;
    CHECK(gc_all_hear(rig.w, {1}, {0, 2}, gc_open, belongs, &why), ("he reads one system line, the others nothing: " + why).c_str());
    CHECK(rig.w[0].s->loot_watchers_of(first) == 0, "nobody has the corpse open");
    // p1's own window: every slot has the check on and his CharacterGuid
    rig.open(0, first);
    const auto own = gl_windows_in(rig.w[0].got, pc_cls, 0);
    CHECK(own.size() == 1 && own[0].data.storage.size() == 3 && gl_perm(own[0], 0, g0, g1) == "first" && gl_perm(own[0], 1, g0, g1) == "first" && gl_perm(own[0], 2, g0, g1) == "first",
          "p1 opens it: every slot has the check on and his CharacterGuid alone");
    CHECK(!own.empty() && own[0].allocation.default_method == 1 && own[0].allocation.by_rarity[0] == 0 && own[0].allocation.by_rarity[6] == 0, "the payload's own rules stay at the defaults, so that no click asks for a roll");
    CHECK(rig.w[0].s->loot_watchers_of(first) == 1, "one window is open on the corpse");
    // a request made from p1's window and sent by p2, who has no window: refused, nothing changes, no line (nothing of his was asked for)
    const size_t marks_p2 = rig.w[1].got.size(), refused3 = rig.w[1].s->loot_refused();
    const int64_t copper_before = gl_held(*rig.w[1].s, kGlCopper);
    const GcMarks gc_forged(rig.w);
    CHECK(rig.take(1, first, {0}, /*window_of=*/0), "p2 sends the request all the same");
    CHECK(left() == 3 && !taken0() && gl_held(*rig.w[1].s, kGlCopper) == copper_before && rig.w[1].s->loot_taken() == 0 && rig.w[1].s->loot_refused() == refused3 + 1,
          "the corpse and the bag are as they were and the request was refused");
    CHECK(gl_removed_slots_in(rig.w[0].got, pc_cls, 0).empty() && gl_removed_slots_in(rig.w[1].got, pc_cls, marks_p2).empty() && gc_since(rig.w, 1, gc_forged).empty(), "no window lost a stack, and p2 was told nothing");
    // 59 s on: still p1's, and F still gives the line; 61 s: free, and F opens it with every stack his
    rig.advance(59.0);
    const GcMarks gc_59(rig.w);
    rig.open(1, first);
    CHECK(gl_windows_in(rig.w[1].got, pc_cls, 0).empty() && gc_all_hear(rig.w, {1}, {0, 2}, gc_59, belongs, &why), ("59 s after the death it is still p1's: F gives the line again: " + why).c_str());
    rig.advance(2.0);
    rig.open(1, first);
    const auto windows = gl_windows_in(rig.w[1].got, pc_cls, 0);
    CHECK(windows.size() == 1 && rig.w[1].s->loot_actor() == first && windows[0].data.storage.size() == 3 && gl_perm(windows[0], 0, g0, g1) == "second" && gl_perm(windows[0], 1, g0, g1) == "second" &&
              gl_perm(windows[0], 2, g0, g1) == "second",
          "61 s after the death F opens it for p2: every slot has the check on and p2's own GUID");
    CHECK(rig.w[0].s->loot_watchers_of(first) == 2, "two windows are open on the corpse");
    const size_t p1_marks = rig.w[0].got.size();
    CHECK(rig.take(1, first, {0}), "p2 asks for slot 0");
    CHECK(left() == 2 && taken0() && gl_held(*rig.w[1].s, kGlCopper) == copper_before + qty0() && rig.w[1].s->loot_taken() == 1, "it works: the copper is in his bag");
    CHECK(gl_removed_slots_in(rig.w[0].got, pc_cls, p1_marks) == std::vector<int32_t>({0}), "p1's open window lost slot 0 too: he was sent the removal event");
    // p3 who never opened it is told nothing; p1 takes a second, the last one closes both windows
    CHECK(gl_removed_slots_in(rig.w[2].got, pc_cls, 0).empty(), "p3 has no window open and is sent nothing");
    const size_t p2_marks = rig.w[1].got.size();
    CHECK(rig.take(0, first, {1}), "p1 takes the oak");
    CHECK(left() == 1 && gl_removed_slots_in(rig.w[1].got, pc_cls, p2_marks) == std::vector<int32_t>({1}) && rig.w[1].s->loot_actor() == first, "p2's window lost it and is still open");
    const size_t p1_marks2 = rig.w[0].got.size(), p2_marks2 = rig.w[1].got.size();
    CHECK(rig.take(1, first, {2}), "p2 takes the Glint: the last stack");
    CHECK(left() == 0 && gl_removed_slots_in(rig.w[0].got, pc_cls, p1_marks2) == std::vector<int32_t>({2}), "p1's window lost it");
    CHECK(gl_listeners_removed_in(rig.w[0].got, pc_cls, p1_marks2) == 1 && gl_listeners_removed_in(rig.w[1].got, pc_cls, p2_marks2) == 1 && rig.w[0].s->loot_actor() == 0 && rig.w[1].s->loot_actor() == 0,
          "the last take closed both windows, once each");
    CHECK(rig.w[0].s->loot_watchers_of(first) == 0, "nobody has the corpse open now");
    // the second corpse is the next member's: p2's
    const uint64_t second = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(second, 0);
    const combat::Corpse* c2 = rig.corpse(second);
    bool p2s = c2 && c2->loot.size() == 3;
    if (c2) {
        for (const combat::LootStack& s : c2->loot) p2s = p2s && s.claim.holder == g1;
    }
    CHECK(p2s, "the second corpse's stacks are p2's");
    rig.open(1, second);
    CHECK(rig.take(1, second, {0, 1, 2}) && rig.corpse(second) && rig.corpse(second)->remaining() == 0 && rig.w[1].s->loot_taken() == 5, "p2 opens it and takes all three at once");
    // two takes in one request of the same stack: the first wins
    const uint64_t third = rig.next_wolf(rig.copper_only);
    rig.kill(third, 0);
    rig.open(2, third);
    const combat::Corpse* c3 = rig.corpse(third);
    CHECK(c3 && c3->loot.size() == 1 && c3->loot[0].claim.holder == rig.w.guid_of(2), "the third corpse is p3's");
    const size_t opens1 = rig.w[0].s->loot_opens();
    rig.open(0, third);
    CHECK(rig.w[0].s->loot_opens() == opens1 && rig.w[0].s->loot_actor() == 0, "p1 presses F on p3's corpse: nothing in it is his, so no window opens for him");
    rig.advance(0.1);
    const int64_t held0 = gl_held(*rig.w[0].s, kGlCopper), held2 = gl_held(*rig.w[2].s, kGlCopper);
    rig.take(2, third, {0});
    rig.take(0, third, {0});
    CHECK(rig.corpse(third) && rig.corpse(third)->remaining() == 0 && gl_held(*rig.w[2].s, kGlCopper) == held2 + rig.corpse(third)->loot[0].quantity && gl_held(*rig.w[0].s, kGlCopper) == held0, "p3 takes it, and p1, who has no window on it, takes nothing: no second helping");
}

AOC_REGISTER_TEST(test_group_loot_turn_window_and_take);

// -------------------------------------------------------------------------------------------------------------------------------
//  the master looter, Free for All and the rolls that are not built
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_master_looter_takes() {
    std::printf("a master looter's stacks are his alone, after 60 s too; when he has left the world they are free after 60 s; Glint stays with the turn\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(3), "a world with ground and three Wolves");
    if (rig.wolves.size() != 3) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls), "a party of three");
    if (!rig.w[2].s) return;
    CHECK(gl_vote_in(rig, 3, gloot_master_rules()), "the party votes every rarity onto Master Looter");
    CHECK(gloot_set_master(rig.w, 0, "p2"), "p1 names p2 the master looter");
    rig.w.settle();
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1);
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3, "p1 kills a Wolf that drops copper, oak and Glint");
    if (!ca || ca->loot.size() != 3) return;
    CHECK(ca->loot[0].claim.holder == g1 && ca->loot[0].claim.kept && ca->loot[1].claim.holder == g1 && ca->loot[1].claim.kept, "the copper and the oak are the master looter's, kept");
    CHECK(ca->loot[2].claim.holder == g0 && !ca->loot[2].claim.kept, "the Glint goes with the turn, whatever the rules: p1's");
    const GcMarks gc_a(rig.w);
    rig.open(2, a);
    std::string why;
    CHECK(gl_windows_in(rig.w[2].got, pc_cls, 0).empty() && rig.w[2].s->loot_actor() == 0 && gc_all_hear(rig.w, {2}, {0, 1}, gc_a, "124 Server: That loot belongs to another member of your group.", &why),
          ("p3 presses F: the copper and the oak are the master looter's and the Glint is p1's, so nothing in it is his: no window, one line: " + why).c_str());
    rig.advance(100.0);   // (the corpse stays 120 s; the Glint, which goes by turn, is free after 60 s)
    ca = rig.corpse(a);   // (read again after the world's tick: a corpse that closed early must fail a check, not end the test)
    CHECK(ca != nullptr, "the corpse is still there 100 s on");
    if (!ca) return;
    rig.open(2, a);
    const auto win = gl_windows_in(rig.w[2].got, pc_cls, 0);
    CHECK(win.size() == 1 && gl_perm(win[0], 0, g0, g1) == "second" && gl_perm(win[0], 2, g0, g1) == "other",
          "100 s on the Glint is free and p3 opens the corpse: his window shows p2's GUID on the copper and his own on the Glint");
    const int64_t copper = gl_held(*rig.w[2].s, kGlCopper);
    rig.take(2, a, {0, 1});
    CHECK(ca->remaining() == 3 && gl_held(*rig.w[2].s, kGlCopper) == copper, "100 s after the death p3 still cannot take the master looter's stacks while p2 is in the world");
    rig.open(1, a);
    rig.take(1, a, {0, 1});
    CHECK(ca->remaining() == 1 && gl_held(*rig.w[1].s, kGlCopper) > 0, "p2, the master looter, takes both, a hundred seconds on");
    // the master looter leaves the world: his stacks are free after 60 s from the death
    const uint64_t c = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(c, 0);
    const combat::Corpse* cc = rig.corpse(c);
    if (!cc || cc->loot.size() != 3) return;
    rig.w[1].s.reset();
    rig.w.settle();
    const size_t marks_c = rig.w[2].got.size();
    rig.open(2, c);
    rig.take(2, c, {0});
    CHECK(cc->remaining() == 3 && gl_windows_in(rig.w[2].got, pc_cls, marks_c).empty(), "p2 has left, but it is not 60 s yet: p3 has no window on the corpse and cannot take his copper");
    rig.advance(61.0);
    cc = rig.corpse(c);   // (read again after the world's tick)
    CHECK(cc != nullptr, "the second corpse is still there 61 s on");
    if (!cc) return;
    rig.open(2, c);
    const int64_t before = gl_held(*rig.w[2].s, kGlCopper);
    rig.take(2, c, {0, 1});
    CHECK(cc->remaining() == 1 && gl_held(*rig.w[2].s, kGlCopper) == before + cc->loot[0].quantity, "61 s after the death, with the master looter gone from the world, p3 takes them");
}

AOC_REGISTER_TEST(test_group_loot_master_looter_takes);

static void test_group_loot_free_for_all_and_rolls_not_built() {
    std::printf("Free for All and Need or Greed leave a stack free for every member who shares; Glint stays with the turn; the window asks for a roll only for the stacks the group rolls for\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(5), "a world with ground and five Wolves");
    if (rig.wolves.size() != 5) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls), "a party of three");
    if (!rig.w[2].s) return;
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1);
    CHECK(gl_vote_in(rig, 3, gloot_ffa()), "the party votes Free for All in");
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3 && ca->loot[0].claim.free() && ca->loot[1].claim.free() && ca->loot[2].claim.holder == g0, "Free for All: the copper and the oak are free, the Glint is p1's");
    rig.open(2, a);
    const auto win = gl_windows_in(rig.w[2].got, pc_cls, 0);
    CHECK(win.size() == 1 && gl_perm(win[0], 0, g0, g1) == "other" && win[0].data.storage[0].check_loot_permission && win[0].data.storage[0].loot_permission.size() == 1, "p3's window offers him the copper with the check on and his own GUID");
    CHECK(rig.take(2, a, {0, 1}) && ca->remaining() == 1 && rig.w[2].s->loot_taken() == 2, "a member who never hit it takes both at once");
    // Need or Greed on Common: no rolls yet, so free
    Rules need_greed;
    need_greed.default_rule = group_loot::kRoundRobin;
    need_greed.by_rarity = {2, 2, 2, 2, 2, 2, 2};
    CHECK(gl_vote_in(rig, 3, need_greed), "the party votes Need or Greed in");
    const uint64_t b = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(b, 0);
    const combat::Corpse* cb = rig.corpse(b);
    CHECK(cb && cb->loot[0].claim.free() && cb->loot[1].claim.free() && !cb->loot[2].claim.free(), "Need or Greed: free for the members who share (and rolled for: see session_loot_roll_tests.inc); the Glint still goes with the turn");
    rig.open(1, b);
    const auto win2 = gl_windows_in(rig.w[1].got, pc_cls, 0);
    // (this window was asserted with the check on for every slot and the payload's rules at the defaults while no roll was built; the copper and the oak are on Need or Greed here and are rolled for)
    CHECK(!win2.empty() && win2.back().data.storage.size() == 3 && !win2.back().data.storage[0].check_loot_permission && !win2.back().data.storage[1].check_loot_permission && win2.back().data.storage[2].check_loot_permission &&
              win2.back().allocation.default_method == 0 && win2.back().allocation.by_rarity[0] == 2 && win2.back().allocation.by_rarity[6] == 2,
          "the window has the check off for the two stacks the group rolls for and on for the Glint (the turn's), and carries the rules of the death: Round Robin, every rarity on Need or Greed");
    // the raid's rules: with the box on the party's count, with it off the raid's own
    CHECK(raid_convert(rig.w, 0), "p1 converts the party to a raid");
    rig.w.settle();
    CHECK(gloot_propose(rig.w, 0, gloot_master_rules(), true) && (rig.w.settle(), gloot_answer(rig.w, 1, true, gloot_master_rules())) && (rig.w.settle(), gloot_answer(rig.w, 2, true, gloot_master_rules())),
          "the raid votes its own rules in: Master Looter for every rarity");
    rig.w.settle();
    const uint64_t c = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(c, 0);
    const combat::Corpse* cc = rig.corpse(c);
    CHECK(cc && cc->loot[0].claim.kept && cc->loot[0].claim.holder == g0, "the raid's own rules count (p1 is the master looter): the copper is his, kept");
    gl_run(rig.w, 2000);   // (the leader's budget of settings calls is a burst of four, and two more a second)
    CHECK(gloot_set_use_party(rig.w, 0, true), "the leader ticks \"Use Party Loot Rules\"");
    rig.w.settle();
    const uint64_t d = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(d, 0);
    const combat::Corpse* cd = rig.corpse(d);
    CHECK(cd && cd->loot[0].claim.free() && cd->loot[1].claim.free(), "with the box on the party's rules (Need or Greed: free) count in the raid");
}

AOC_REGISTER_TEST(test_group_loot_free_for_all_and_rolls_not_built);

// -------------------------------------------------------------------------------------------------------------------------------
//  whose kill it is
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_most_damage_gets_the_corpse() {
    std::printf("whose kill it is: the side with the most damage, the loser has no prompt, no window and no take and keeps his experience\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(8), "a world with ground and eight Wolves");
    if (rig.wolves.size() != 8) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 5) && gl_group(rig.w, 3, false, pc_cls), "p1 leads a party of p1, p2 and p3; p4 and p5 are alone");
    if (!rig.w[4].s) return;
    const auto rights = [&](uint64_t npc) {
        const combat::Corpse* c = rig.corpse(npc);
        return c ? c->rights : std::set<uint64_t>{};
    };
    // two players alone: the one who did more damage, though the other struck the blow
    {
        const uint64_t id = rig.next_wolf(rig.copper_only);
        const size_t kills4 = rig.w[3].s->kills_rewarded(), kills5 = rig.w[4].s->kills_rewarded();
        rig.fight(id, {{3, 0.7}, {4, 0.3}});
        rig.w.settle();
        const combat::Corpse* c = rig.corpse(id);
        char note[1200];
        std::snprintf(note, sizeof note, "two players alone: p4 did 70 percent and p5 30 percent and struck the blow: p4 alone has the right (%zu with a right; p4 %.1f, p5 %.1f damage; %s)", rights(id).size(),
                      rig.w.fx.world->combat()->damage_dealt(id, rig.pawn(3)), rig.w.fx.world->combat()->damage_dealt(id, rig.pawn(4)), rig.last_death_line.c_str());
        CHECK(c && c->parts && rights(id) == std::set<uint64_t>({rig.pawn(3)}), note);
        CHECK(rig.w[3].s->kills_rewarded() == kills4 + 1 && rig.w[4].s->kills_rewarded() == kills5 + 1, "both were given the kill's experience");
        const size_t opens5 = rig.w[4].s->loot_opens(), refused5 = rig.w[4].s->loot_refused();
        rig.open(4, id);
        CHECK(rig.w[4].s->loot_opens() == opens5 && rig.w[4].s->loot_refused() == refused5 + 1 && rig.w[4].s->loot_actor() == 0, "the loser clicks the corpse: no window, one refusal");
        const size_t taken5 = rig.w[4].s->loot_taken();
        rig.open(3, id);
        CHECK(rig.w[3].s->loot_actor() == id, "the winner opens it");
        rig.take(4, id, {0}, /*window_of=*/3);   // (the loser has no window: he sends a request made from the winner's)
        CHECK(rig.w[4].s->loot_taken() == taken5 && c->remaining() == 1, "a take by the loser, made from the winner's window, takes nothing");
        CHECK(rig.take(3, id, {0}) && c->remaining() == 0, "the winner takes the stack");
    }
    // a player alone against a party: the party's two fighters' damage adds up
    {
        const uint64_t id = rig.next_wolf(rig.copper_oak_glint);
        rig.fight(id, {{3, 0.30}, {0, 0.30}, {1, 0.25}, {3, 0.15}});
        const combat::Corpse* c = rig.corpse(id);
        CHECK(c && rights(id) == std::set<uint64_t>({rig.pawn(0), rig.pawn(1), rig.pawn(2)}), "p4 alone did 45 percent and struck the blow; p1 and p2 did 55 together: the party has the right, p3 too, who did nothing");
        bool leaders = c != nullptr;
        if (c) {
            for (const combat::LootStack& s : c->loot) leaders = leaders && s.claim.holder == rig.w.guid_of(0);
        }
        CHECK(leaders, "and its rules apply: the stacks are the leader's, whose turn it is");
    }
    // two members whose sum beats a stronger stranger
    {
        const uint64_t id = rig.next_wolf(rig.copper_only);
        rig.fight(id, {{3, 0.40}, {1, 0.30}, {2, 0.30}});
        CHECK(rights(id).count(rig.pawn(3)) == 0 && rights(id).count(rig.pawn(1)) == 1 && rights(id).count(rig.pawn(2)) == 1, "p2 and p3 did 30 percent each and p4, stronger than either, 40: the party's 60 beat his 40");
    }
    // the loser keeps his experience and has no window
    {
        const uint64_t id = rig.next_wolf(rig.copper_only);
        rig.w.settle();   // (the experience of the kills before this one is applied: p3 finished the one above)
        const size_t k = rig.w[2].s->kills_rewarded();
        rig.fight(id, {{4, 0.8}, {2, 0.1}, {4, 0.1}});
        rig.w.settle();
        CHECK(rights(id) == std::set<uint64_t>({rig.pawn(4)}), "a party member who did 10 percent against a stranger's 90 loses the corpse: p5 alone has the right");
        char note[160];
        std::snprintf(note, sizeof note, "...and keeps his experience: the kill was applied to him once (%zu then, %zu now)", k, rig.w[2].s->kills_rewarded());
        CHECK(rig.w[2].s->kills_rewarded() == k + 1, note);
        rig.open(2, id);
        CHECK(rig.w[2].s->loot_actor() == 0, "he has no window");
        CHECK(rig.w[0].s->loot_opens() == 0 && rig.w[1].s->loot_opens() == 0, "and neither has the rest of his party");
    }
    // a player who left the world takes his damage with him
    {
        const uint64_t id = rig.next_wolf(rig.copper_only);
        rig.hit(id, 3, 1.0);
        rig.hit(id, 3, 0.7 * (rig.w.fx.world->combat()->health_of(id) + 1.0));
        rig.hit(id, 4, 1.0);
        rig.w[3].s.reset();   // p4 leaves the world
        rig.w.settle();
        rig.kill(id, 4);
        CHECK(rights(id) == std::set<uint64_t>({rig.pawn(4)}), "p4 did most of the damage and left before the Wolf died: p5, who is left, has the corpse");
    }
}

AOC_REGISTER_TEST(test_group_loot_most_damage_gets_the_corpse);

static void test_group_loot_as_before_for_a_player_alone() {
    std::printf("a player alone and a game master's kill: every right and every stack as before, free\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(3), "a world with ground and three Wolves");
    if (rig.wolves.size() != 3) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 2), "two players, in no party");
    if (!rig.w[1].s) return;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    bool free = ca && ca->loot.size() == 3;
    if (ca) {
        for (const combat::LootStack& s : ca->loot) free = free && s.claim.free();
    }
    CHECK(ca && ca->rights == std::set<uint64_t>({rig.pawn(0)}) && free, "a player alone: his right alone, and no stack held");
    rig.open(0, a);
    const auto win = gl_windows_in(rig.w[0].got, pc_cls, 0);
    bool mine = win.size() == 1 && win[0].data.storage.size() == 3;
    for (size_t i = 0; mine && i < 3; ++i) mine = gl_perm(win[0], i, rig.w.guid_of(0), rig.w.guid_of(1)) == "first" && win[0].data.storage[i].check_loot_permission;
    CHECK(mine, "his window lists his GUID for each stack, with the check on, as always");
    rig.open(1, a);
    CHECK(rig.w[1].s->loot_opens() == 0, "another player may not open it");
    // a lone leader of a party that never formed: also as before
    CHECK(party_invite(rig.w, 0, "p2"), "p1 invites p2, who does not answer: p1 is the whole group");
    rig.w.settle();
    const uint64_t b = rig.next_wolf(rig.copper_only);
    rig.kill(b, 0);
    const combat::Corpse* cb = rig.corpse(b);
    CHECK(cb && cb->rights == std::set<uint64_t>({rig.pawn(0)}) && cb->loot.size() == 1 && cb->loot[0].claim.free(), "a leader alone in his group: as before");
    // a game master's kill: every player in the world, no stack held
    const uint64_t c = rig.next_wolf(rig.copper_oak_glint);
    std::string why;
    CHECK(rig.w.fx.world->combat()->gm_kill(c, rig.clock, why), "a game master kills a Wolf");
    const combat::Corpse* cc = rig.corpse(c);
    bool gm_free = cc != nullptr;
    if (cc) {
        for (const combat::LootStack& s : cc->loot) gm_free = gm_free && s.claim.free();
    }
    CHECK(cc && cc->rights.count(rig.pawn(0)) == 1 && cc->rights.count(rig.pawn(1)) == 1 && gm_free, "every player in the world has the right and no stack is held");
}

AOC_REGISTER_TEST(test_group_loot_as_before_for_a_player_alone);

// -------------------------------------------------------------------------------------------------------------------------------
//  a window is open only while something in it is the player's
//
//  The game's loot window lists only the stacks the player may take and closes itself when it lists none, so F on a corpse that holds nothing of his gives no window at all: the
//  server sends no payload, holds no window of his, and he reads one line.  A window that has nothing left that is his is closed as an emptied corpse's is.
// -------------------------------------------------------------------------------------------------------------------------------

static void test_group_loot_no_window_for_a_corpse_with_nothing_of_his() {
    std::printf("F on a corpse that holds nothing of his: one line and no window, nothing sent to him when another member takes it, and 60 s on F opens it with every stack his\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(3), "a world with ground and three Wolves");
    if (rig.wolves.size() != 3) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls), "p1 leads a party of three");
    if (!rig.w[2].s) return;
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1);
    const std::string belongs = "124 Server: That loot belongs to another member of your group.";
    std::string why;
    // the first corpse is p1's turn: three stacks, all his
    const uint64_t first = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(first, 0);
    const combat::Corpse* c1 = rig.corpse(first);
    CHECK(c1 && c1->loot.size() == 3 && c1->loot[0].claim.holder == g0 && c1->loot[1].claim.holder == g0 && c1->loot[2].claim.holder == g0, "p1's Wolf leaves copper, oak and Glint, all p1's: it is his turn");
    if (!c1 || c1->loot.size() != 3) return;
    rig.w.settle();
    const size_t opens2 = rig.w[1].s->loot_opens(), refused2 = rig.w[1].s->loot_refused(), marks2 = rig.w[1].got.size();
    const GcMarks gc_f(rig.w);
    rig.open(1, first);
    CHECK(gl_windows_in(rig.w[1].got, pc_cls, marks2).empty(), "p2 presses F on it: no payload is sent to him");
    CHECK(rig.w[1].s->loot_actor() == 0 && rig.w[1].s->loot_opens() == opens2 && rig.w[1].s->loot_refused() == refused2 + 1 && rig.w[0].s->loot_watchers_of(first) == 0,
          "the server holds no window of his, and the press is refused");
    CHECK(gc_all_hear(rig.w, {1}, {0, 2}, gc_f, belongs, &why), ("he reads one system line and the others nothing: " + why).c_str());
    // p1 opens it and takes everything: p2's client is sent nothing
    rig.open(0, first);
    const size_t marks2b = rig.w[1].got.size();
    CHECK(rig.take(0, first, {0, 1, 2}) && c1->remaining() == 0 && rig.w[0].s->loot_taken() == 3, "p1 opens it and takes all three");
    CHECK(gl_windows_in(rig.w[1].got, pc_cls, marks2b).empty() && gl_removed_slots_in(rig.w[1].got, pc_cls, marks2b).empty() && gl_listeners_removed_in(rig.w[1].got, pc_cls, marks2b) == 0,
          "p2's client is sent no removal, no close and no window");
    // the turn goes on: the second corpse is p2's, the third is p3's and nobody takes it
    const uint64_t second = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(second, 0);
    const combat::Corpse* c2 = rig.corpse(second);
    CHECK(c2 && c2->loot.size() == 3 && c2->loot[0].claim.holder == g1, "the second corpse is p2's");
    rig.open(1, second);
    CHECK(rig.take(1, second, {0, 1, 2}) && c2->remaining() == 0, "he opens it at once and takes all three: a corpse that is his needs no wait");
    const uint64_t third = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(third, 0);
    const combat::Corpse* c3 = rig.corpse(third);
    CHECK(c3 && c3->loot.size() == 3 && c3->loot[0].claim.holder == rig.w.guid_of(2) && c3->loot[2].claim.holder == rig.w.guid_of(2), "the third corpse is p3's, and nobody takes it");
    if (!c3 || c3->loot.size() != 3) return;
    rig.advance(59.0);
    const size_t marks59 = rig.w[1].got.size();
    const GcMarks gc59(rig.w);
    rig.open(1, third);
    CHECK(gl_windows_in(rig.w[1].got, pc_cls, marks59).empty() && rig.w[1].s->loot_actor() == 0 && gc_all_hear(rig.w, {1}, {0, 2}, gc59, belongs, &why),
          ("59 s after the death it is still p3's: F gives p2 the line again and no window: " + why).c_str());
    rig.advance(2.0);
    const size_t marks61 = rig.w[1].got.size(), taken_before = rig.w[1].s->loot_taken();
    rig.open(1, third);
    const auto win = gl_windows_in(rig.w[1].got, pc_cls, marks61);
    CHECK(win.size() == 1 && win[0].data.storage.size() == 3 && gl_perm(win[0], 0, g0, g1) == "second" && gl_perm(win[0], 1, g0, g1) == "second" && gl_perm(win[0], 2, g0, g1) == "second",
          "61 s after the death F opens it for p2: the payload holds all three stacks, each with the check on and p2's own GUID");
    CHECK(rig.w[1].s->loot_actor() == third && rig.w[0].s->loot_watchers_of(third) == 1, "and the server holds his window");
    CHECK(rig.take(1, third, {0, 1, 2}) && rig.w[1].s->loot_taken() == taken_before + 3 && rig.w[1].s->loot_actor() == 0, "he takes all three, and his window closes");
}

AOC_REGISTER_TEST(test_group_loot_no_window_for_a_corpse_with_nothing_of_his);

static void test_group_loot_a_mixed_window_closes_when_his_last_stack_is_gone() {
    std::printf("a corpse of the master looter's stacks and a Glint that goes by turn: the turn holder's window closes when his Glint is taken, and the master looter's take sends him nothing\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls), "a party of three");
    if (!rig.w[2].s) return;
    CHECK(gl_vote_in(rig, 3, gloot_master_rules()), "the party votes every rarity onto Master Looter");
    CHECK(gloot_set_master(rig.w, 0, "p2"), "p1 names p2 the master looter");
    rig.w.settle();
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1);
    const std::string belongs = "124 Server: That loot belongs to another member of your group.";
    std::string why;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3 && ca->loot[0].claim.holder == g1 && ca->loot[0].claim.kept && ca->loot[1].claim.holder == g1 && ca->loot[1].claim.kept && ca->loot[2].claim.holder == g0 && !ca->loot[2].claim.kept,
          "the copper and the oak are the master looter's, the Glint goes with the turn: p1's");
    if (!ca || ca->loot.size() != 3) return;
    // the turn holder opens it: the window holds all three stacks, and one of them is his
    rig.open(0, a);
    const auto win = gl_windows_in(rig.w[0].got, pc_cls, 0);
    CHECK(win.size() == 1 && win[0].data.storage.size() == 3 && gl_perm(win[0], 0, g0, g1) == "second" && gl_perm(win[0], 1, g0, g1) == "second" && gl_perm(win[0], 2, g0, g1) == "first",
          "p1 opens it: his GUID is on the Glint, the master looter's on the copper and the oak (the client hides those)");
    CHECK(rig.w[0].s->loot_actor() == a && rig.w[0].s->loot_watchers_of(a) == 1 && rig.w[0].s->loot_slots_listed(*ca) == 1, "the window is open: one stack of it is his");
    // a request for the master looter's stacks: skipped, one line, the window stays
    const GcMarks gc_forged(rig.w);
    CHECK(rig.take(0, a, {0, 1}), "p1 asks for the copper and the oak all the same");
    CHECK(ca->remaining() == 3 && gc_all_hear(rig.w, {0}, {1, 2}, gc_forged, belongs, &why) && rig.w[0].s->loot_actor() == a, ("nothing is taken, p1 reads one line, his window stays open: " + why).c_str());
    // he takes his Glint: the removal, then the close; the server forgets the window; the corpse stays
    const size_t marks = rig.w[0].got.size();
    CHECK(rig.take(0, a, {2}), "p1 takes the Glint");
    CHECK(ca->remaining() == 2 && ca->loot[2].taken && rig.w[0].s->loot_taken() == 1, "the Glint is his, and the corpse stays with the master looter's two");
    const size_t removal_at = gl_removal_index_in(rig.w[0].got, pc_cls, marks), close_at = gl_first_call_in(rig.w[0].got, pc_cls, "ClientRemoveListenerFromStorage", marks);
    CHECK(gl_removed_slots_in(rig.w[0].got, pc_cls, marks) == std::vector<int32_t>({2}) && gl_listeners_removed_in(rig.w[0].got, pc_cls, marks) == 1 && removal_at != SIZE_MAX && close_at != SIZE_MAX && removal_at < close_at,
          "p1's client is sent the removal of the Glint and then, once, the close of the window");
    CHECK(rig.w[0].s->loot_actor() == 0 && rig.w[0].s->loot_watchers_of(a) == 0, "the server holds no window of his");
    // pressing F again gives the line: nothing in it is his
    const size_t opens1 = rig.w[0].s->loot_opens(), marks_f = rig.w[0].got.size();
    const GcMarks gc_f(rig.w);
    rig.open(0, a);
    CHECK(rig.w[0].s->loot_opens() == opens1 && gl_windows_in(rig.w[0].got, pc_cls, marks_f).empty() && gc_all_hear(rig.w, {0}, {1, 2}, gc_f, belongs, &why), ("F again: no window and the line: " + why).c_str());
    // the master looter opens it and takes his two: the turn holder is sent nothing
    rig.open(1, a);
    const auto win2 = gl_windows_in(rig.w[1].got, pc_cls, 0);
    CHECK(win2.size() == 1 && win2[0].data.storage.size() == 3 && gl_perm(win2[0], 0, g0, g1) == "second" && gl_perm(win2[0], 1, g0, g1) == "second", "p2, the master looter, opens it: the copper and the oak are his");
    const size_t marks_p1 = rig.w[0].got.size();
    CHECK(rig.take(1, a, {0, 1}) && ca->remaining() == 0, "p2 takes both: the corpse is empty");
    CHECK(gl_windows_in(rig.w[0].got, pc_cls, marks_p1).empty() && gl_removed_slots_in(rig.w[0].got, pc_cls, marks_p1).empty() && gl_listeners_removed_in(rig.w[0].got, pc_cls, marks_p1) == 0,
          "p1, whose window was closed, is sent no removal, no close and no window");
}

AOC_REGISTER_TEST(test_group_loot_a_mixed_window_closes_when_his_last_stack_is_gone);

static void test_group_loot_free_for_all_windows_stay_while_a_stack_is_theirs() {
    std::printf("Free for All: two windows on three free stacks: a take leaves the other window open with the rest and the last take closes both; a member with nothing left that is his is closed too\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(2), "a world with ground and two Wolves");
    if (rig.wolves.size() != 2) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls), "a party of three");
    if (!rig.w[2].s) return;
    CHECK(gl_vote_in(rig, 3, gloot_ffa()), "the party votes Free for All in");
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1);
    const std::string belongs = "124 Server: That loot belongs to another member of your group.";
    std::string why;
    // three free stacks, two open windows
    const uint64_t a = rig.next_wolf(rig.copper_oak_iron);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3 && ca->loot[0].claim.free() && ca->loot[1].claim.free() && ca->loot[2].claim.free(), "Free for All: copper, oak and iron are free for every member");
    if (!ca || ca->loot.size() != 3) return;
    rig.open(0, a);
    rig.open(1, a);
    CHECK(rig.w[0].s->loot_watchers_of(a) == 2 && rig.w[0].s->loot_slots_listed(*ca) == 3 && rig.w[1].s->loot_slots_listed(*ca) == 3, "p1 and p2 have the corpse open, and all three stacks are listed for each");
    size_t m1 = rig.w[0].got.size(), m2 = rig.w[1].got.size();
    CHECK(rig.take(0, a, {0}) && ca->remaining() == 2, "p1 takes the copper");
    CHECK(gl_removed_slots_in(rig.w[1].got, pc_cls, m2) == std::vector<int32_t>({0}) && gl_listeners_removed_in(rig.w[1].got, pc_cls, m2) == 0 && rig.w[1].s->loot_actor() == a && rig.w[1].s->loot_slots_listed(*ca) == 2,
          "p2's window lost the copper and is still open, with two stacks");
    // the same stack again, from p2's window, which still shows it as the payload had it: the stack is taken already, so the request is skipped and refused, and nothing changes
    const int64_t copper_p2 = gl_held(*rig.w[1].s, kGlCopper);
    const size_t refused_p2 = rig.w[1].s->loot_refused(), taken_p2 = rig.w[1].s->loot_taken();
    CHECK(rig.take(1, a, {0}), "p2 sends a take of the copper, which p1 took");
    CHECK(gl_held(*rig.w[1].s, kGlCopper) == copper_p2 && rig.w[1].s->loot_taken() == taken_p2 && rig.w[1].s->loot_refused() == refused_p2 + 1 && ca->remaining() == 2 && rig.w[1].s->loot_actor() == a,
          "it is refused: his bag is as it was, nothing was taken twice, and his window stays open");
    CHECK(gl_listeners_removed_in(rig.w[0].got, pc_cls, m1) == 0 && rig.w[0].s->loot_actor() == a, "so is p1's own");
    m1 = rig.w[0].got.size();
    m2 = rig.w[1].got.size();
    CHECK(rig.take(1, a, {1}) && ca->remaining() == 1, "p2 takes the oak");
    CHECK(gl_removed_slots_in(rig.w[0].got, pc_cls, m1) == std::vector<int32_t>({1}) && gl_listeners_removed_in(rig.w[0].got, pc_cls, m1) == 0 && gl_listeners_removed_in(rig.w[1].got, pc_cls, m2) == 0 &&
              rig.w[0].s->loot_actor() == a && rig.w[1].s->loot_actor() == a,
          "p1's window lost it and both windows are still open, with one stack");
    m1 = rig.w[0].got.size();
    m2 = rig.w[1].got.size();
    CHECK(rig.take(0, a, {2}) && ca->remaining() == 0, "p1 takes the iron: the last stack");
    CHECK(gl_listeners_removed_in(rig.w[0].got, pc_cls, m1) == 1 && gl_listeners_removed_in(rig.w[1].got, pc_cls, m2) == 1 && rig.w[0].s->loot_actor() == 0 && rig.w[1].s->loot_actor() == 0 &&
              rig.w[0].s->loot_watchers_of(a) == 0,
          "the last take closed both windows, once each");
    // two free stacks and a Glint of the turn holder's: the windows of the two others have only the free ones
    const uint64_t b = rig.next_wolf(rig.copper_oak_glint);
    rig.kill(b, 0);
    const combat::Corpse* cb = rig.corpse(b);
    CHECK(cb && cb->loot.size() == 3 && cb->loot[0].claim.free() && cb->loot[1].claim.free() && cb->loot[2].claim.holder == g0, "the next corpse: the copper and the oak are free, the Glint is p1's");
    if (!cb || cb->loot.size() != 3) return;
    rig.open(1, b);
    rig.open(2, b);
    CHECK(rig.w[0].s->loot_watchers_of(b) == 2 && rig.w[1].s->loot_slots_listed(*cb) == 2 && rig.w[2].s->loot_slots_listed(*cb) == 2, "p2 and p3 open it: two stacks are listed for each, the Glint is not theirs");
    m1 = rig.w[1].got.size();
    m2 = rig.w[2].got.size();
    CHECK(rig.take(1, b, {0}) && cb->remaining() == 2, "p2 takes the copper");
    CHECK(gl_removed_slots_in(rig.w[2].got, pc_cls, m2) == std::vector<int32_t>({0}) && gl_listeners_removed_in(rig.w[2].got, pc_cls, m2) == 0 && rig.w[2].s->loot_actor() == b && rig.w[1].s->loot_actor() == b,
          "p3's window lost it and stays open: the oak is his");
    m1 = rig.w[1].got.size();
    m2 = rig.w[2].got.size();
    CHECK(rig.take(1, b, {1}) && cb->remaining() == 1, "p2 takes the oak: the Glint is all that is left in the corpse");
    const size_t removal_at = gl_removal_index_in(rig.w[2].got, pc_cls, m2), close_at = gl_first_call_in(rig.w[2].got, pc_cls, "ClientRemoveListenerFromStorage", m2);
    CHECK(gl_removed_slots_in(rig.w[2].got, pc_cls, m2) == std::vector<int32_t>({1}) && gl_listeners_removed_in(rig.w[2].got, pc_cls, m2) == 1 && removal_at != SIZE_MAX && removal_at < close_at,
          "p3's client is sent the removal of the oak and then the close: nothing left in it is his");
    CHECK(gl_listeners_removed_in(rig.w[1].got, pc_cls, m1) == 1 && rig.w[1].s->loot_actor() == 0 && rig.w[2].s->loot_actor() == 0 && rig.w[0].s->loot_watchers_of(b) == 0, "so is p2's own, and the server holds neither window");
    CHECK(rig.corpse(b) && rig.corpse(b)->remaining() == 1, "the corpse itself stays, with the Glint");
    // F gives p3 the line now; 61 s on the Glint is free for him and F opens it again
    const size_t m3 = rig.w[2].got.size();
    const GcMarks gc_f(rig.w);
    rig.open(2, b);
    CHECK(gl_windows_in(rig.w[2].got, pc_cls, m3).empty() && gc_all_hear(rig.w, {2}, {0, 1}, gc_f, belongs, &why), ("F gives p3 the line and no window: " + why).c_str());
    rig.advance(61.0);
    const size_t m3b = rig.w[2].got.size();
    rig.open(2, b);
    const auto win = gl_windows_in(rig.w[2].got, pc_cls, m3b);
    CHECK(win.size() == 1 && win[0].data.storage.size() == 3 && gl_perm(win[0], 2, g0, g1) == "other" && rig.w[2].s->loot_actor() == b, "61 s on, the Glint is free: F opens the corpse again, with the Glint listed for p3");
}

AOC_REGISTER_TEST(test_group_loot_free_for_all_windows_stay_while_a_stack_is_theirs);

static void test_group_loot_a_member_far_at_the_death_opens_the_corpse() {
    std::printf("a member 168 m away at the death, with no channel for the creature, walks up to the corpse: the actor's open carries the loot component, the container and the interaction offered to him; he opens it and takes\n");
    const std::string db = gl_db();
    if (!fs::exists(db)) return;
    GlRig rig(db);
    CHECK(rig.prepare(1), "a world with ground and a Wolf");
    if (rig.wolves.size() != 1) return;
    const schema::ClassSchema& pc_cls = class_named("AoCPlayerControllerBP_C");
    CHECK(gl_enter(rig, 3) && gl_group(rig.w, 3, false, pc_cls), "p1 leads a party of three");
    if (!rig.w[2].s) return;
    const std::array<uint32_t, 4> g0 = rig.w.guid_of(0), g1 = rig.w.guid_of(1), g2 = rig.w.guid_of(2);
    const std::string belongs = "124 Server: That loot belongs to another member of your group.";
    std::string why;
    const uint64_t a = rig.next_wolf(rig.copper_oak_glint);
    const auto stand = [&](double metres) {
        const world::WorldActor* at = rig.w.fx.world->registry().find(a);
        return at && rig.w[2].s->gm_teleport(rig.w[2].conn, at->x + metres * 100.0, at->y, kChatZ, rig.w.t, "the loot test").status == PlayerSession::GmMoveResult::Status::Moved;
    };
    CHECK(stand(168.0), "p3 stands 168 m from the Wolf");
    rig.advance(0.5);
    const ActorView* view = rig.w[2].s->actor_view();
    char note[200];
    std::snprintf(note, sizeof note, "p3 has no awake channel for the Wolf at its death (the view's state is %d)", view ? static_cast<int>(view->state_of(a)) : -1);
    CHECK(view && view->state_of(a) != world::ClientState::Awake, note);
    rig.kill(a, 0);
    const combat::Corpse* ca = rig.corpse(a);
    CHECK(ca && ca->loot.size() == 3 && ca->rights.count(rig.pawn(2)) == 1 && ca->loot[0].claim.holder == g0, "p1's Wolf dies: p3, 168 m away, is within 300 m and shares the corpse; the stacks are p1's turn");
    if (!ca || ca->loot.size() != 3) return;
    // he walks up to it, 5 s on
    rig.advance(5.0);
    CHECK(stand(3.0), "p3 walks up to the corpse: 3 m");
    rig.advance(0.5);
    std::snprintf(note, sizeof note, "the view opens the corpse for him on an awake channel (the view's state is %d)", view ? static_cast<int>(view->state_of(a)) : -1);
    CHECK(view && view->state_of(a) == world::ClientState::Awake, note);
    // what an open of the actor carries for him: the actor as the view draws it for his connection
    const world::WorldActor* corpse_actor = rig.w.fx.world->registry().find(a);
    CHECK(corpse_actor != nullptr, "the corpse is an actor of the registry");
    if (!corpse_actor) return;
    repl::Actor shown = corpse_actor->actor;
    world::set_player(shown, repl::GuidValue{g2[0], g2[1], g2[2], g2[3]}, true);
    repl::ObjectState loot_state, storage_state, inter_state;
    CHECK(gl_open_state_of(shown, "ULootComponent", loot_state), "the open carries the loot component");
    CHECK(gl_open_state_of(shown, "UItemStorageComponent", storage_state), "the open carries the loot container");
    const bool has_inter = gl_open_state_of(shown, "UInteractableComponent", inter_state);
    CHECK(has_inter, "the open carries the interactable component");
    const GlFirstInput input = has_inter ? gl_first_input_of(inter_state) : GlFirstInput{};
    const int64_t his = static_cast<int64_t>(static_cast<int32_t>(g2[0]));
    std::snprintf(note, sizeof note, "the first input is on state 2 (available) with his GUID among the players (state %lld, %zu player(s))", static_cast<long long>(input.state), input.players.size());
    CHECK(input.state == 2 && std::find(input.players.begin(), input.players.end(), his) != input.players.end(), note);
    // F: it is p1's turn for 60 s, so he reads the line
    const size_t marks_f = rig.w[2].got.size();
    const GcMarks gc_f(rig.w);
    rig.open(2, a);
    CHECK(gl_windows_in(rig.w[2].got, pc_cls, marks_f).empty() && rig.w[2].s->loot_actor() == 0 && gc_all_hear(rig.w, {2}, {0, 1}, gc_f, belongs, &why), ("F gives him the line while it is p1's: " + why).c_str());
    // 61 s from the death everything is free: he opens it and takes a stack
    rig.advance(56.0);
    const size_t marks_o = rig.w[2].got.size();
    const int64_t copper = gl_held(*rig.w[2].s, kGlCopper);
    rig.open(2, a);
    const auto win = gl_windows_in(rig.w[2].got, pc_cls, marks_o);
    CHECK(win.size() == 1 && win[0].data.storage.size() == 3 && gl_perm(win[0], 0, g0, g1) == "other" && rig.w[2].s->loot_actor() == a, "61 s after the death he opens it: every stack carries his own GUID");
    CHECK(rig.take(2, a, {0}), "he asks for the copper");
    CHECK(rig.corpse(a) && rig.corpse(a)->remaining() == 2 && gl_held(*rig.w[2].s, kGlCopper) == copper + rig.corpse(a)->loot[0].quantity && rig.w[2].s->loot_taken() == 1, "the copper is in his bag");
}

AOC_REGISTER_TEST(test_group_loot_a_member_far_at_the_death_opens_the_corpse);
