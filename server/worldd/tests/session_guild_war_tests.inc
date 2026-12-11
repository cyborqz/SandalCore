// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/session_guild_war_tests.inc: Guild Wars (declaration, scroll flow,
//  5m -> 2h tick, login sync, leave/kick/disband cleanup, and charge/active caps)
// ============================================================================
#include "protocol/repl/guild_war_rpc.h"

namespace {

constexpr int64_t  kTestWarScrollDm    = 6064634128053305344ll;
constexpr int64_t  kTestWarScrollT1    = 6064630603457036288ll;
constexpr int64_t  kTestWarV2          = 6064634127369637112ll;
constexpr uint64_t kTestWarInstigator  = 6064630610806636544ull;
constexpr uint64_t kTestWarRecipient   = 6064631086261600301ull;
constexpr uint64_t kGuildReqDeclareWar = 10;

static const std::filesystem::path& war_fixture_db() {
    static const std::filesystem::path dir = content_fixture::make_temp_dir("worldd_war_session_");
    static const std::filesystem::path db = dir / "content.db";
    static const bool made = [] {
        content_fixture::DbOptions o;
        o.war_tables = true;
        return content_fixture::make_db(db, o);
    }();
    if (!made) {
        std::printf("  [FAIL] the war content.db fixture cannot be made\n");
        std::exit(2);
    }
    return db;
}

static std::string test_war_scroll_guid(uint32_t n) {
    char text[33];
    std::snprintf(text, sizeof text, "%08x%08x%08x%08x", 0x60646341u + n, 0x28053305u, 0x34410000u + n, n);
    return text;
}

static svc::InventoryItem test_war_scroll_item(int slot, const std::string& guid, int64_t record = kTestWarScrollDm) {
    svc::InventoryItem item;
    item.container = svc::ItemContainer::Backpack;
    item.slot = slot;
    item.item_record_id = record;
    item.instance_guid = guid;
    item.quantity = 1;
    item.quality = 1;
    item.durability = 0;
    item.created_at_ms = 1'771'299'474'000ll;
    return item;
}

static svc::Character test_war_guild_char(const char* name, const std::array<uint32_t, 4>& words, const std::string& guild_id,
                                          const std::string& guild_name, int rank,
                                          const std::vector<std::pair<const svc::Character*, int>>& members, int war_scrolls,
                                          uint32_t scroll_seed) {
    svc::Character c = guild_record(name, words, guild_id, guild_name, rank, members);
    c.level = 25;
    for (int i = 0; i < war_scrolls; ++i) {
        c.items.push_back(test_war_scroll_item(4 + i, test_war_scroll_guid(scroll_seed + static_cast<uint32_t>(i))));
    }
    return c;
}

static bool test_war_has_scroll(const PartyWorld& w, size_t who, int slot, const std::string& guid) {
    const svc::InventoryItem* held = w.p[who].s ? w.p[who].s->inventory().at(svc::ItemContainer::Backpack, slot) : nullptr;
    return held && (held->item_record_id == kTestWarScrollDm || held->item_record_id == kTestWarScrollT1) && held->instance_guid == guid;
}

static bool test_war_use_scroll(PartyWorld& w, size_t who, int slot, const std::string& guid) {
    if (!w[who].s) return false;
    const BunchWriter used = test_guild_item_use("ServerItemUsed", slot, guid);
    const BunchWriter activated = test_guild_item_use("ServerActivateItem", slot, guid);
    if (used.bit_pos() == 0 || activated.bit_pos() == 0) return false;
    const uint32_t channel = w[who].s->channel_of(bs::Role::Pawn);
    w.client_sends(w[who], {w[who].client.actor(channel, used, true), w[who].client.actor(channel, activated, true)});
    return true;
}

static std::vector<repl::RpcCall> test_war_pawn_calls(const PartyWorld& w, size_t who, size_t from) {
    std::vector<repl::RpcCall> out;
    if (!w.p[who].s) return out;
    const uint32_t pawn_ch = w.p[who].s->channel_of(bs::Role::Pawn);
    for (size_t i = from; i < w.p[who].got.size(); ++i) {
        const fake::Delivered& d = w.p[who].got[i];
        if (d.channel != pawn_ch || d.open || d.close) continue;
        const auto blocks = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
        if (!blocks) continue;
        for (const repl::BlockView& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t p = b.payload_pos;
            auto calls = repl::read_rpc_fields(class_named("PlayerPawn_C"), d.content.data(), b.payload_pos + b.payload_bits, p);
            if (calls) {
                for (auto& c : *calls) out.push_back(std::move(c));
            }
        }
    }
    return out;
}

static bool test_war_declare(PartyWorld& w, size_t who, const std::array<uint32_t, 4>& target_guild, int64_t war_record_id = kTestWarV2) {
    const schema::RpcSchema* rpc = class_named("UIntrepidGuildComponent").rpc("ServerDeclareWar");
    repl::RpcParams params;
    if (!rpc || !test_guild_put_words(*rpc, params, "TargetGuildGuid", target_guild) ||
        !repl::set_rpc_param(*rpc, params, "WarRecordID", repl::Value::i64(war_record_id))) {
        return false;
    }
    return test_guild_send(w, who, "ServerDeclareWar", params);
}

static bool test_war_get_guilds_list(PartyWorld& w, size_t who) {
    return test_guild_send(w, who, "ServerGetUpdatedGuildsList");
}

static bool test_war_get_active_wars(PartyWorld& w, size_t who, uint8_t war_type = 1) {
    if (!w[who].s) return false;
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerGetActiveWars");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "WarType", repl::Value::u64(war_type))) return false;
    const BunchWriter bw = client_rpc(pawn, "ServerGetActiveWars", params);
    if (bw.bit_pos() == 0) return false;
    w.client_sends(w[who], {w[who].client.actor(w[who].s->channel_of(bs::Role::Pawn), bw, true)});
    return true;
}

static std::optional<std::vector<repl::WarDisplayEntry>> test_war_display(const PlayerSession& s) {
    const repl::Subobject* sub = test_guild_component(s);
    if (!sub || !sub->obj.schema) return std::nullopt;
    const repl::Value* v = sub->obj.state.get(*sub->obj.schema, "GuildWarData");
    const auto* arr = v ? v->get_if<repl::ArrayValue>() : nullptr;
    if (!arr) return std::vector<repl::WarDisplayEntry>{};
    return repl::parse_war_display_array(repl::property_elements_of(*sub->obj.schema, "GuildWarData"), *arr);
}

static const repl::AlignmentContainer* test_war_alignment_container(const repl::ObjectState& o) {
    if (!o.schema) return nullptr;
    const repl::Value* v = o.state.get(*o.schema, "Alignments");
    return v ? v->get_if<repl::AlignmentContainer>() : nullptr;
}

static bool test_war_actor_holds_alignment(const repl::Actor& actor, uint64_t key, const std::array<uint32_t, 4>* match_war = nullptr) {
    for (const repl::Subobject& sub : actor.subobjects) {
        if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UAlignmentComponent") continue;
        const repl::AlignmentContainer* c = test_war_alignment_container(sub.obj);
        if (!c) continue;
        for (const repl::AlignmentContainer::Instance& inst : c->instances) {
            if (inst.key != key) continue;
            if (!match_war) return true;
            for (const repl::GuidValue& g : inst.guids) {
                if (g.a == (*match_war)[0] && g.b == (*match_war)[1] && g.c == (*match_war)[2] && g.d == (*match_war)[3]) return true;
            }
        }
    }
    return false;
}

static bool test_war_own_has_alignment(const PartyWorld& w, size_t who, uint64_t key, const std::array<uint32_t, 4>* match_war = nullptr) {
    return w.p[who].s && test_war_actor_holds_alignment(w.p[who].s->bootstrap().pawn(), key, match_war);
}

static bool test_war_shown_has_alignment(const PartyWorld& w, size_t who, uint64_t key) {
    if (!w.p[who].s) return false;
    const uint64_t pid = static_cast<uint64_t>(w.p[who].s->bootstrap().setup().player_id);
    const world::WorldActor* wa = nullptr;
    w.fx.world->registry().for_each([&](const world::WorldActor& a) {
        if (a.kind == world::ActorKind::Player && a.owner == pid) wa = &a;
    });
    return wa && test_war_actor_holds_alignment(wa->actor, key);
}

static std::vector<uint8_t> test_war_errors(const std::vector<TestGuildReply>& replies) {
    std::vector<uint8_t> out;
    for (const TestGuildReply& r : replies) {
        if (r.name == "ClientReportGuildError") out.push_back(static_cast<uint8_t>(test_guild_reply_whole(r, "GuildError")));
    }
    return out;
}

static std::string test_war_guild_id(int n) {
    char text[33];
    std::snprintf(text, sizeof text, "%032llx", 0x5555000000000000ull + static_cast<unsigned long long>(n));
    return text;
}

}  // namespace

static void test_guild_war_scroll_permissions_and_lifecycle() {
    std::printf("guild wars: scroll gating, declaration flow, 5m->2h tick, login toast, and leave/kick cleanup\n");
    std::fflush(stdout);
    TestGuildSink sink;
    PartyWorld w(war_fixture_db().string());
    w.fx.world->set_position_sink(&sink);
    int64_t wall_sec = 1'771'500'000ll;
    w.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct WallGuard {
        PlayerWorld* world;
        ~WallGuard() {
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } wall_guard{w.fx.world.get()};

    const std::string ga_id_str = test_war_guild_id(1);
    const std::string gb_id_str = test_war_guild_id(2);
    svc::Character ra = party_record("warleader_a", {0x7001, 0, 0, 1});
    svc::Character rm = party_record("warmember_a", {0x7002, 0, 0, 2});
    svc::Character rb = party_record("warleader_b", {0x7003, 0, 0, 3});
    svc::Character rb2 = party_record("warmember_b", {0x7004, 0, 0, 4});
    svc::Character rg = party_record("noguild_war", {0x7005, 0, 0, 5});

    ra = test_war_guild_char("warleader_a", {0x7001, 0, 0, 1}, ga_id_str, "War Alpha Makers", 0, {{&ra, 0}, {&rm, 2}}, 2, 100);
    rm = test_war_guild_char("warmember_a", {0x7002, 0, 0, 2}, ga_id_str, "War Alpha Makers", 2, {{&ra, 0}, {&rm, 2}}, 1, 200);
    rb = test_war_guild_char("warleader_b", {0x7003, 0, 0, 3}, gb_id_str, "War Beta Makers", 0, {{&rb, 0}, {&rb2, 2}}, 0, 300);
    rg.level = 25;
    rg.items.push_back(test_war_scroll_item(4, test_war_scroll_guid(400), kTestWarScrollT1));

    CHECK(w.enter(0, ra, identity()) && w.enter(1, rm, identity()) && w.enter(2, rb, identity()) && w.enter(3, rg, identity()),
          "all four test sessions enter with war tables enabled");
    if (!w[0].s || !w[1].s || !w[2].s || !w[3].s) return;

    const std::array<uint32_t, 4> kEmptyGuid{};
    const std::array<uint32_t, 4> ga_guid = w[0].s->guild_id();
    const std::array<uint32_t, 4> gb_guid = w[2].s->guild_id();
    CHECK(ga_guid != kEmptyGuid && gb_guid != kEmptyGuid, "both guild GUIDs loaded");

    // 1. Guildless player activating war scroll: ClientReportGuildError(6), panel NOT opened, scroll NOT consumed
    size_t g3 = w[3].got.size();
    CHECK(test_war_use_scroll(w, 3, 4, test_war_scroll_guid(400)), "guildless player activates war scroll");
    w.settle();
    const auto g3_errs = test_war_errors(test_guild_replies(w, 3, g3));
    const auto g3_pawn = test_war_pawn_calls(w, 3, g3);
    CHECK(g3_errs.size() == 1 && g3_errs[0] == repl::guild_error::kNotInAGuild &&
              test_guild_calls_named(g3_pawn, "ClientOpenGuildWarPanel") == 0 && test_war_has_scroll(w, 3, 4, test_war_scroll_guid(400)),
          "guildless scroll open gets NotInAGuild(6), opens no war panel, and keeps scroll");

    // 2. Member without bDeclareGuildWar (bit 32) activating scroll OR calling ServerDeclareWar: Invalid(29), keeps scroll
    size_t g1 = w[1].got.size();
    CHECK(test_war_use_scroll(w, 1, 4, test_war_scroll_guid(200)), "member without bit 32 activates war scroll");
    w.settle();
    auto g1_errs = test_war_errors(test_guild_replies(w, 1, g1));
    CHECK(g1_errs.size() == 1 && g1_errs[0] == repl::guild_error::kInvalidGuildWarDeclaration &&
              test_guild_calls_named(test_war_pawn_calls(w, 1, g1), "ClientOpenGuildWarPanel") == 0 &&
              test_war_has_scroll(w, 1, 4, test_war_scroll_guid(200)),
          "member without bDeclareGuildWar gets InvalidGuildWarDeclaration(29) on scroll open and keeps scroll");

    g1 = w[1].got.size();
    CHECK(test_war_declare(w, 1, gb_guid), "member without bit 32 sends ServerDeclareWar directly");
    w.settle();
    g1_errs = test_war_errors(test_guild_replies(w, 1, g1));
    CHECK(g1_errs.size() == 1 && g1_errs[0] == repl::guild_error::kInvalidGuildWarDeclaration &&
              test_war_has_scroll(w, 1, 4, test_war_scroll_guid(200)),
          "member without bDeclareGuildWar is blocked on Confirm and keeps scroll");

    // 3. Leader with bit 32 opens panel WITHOUT consuming scroll
    size_t g0 = w[0].got.size();
    CHECK(test_war_use_scroll(w, 0, 4, test_war_scroll_guid(100)), "leader uses Deathmatch scroll");
    w.settle();
    const auto g0_pawn = test_war_pawn_calls(w, 0, g0);
    int64_t opened_war_id = 0;
    for (const repl::RpcCall& c : g0_pawn) {
        if (const auto v = repl::parse_open_guild_war_panel(c)) opened_war_id = *v;
    }
    CHECK(opened_war_id == kTestWarV2 && test_war_has_scroll(w, 0, 4, test_war_scroll_guid(100)),
          "leader scroll activation opens GuildWarPanel(6064634127369637112) without consuming scroll");

    // 4. ServerGetUpdatedGuildsList returns online guilds
    g0 = w[0].got.size();
    CHECK(test_war_get_guilds_list(w, 0), "leader requests updated guilds list");
    w.settle();
    std::vector<repl::GuildNameGuidPair> listed_guilds;
    for (const TestGuildReply& r : test_guild_replies(w, 0, g0)) {
        if (r.name == "ClientGetUpdatedGuildsList" && r.rpc) {
            repl::RpcCall rc;
            rc.rpc = r.rpc;
            rc.params = r.params;
            rc.decoded = true;
            if (const auto parsed = repl::parse_updated_guilds_list(rc)) listed_guilds = *parsed;
        }
    }
    bool saw_alpha = false, saw_beta = false;
    for (const auto& p : listed_guilds) {
        if (p.guild_name == "War Alpha Makers") saw_alpha = true;
        if (p.guild_name == "War Beta Makers") saw_beta = true;
    }
    CHECK(saw_alpha && saw_beta, "ClientGetUpdatedGuildsList lists both Alpha and Beta guilds");

    // 5. Invalid target (unknown guid) & self-declaration fail cleanly without consuming scroll
    g0 = w[0].got.size();
    const std::array<uint32_t, 4> kUnknownGuild{0xdeadbeefu, 1, 2, 3};
    CHECK(test_war_declare(w, 0, kUnknownGuild), "declare war on nonexistent guild");
    w.settle();
    auto g0_errs = test_war_errors(test_guild_replies(w, 0, g0));
    CHECK(g0_errs.size() == 1 && g0_errs[0] == repl::guild_error::kGuildDoesNotExist &&
              test_war_has_scroll(w, 0, 4, test_war_scroll_guid(100)),
          "unknown guild gets GuildDoesNotExist(8) and keeps scroll");

    g0 = w[0].got.size();
    CHECK(test_war_declare(w, 0, ga_guid), "declare war on own guild");
    w.settle();
    g0_errs = test_war_errors(test_guild_replies(w, 0, g0));
    CHECK(g0_errs.size() == 1 && g0_errs[0] == repl::guild_error::kInvalidGuildWarDeclaration &&
              test_war_has_scroll(w, 0, 4, test_war_scroll_guid(100)),
          "self-war gets InvalidGuildWarDeclaration(29) and keeps scroll");

    // 6. Valid declaration against Beta -> consumes scroll (Remove event), populates GuildData + GuildWarData + WarDeclaration toast (Phase 0 unflagged)
    g0 = w[0].got.size();
    g1 = w[1].got.size();
    size_t g2 = w[2].got.size();
    CHECK(test_war_declare(w, 0, gb_guid), "leader confirms declaration against War Beta Makers");
    w.settle();
    const auto decl_ok = test_guild_reply(test_guild_replies(w, 0, g0), "ClientGuildRequestSucceeded");
    CHECK(decl_ok && test_guild_reply_whole(*decl_ok, "RequestType") == kGuildReqDeclareWar,
          "declaration returns ClientGuildRequestSucceeded(DeclareWar)");
    CHECK(test_guild_slot_is_empty(w, 0, 4), "Confirm consumes scroll from backpack slot 4");
    const auto storage_evs = test_guild_storage_events(test_guild_pc_calls(w, 0, g0));
    bool saw_remove_toast = false;
    for (const repl::ItemStorageEvent& ev : storage_evs) {
        if (ev.type == static_cast<uint8_t>(repl::StorageEventType::Remove) && ev.item.record_id == kTestWarScrollDm) {
            saw_remove_toast = true;
        }
    }
    CHECK(saw_remove_toast, "Confirm emits storage removal update for the war scroll");

    const repl::GuildData* a_gd = test_guild_data(*w[0].s);
    const repl::GuildData* b_gd = test_guild_data(*w[2].s);
    CHECK(a_gd && a_gd->war_charges.size() == 1 && a_gd->war_charges[0] == wall_sec && a_gd->wars.size() == 1 &&
              a_gd->wars[0].war.current_phase == 0 && b_gd && b_gd->wars.size() == 1 && b_gd->wars[0].war.current_phase == 0,
          "FGuildData carries 1 spent charge timestamp and Phase 0 war on both Alpha and Beta");

    const auto disp0 = test_war_display(*w[0].s);
    const auto disp2 = test_war_display(*w[2].s);
    CHECK(disp0 && disp0->size() == 1 && (*disp0)[0].current_phase_index == 0 &&
              (*disp0)[0].declaring_org_name == "War Alpha Makers" && (*disp0)[0].target_org_name == "War Beta Makers" &&
              disp2 && disp2->size() == 1 && (*disp2)[0].war_guid == (*disp0)[0].war_guid,
          "GuildWarData FWarDisplayData replicated to both guilds in Phase 0");

    const auto has_toast_type = [&](size_t who, size_t from, repl::WarToastType want) {
        for (const repl::RpcCall& c : test_guild_pc_calls(w, who, from)) {
            if (const auto t = repl::parse_show_war_toast(c)) {
                if (t->toast_type == want) return true;
            }
        }
        return false;
    };
    CHECK(has_toast_type(0, g0, repl::WarToastType::WarDeclaration) &&
              has_toast_type(1, g1, repl::WarToastType::WarDeclaration) &&
              has_toast_type(2, g2, repl::WarToastType::WarDeclaration),
          "online members of both guilds receive ClientShowWarToast(WarDeclaration)");
    CHECK(!test_war_own_has_alignment(w, 0, kTestWarInstigator) && !test_war_own_has_alignment(w, 2, kTestWarRecipient),
          "Phase 0 preparation has NO GuildWarInstigator/Recipient alignments attached");

    // 7. Duplicate active war between same guild pair is rejected and preserves second scroll in slot 5
    g0 = w[0].got.size();
    CHECK(test_war_declare(w, 0, gb_guid), "duplicate declaration against War Beta Makers");
    w.settle();
    g0_errs = test_war_errors(test_guild_replies(w, 0, g0));
    CHECK(g0_errs.size() == 1 && g0_errs[0] == repl::guild_error::kInvalidGuildWarDeclaration &&
              test_war_has_scroll(w, 0, 5, test_war_scroll_guid(101)),
          "duplicate active war between same guild pair is rejected and preserves second scroll");

    // 8. ServerGetActiveWars(1) -> ClientReceiveActiveWars returns active guild war
    g2 = w[2].got.size();
    CHECK(test_war_get_active_wars(w, 2, 1), "Beta leader queries ServerGetActiveWars(Guild)");
    w.settle();
    std::optional<std::pair<std::vector<repl::WarDisplayEntry>, uint8_t>> got_wars;
    for (const repl::RpcCall& c : test_war_pawn_calls(w, 2, g2)) {
        if (const auto parsed = repl::parse_receive_active_wars(c)) got_wars = *parsed;
    }
    CHECK(got_wars && got_wars->second == 1 && got_wars->first.size() == 1 &&
              got_wars->first[0].declaring_org_name == "War Alpha Makers",
          "ClientReceiveActiveWars returns active guild war");

    // 9. Advance +300s -> Phase 0->1 tick updates phase, emits PhaseProgression toast, pushes alignments to self & observers
    const std::array<uint32_t, 4> war_guid_words = a_gd ? std::array<uint32_t, 4>{a_gd->wars[0].war.war_guid.a, a_gd->wars[0].war.war_guid.b,
                                                                                  a_gd->wars[0].war.war_guid.c, a_gd->wars[0].war.war_guid.d}
                                                        : std::array<uint32_t, 4>{};
    g0 = w[0].got.size();
    g2 = w[2].got.size();
    wall_sec += 300;
    w.settle();
    const repl::GuildData* a_p1 = test_guild_data(*w[0].s);
    CHECK(a_p1 && a_p1->wars.size() == 1 && a_p1->wars[0].war.current_phase == 1,
          "after 300s Phase 0 transitions to Phase 1 (Deathmatch active)");
    CHECK(has_toast_type(0, g0, repl::WarToastType::PhaseProgression) &&
              has_toast_type(2, g2, repl::WarToastType::PhaseProgression),
          "both guilds receive ClientShowWarToast(PhaseProgression)");
    CHECK(test_war_own_has_alignment(w, 0, kTestWarInstigator, &war_guid_words) &&
              test_war_own_has_alignment(w, 1, kTestWarInstigator, &war_guid_words) &&
              test_war_own_has_alignment(w, 2, kTestWarRecipient, &war_guid_words),
          "Phase 1 attaches GuildWarInstigator{WarGuid} to Alpha and GuildWarRecipient{WarGuid} to Beta");
    CHECK(test_war_shown_has_alignment(w, 0, kTestWarInstigator) && test_war_shown_has_alignment(w, 2, kTestWarRecipient),
          "Phase 1 propagates GuildWar* alignments to observer pawns in world registry");

    // 10. Login sync when joining into a guild already at war -> bShouldSendOrgsAtWarWithToast, login toast, and Recipient alignment
    rb2 = test_war_guild_char("warmember_b", {0x7004, 0, 0, 4}, gb_id_str, "War Beta Makers", 2, {{&rb, 0}, {&rb2, 2}}, 0, 500);
    CHECK(w.enter(4, rb2, identity()), "Beta member logs in mid-war");
    if (w[4].s) {
        CHECK(w[4].s->bootstrap().setup().orgs_at_war_toast,
              "login sets BaseCharacterInfo.bShouldSendOrgsAtWarWithToast when guild is at war");
        bool got_login_toast = false;
        for (const repl::RpcCall& c : test_guild_pc_calls(w, 4, 0)) {
            if (const auto wt = repl::parse_player_at_war_toast_on_login(c)) {
                if (*wt == 1) got_login_toast = true;
            }
        }
        CHECK(got_login_toast && test_war_own_has_alignment(w, 4, kTestWarRecipient, &war_guid_words),
              "login emits ClientSendPlayerAtWarToastOnLogin(Guild=1) and attaches GuildWarRecipient alignment");
    }

    // 11. Leaving / kicking immediately strips GuildWar* alignments on self + observer and clears GuildWarData
    CHECK(test_guild_leave(w, 1), "Alpha member leaves guild mid-war");
    w.settle();
    const auto disp1_after = test_war_display(*w[1].s);
    CHECK(!test_war_own_has_alignment(w, 1, kTestWarInstigator) && !test_war_shown_has_alignment(w, 1, kTestWarInstigator) &&
              disp1_after && disp1_after->empty(),
          "leaving guild mid-war immediately strips GuildWar* alignment on self+observers and clears GuildWarData");

    // Cleanup all test guilds cleanly
    CHECK(test_guild_disband(w, 0), "Alpha disbands cleanly");
    w.settle();
    CHECK(test_guild_disband(w, 2), "Beta disbands cleanly");
    w.settle();
}
AOC_REGISTER_TEST(test_guild_war_scroll_permissions_and_lifecycle);

static void test_guild_war_limits_charges_recovery_and_disband() {
    std::printf("guild wars: max 3 concurrent wars, max 3 charges with 86400s rolling recovery, and opposing disband ends war\n");
    std::fflush(stdout);
    TestGuildSink sink;
    PartyWorld w(war_fixture_db().string());
    w.fx.world->set_position_sink(&sink);
    int64_t wall_sec = 1'771'600'000ll;
    w.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct WallGuard {
        PlayerWorld* world;
        ~WallGuard() {
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } wall_guard{w.fx.world.get()};

    const std::string gd_id = test_war_guild_id(10);
    const std::string g1_id = test_war_guild_id(11);
    const std::string g2_id = test_war_guild_id(12);
    const std::string g3_id = test_war_guild_id(13);
    const std::string g4_id = test_war_guild_id(14);

    svc::Character cd = party_record("declarer_lead", {0x7100, 0, 0, 1});
    svc::Character c1 = party_record("opp1_lead", {0x7101, 0, 0, 1});
    svc::Character c2 = party_record("opp2_lead", {0x7102, 0, 0, 1});
    svc::Character c3 = party_record("opp3_lead", {0x7103, 0, 0, 1});
    svc::Character c4 = party_record("opp4_lead", {0x7104, 0, 0, 1});

    cd = test_war_guild_char("declarer_lead", {0x7100, 0, 0, 1}, gd_id, "War Declarer Guild", 0, {{&cd, 0}}, 5, 1000);
    c1 = test_war_guild_char("opp1_lead", {0x7101, 0, 0, 1}, g1_id, "War Opp One", 0, {{&c1, 0}}, 0, 1100);
    c2 = test_war_guild_char("opp2_lead", {0x7102, 0, 0, 1}, g2_id, "War Opp Two", 0, {{&c2, 0}}, 0, 1200);
    c3 = test_war_guild_char("opp3_lead", {0x7103, 0, 0, 1}, g3_id, "War Opp Three", 0, {{&c3, 0}}, 0, 1300);
    c4 = test_war_guild_char("opp4_lead", {0x7104, 0, 0, 1}, g4_id, "War Opp Four", 0, {{&c4, 0}}, 0, 1400);

    CHECK(w.enter(0, cd, identity()) && w.enter(1, c1, identity()) && w.enter(2, c2, identity()) &&
              w.enter(3, c3, identity()) && w.enter(4, c4, identity()),
          "all five guild leaders enter");
    if (!w[0].s || !w[1].s || !w[2].s || !w[3].s || !w[4].s) return;

    const std::array<uint32_t, 4> opp1 = w[1].s->guild_id();
    const std::array<uint32_t, 4> opp2 = w[2].s->guild_id();
    const std::array<uint32_t, 4> opp3 = w[3].s->guild_id();
    const std::array<uint32_t, 4> opp4 = w[4].s->guild_id();

    // Declare 3 concurrent wars spaced 10s apart
    CHECK(test_war_declare(w, 0, opp1), "declare war 1");
    w.settle();
    wall_sec += 10;
    CHECK(test_war_declare(w, 0, opp2), "declare war 2");
    w.settle();
    wall_sec += 10;
    CHECK(test_war_declare(w, 0, opp3), "declare war 3");
    w.settle();

    const repl::GuildData* gd_3 = test_guild_data(*w[0].s);
    CHECK(gd_3 && gd_3->wars.size() == 3 && gd_3->war_charges.size() == 3,
          "declaring guild holds 3 active wars and 3 cooldown charges");

    // 4th declaration hits max concurrent active wars (3) first
    size_t g0 = w[0].got.size();
    CHECK(test_war_declare(w, 0, opp4), "4th declaration attempted at active cap");
    w.settle();
    auto errs = test_war_errors(test_guild_replies(w, 0, g0));
    CHECK(errs.size() == 1 && errs[0] == repl::guild_error::kInvalidGuildWarDeclaration &&
              test_war_has_scroll(w, 0, 7, test_war_scroll_guid(1003)),
          "max 3 concurrent active wars blocks 4th war with InvalidGuildWarDeclaration(29) and keeps scroll");

    // Disbanding Opp One drops active wars to 2 and updates Declarer's war list immediately
    CHECK(test_guild_disband(w, 1), "Opp One disbands");
    w.settle();
    const repl::GuildData* gd_2 = test_guild_data(*w[0].s);
    CHECK(gd_2 && gd_2->wars.size() == 2, "opposing guild disband immediately closes its war (2 active left)");

    // Now Declarer has 2 active wars (< 3) but 0/3 charges remaining -> blocked by cooldown (23)
    wall_sec += 100;
    g0 = w[0].got.size();
    CHECK(test_war_declare(w, 0, opp4), "declaration with 0 charges attempted");
    w.settle();
    errs = test_war_errors(test_guild_replies(w, 0, g0));
    CHECK(errs.size() == 1 && errs[0] == repl::guild_error::kDeclaringOrgOnCooldown &&
              test_war_has_scroll(w, 0, 7, test_war_scroll_guid(1003)),
          "exhausted 3 war charges blocks declaration with DeclaringOrgOnCooldown(23) and keeps scroll");

    // Advance 86400s -> expired charges prune cleanly AND prior 2h wars reach duration limit; 4th declaration succeeds
    wall_sec += 86400;
    g0 = w[0].got.size();
    CHECK(test_war_declare(w, 0, opp4), "declaration after 86400s recovery attempted");
    w.settle();
    const auto recovered_ok = test_guild_reply(test_guild_replies(w, 0, g0), "ClientGuildRequestSucceeded");
    const repl::GuildData* gd_final = test_guild_data(*w[0].s);
    CHECK(recovered_ok && test_guild_reply_whole(*recovered_ok, "RequestType") == kGuildReqDeclareWar &&
              gd_final && gd_final->wars.size() == 1 && gd_final->war_charges.size() == 1 &&
              test_guild_slot_is_empty(w, 0, 7),
          "after 86400s charge recovery, 4th war declaration succeeds and consumes scroll");

    // Cleanup all remaining guilds cleanly
    CHECK(test_guild_disband(w, 0) && test_guild_disband(w, 2) && test_guild_disband(w, 3) && test_guild_disband(w, 4),
          "all remaining test guilds disband cleanly");
    w.settle();
}
AOC_REGISTER_TEST(test_guild_war_limits_charges_recovery_and_disband);

static size_t test_war_alignment_entry_count(const PartyWorld& w, size_t who, uint64_t key, size_t& out_guid_count) {
    out_guid_count = 0;
    if (!w.p[who].s) return 0;
    size_t entries = 0;
    for (const repl::Subobject& sub : w.p[who].s->bootstrap().pawn().subobjects) {
        if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UAlignmentComponent") continue;
        const repl::AlignmentContainer* c = test_war_alignment_container(sub.obj);
        if (!c) continue;
        for (const repl::AlignmentContainer::Instance& inst : c->instances) {
            if (inst.key == key) {
                ++entries;
                out_guid_count += inst.guids.size();
            }
        }
    }
    return entries;
}

static bool test_war_own_container_fits(const PartyWorld& w, size_t who) {
    if (!w.p[who].s) return false;
    for (const repl::Subobject& sub : w.p[who].s->bootstrap().pawn().subobjects) {
        if (!sub.obj.schema || std::string(sub.obj.schema->name) != "UAlignmentComponent") continue;
        const repl::AlignmentContainer* c = test_war_alignment_container(sub.obj);
        return c && repl::struct_accepts("FAlignmentContainer", repl::Value(*c));
    }
    return false;
}

static void test_guild_war_multi_war_alignments_relog_and_target_cap() {
    std::printf("guild wars: >=2 multi-war alignments (2 instigator + 1 recipient), relog, target 3-war cap, and gm_guild disband cleanup\n");
    std::fflush(stdout);
    TestGuildSink sink;
    PartyWorld w(war_fixture_db().string());
    w.fx.world->set_position_sink(&sink);
    int64_t wall_sec = 1'771'700'000ll;
    w.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct WallGuard {
        PlayerWorld* world;
        ~WallGuard() {
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } wall_guard{w.fx.world.get()};

    const std::string ga_id = test_war_guild_id(20);
    const std::string gb_id = test_war_guild_id(21);
    const std::string gc_id = test_war_guild_id(22);
    const std::string gd_id = test_war_guild_id(23);
    const std::string ge_id = test_war_guild_id(24);
    const std::string gf_id = test_war_guild_id(25);

    svc::Character ra = party_record("multia_lead", {0x7200, 0, 0, 1});
    svc::Character ra2 = party_record("multia_mem", {0x7201, 0, 0, 2});
    svc::Character rb = party_record("multib_lead", {0x7202, 0, 0, 3});
    svc::Character rc = party_record("multic_lead", {0x7203, 0, 0, 4});
    svc::Character rd = party_record("multid_lead", {0x7204, 0, 0, 5});
    svc::Character re = party_record("multie_lead", {0x7205, 0, 0, 6});
    svc::Character rf = party_record("multif_lead", {0x7206, 0, 0, 7});
    svc::Character rz2 = party_record("multiz_mem", {0x7207, 0, 0, 8});

    ra = test_war_guild_char("multia_lead", {0x7200, 0, 0, 1}, ga_id, "War Multi Alpha", 0, {{&ra, 0}, {&ra2, 2}}, 3, 2000);
    ra2 = test_war_guild_char("multia_mem", {0x7201, 0, 0, 2}, ga_id, "War Multi Alpha", 2, {{&ra, 0}, {&ra2, 2}}, 0, 2100);
    rb = test_war_guild_char("multib_lead", {0x7202, 0, 0, 3}, gb_id, "War Multi Beta", 0, {{&rb, 0}}, 2, 2200);
    rc = test_war_guild_char("multic_lead", {0x7203, 0, 0, 4}, gc_id, "War Multi Gamma", 0, {{&rc, 0}}, 2, 2300);
    rd = test_war_guild_char("multid_lead", {0x7204, 0, 0, 5}, gd_id, "War Multi Delta", 0, {{&rd, 0}}, 2, 2400);
    re = test_war_guild_char("multie_lead", {0x7205, 0, 0, 6}, ge_id, "War Multi Epsilon", 0, {{&re, 0}}, 3, 2500);
    rf = test_war_guild_char("multif_lead", {0x7206, 0, 0, 7}, gf_id, "War Multi Zeta", 0, {{&rf, 0}, {&rz2, 2}}, 2, 2600);
    rz2 = test_war_guild_char("multiz_mem", {0x7207, 0, 0, 8}, gf_id, "War Multi Zeta", 2, {{&rf, 0}, {&rz2, 2}}, 0, 2700);

    CHECK(w.enter(0, ra, identity()) && w.enter(1, rb, identity()) && w.enter(2, rc, identity()) &&
              w.enter(3, rd, identity()) && w.enter(4, re, identity()) && w.enter(5, rf, identity()),
          "all six guild leaders enter");
    if (!w[0].s || !w[1].s || !w[2].s || !w[3].s || !w[4].s || !w[5].s) return;

    const auto ga_guid = w[0].s->guild_id();
    const auto gb_guid = w[1].s->guild_id();
    const auto gc_guid = w[2].s->guild_id();
    const auto ge_guid = w[4].s->guild_id();

    // Alpha has 2 instigator wars (Alpha->Beta, Alpha->Gamma) + 1 recipient war (Delta->Alpha) = 3 active wars
    CHECK(test_war_declare(w, 0, gb_guid), "Alpha declares war 1 vs Beta");
    w.settle();
    CHECK(test_war_declare(w, 0, gc_guid), "Alpha declares war 2 vs Gamma");
    w.settle();
    CHECK(test_war_declare(w, 3, ga_guid), "Delta declares war 3 vs Alpha");
    w.settle();

    // Advance +300s -> all 3 wars transition to Phase 1 simultaneously!
    wall_sec += 300;
    w.settle();

    size_t inst_guids = 0, rec_guids = 0;
    CHECK(test_war_own_container_fits(w, 0) &&
              test_war_alignment_entry_count(w, 0, kTestWarInstigator, inst_guids) == 1 && inst_guids == 2 &&
              test_war_alignment_entry_count(w, 0, kTestWarRecipient, rec_guids) == 1 && rec_guids == 1 &&
              test_war_shown_has_alignment(w, 0, kTestWarInstigator) && test_war_shown_has_alignment(w, 0, kTestWarRecipient),
          "Phase 1 live refresh groups 2 Instigator GUIDs + 1 Recipient GUID cleanly into valid unique AlignmentContainer keys");

    // Target-at-3-war-cap: Epsilon attempts to declare on Alpha (already at 3 active wars) -> refused, scroll preserved!
    size_t g4 = w[4].got.size();
    CHECK(test_war_declare(w, 4, ga_guid), "Epsilon attempts declaration against Alpha at 3-war cap");
    w.settle();
    const auto g4_replies = test_guild_replies(w, 4, g4);
    const auto g4_errs = test_war_errors(g4_replies);
    const auto g4_fail = test_guild_reply(g4_replies, "ClientGuildRequestFailed");
    CHECK(g4_errs.size() == 1 && g4_errs[0] == repl::guild_error::kInvalidGuildWarDeclaration &&
              g4_fail && test_guild_reply_text(*g4_fail, "Message") == "Target guild has reached the maximum number of active wars." &&
              test_war_has_scroll(w, 4, 4, test_war_scroll_guid(2500)),
          "target at 3-war cap is refused with exact message and preserves declarer scroll");

    // Relogging member ra2 enters into Alpha while all 3 wars are Phase 1 active -> receives all 3 war GUIDs cleanly in valid container + toast
    CHECK(w.enter(6, ra2, identity()), "Alpha member logs into guild with 3 simultaneous active wars");
    if (w[6].s) {
        size_t r_inst = 0, r_rec = 0;
        CHECK(test_war_own_container_fits(w, 6) &&
                  test_war_alignment_entry_count(w, 6, kTestWarInstigator, r_inst) == 1 && r_inst == 2 &&
                  test_war_alignment_entry_count(w, 6, kTestWarRecipient, r_rec) == 1 && r_rec == 1,
              "relogging member receives all 3 war GUIDs grouped into 1 Instigator (2 GUIDs) + 1 Recipient (1 GUID)");
        bool got_login_toast = false;
        for (const repl::RpcCall& c : test_guild_pc_calls(w, 6, 0)) {
            if (const auto wt = repl::parse_player_at_war_toast_on_login(c)) {
                if (*wt == 1) got_login_toast = true;
            }
        }
        CHECK(w[6].s->bootstrap().setup().orgs_at_war_toast && got_login_toast,
              "relogging member gets bShouldSendOrgsAtWarWithToast and ClientSendPlayerAtWarToastOnLogin(1)");
    }

    // gm_guild("join") disbanding emptied Delta immediately closes Delta->Alpha war and strips Alpha's Recipient alignment
    const auto moved = w[3].s->gm_guild(w[3].conn, "join", "War Move Target", "leader", w.t, "war-test");
    CHECK(moved.ok, "Delta's sole leader moves to new guild via gm_guild(join)");
    w.settle();
    const repl::GuildData* alpha_after_gm = test_guild_data(*w[0].s);
    size_t after_inst = 0, after_rec = 0;
    CHECK(alpha_after_gm && alpha_after_gm->wars.size() == 2 &&
              test_war_alignment_entry_count(w, 0, kTestWarInstigator, after_inst) == 1 && after_inst == 2 &&
              test_war_alignment_entry_count(w, 0, kTestWarRecipient, after_rec) == 0 && after_rec == 0 &&
              !test_war_shown_has_alignment(w, 0, kTestWarRecipient),
          "gm_guild(join) emptying Delta immediately ends Delta->Alpha war and removes Recipient alignment from Alpha");

    // Declare Epsilon->Zeta, advance +8000s WITHOUT ticking first, and verify rz2 login init_guild ticks expiry BEFORE setting login toast/display
    const auto gz_guid = w[5].s->guild_id();
    CHECK(test_war_declare(w, 4, gz_guid), "Epsilon declares war on Zeta before expiry login check");
    w.settle();
    wall_sec += 8000;
    CHECK(w.enter(7, rz2, identity()), "Zeta member logs in after war duration elapsed");
    if (w[7].s) {
        bool stale_login_toast = false;
        for (const repl::RpcCall& c : test_guild_pc_calls(w, 7, 0)) {
            if (repl::parse_player_at_war_toast_on_login(c).has_value()) stale_login_toast = true;
        }
        const auto rz2_disp = test_war_display(*w[7].s);
        CHECK(!w[7].s->bootstrap().setup().orgs_at_war_toast && !stale_login_toast && rz2_disp && rz2_disp->empty(),
              "init_guild ticks war expiry before populating wire or login at-war toast");
    }
    (void)ge_guid;

    // Clean up all guilds
    CHECK(test_guild_disband(w, 0) && test_guild_disband(w, 1) && test_guild_disband(w, 2) &&
              test_guild_disband(w, 3) && test_guild_disband(w, 4) && test_guild_disband(w, 5),
          "all test guilds in multi-war test disband cleanly");
    w.settle();
}
AOC_REGISTER_TEST(test_guild_war_multi_war_alignments_relog_and_target_cap);
