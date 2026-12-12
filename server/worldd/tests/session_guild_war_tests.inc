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

namespace {

struct FakeWarDbSink final : TestGuildSink {
    mutable std::mutex                          mu;
    svc::CallStatus                             declare_status = svc::CallStatus::Ok;
    svc::DeclareGuildWarRefusal                 declare_refusal = svc::DeclareGuildWarRefusal::None;
    std::string                                 declare_reason;
    std::chrono::milliseconds                   delay_declare{0};
    svc::ListGuildWarsResult                    initial_list;
    std::vector<svc::DeclareGuildWarRequest>    declares;
    std::vector<svc::UpdateGuildWarStateRequest> state_updates;
    std::vector<svc::FlushGuildWarStatsRequest> stats_flushes;
    std::vector<svc::FinishGuildWarRequest>     finishes;
    std::vector<svc::CrateBagsSnapshot>         inv_saves;
    std::vector<svc::Mail>                      reply_mails;
    std::chrono::milliseconds                   delay_claim{0};
    size_t                                      mail_claims = 0;

    FakeWarDbSink() {
        initial_list.status = svc::CallStatus::Ok;
    }

    bool keeps_guild_wars() const override { return true; }

    svc::MailsResult load_mails(const std::string&) override {
        std::lock_guard<std::mutex> lock(mu);
        svc::MailsResult r;
        r.status = svc::CallStatus::Ok;
        r.mails = reply_mails;
        return r;
    }

    svc::MailClaimResult claim_mail_items(const std::string&, const std::vector<svc::MailClaim>&,
                                          std::vector<svc::InventoryItem>, std::vector<svc::WalletEntry>,
                                          std::vector<svc::ProcessingJob>, std::vector<int64_t>,
                                          std::vector<svc::WarehouseItem>) override {
        std::chrono::milliseconds d{0};
        {
            std::lock_guard<std::mutex> lock(mu);
            ++mail_claims;
            d = delay_claim;
        }
        if (d.count() > 0) std::this_thread::sleep_for(d);
        svc::MailClaimResult r;
        r.status = svc::CallStatus::Ok;
        r.claimed = 1;
        return r;
    }

    using TestGuildSink::save_inventory;
    void save_inventory(const std::string&, std::vector<svc::InventoryItem> items, std::vector<svc::WalletEntry> wallet,
                        std::vector<svc::ProcessingJob> jobs, std::vector<int64_t> recipes,
                        std::vector<svc::WarehouseItem> warehouse, std::vector<svc::SavedEffect> effects) override {
        std::lock_guard<std::mutex> lock(mu);
        inv_saves.push_back({std::move(items), std::move(wallet), std::move(jobs), std::move(recipes), std::move(warehouse), std::move(effects), true});
    }

    svc::DeclareGuildWarResult declare_guild_war_now(const svc::DeclareGuildWarRequest& request) override {
        std::chrono::milliseconds delay{0};
        svc::DeclareGuildWarResult out;
        {
            std::lock_guard<std::mutex> lock(mu);
            declares.push_back(request);
            delay = delay_declare;
            out.status = declare_status;
            out.refusal = declare_refusal;
            out.reason = declare_reason;
            if (out.status == svc::CallStatus::Ok) out.war = request.war;
        }
        if (delay.count() > 0) std::this_thread::sleep_for(delay);
        return out;
    }

    svc::UpdateGuildWarStateResult update_guild_war_state_now(const svc::UpdateGuildWarStateRequest& request) override {
        std::lock_guard<std::mutex> lock(mu);
        state_updates.push_back(request);
        svc::UpdateGuildWarStateResult r;
        r.status = svc::CallStatus::Ok;
        r.updated = true;
        return r;
    }

    svc::FlushGuildWarStatsResult flush_guild_war_stats_now(const svc::FlushGuildWarStatsRequest& request) override {
        std::lock_guard<std::mutex> lock(mu);
        stats_flushes.push_back(request);
        svc::FlushGuildWarStatsResult r;
        r.status = svc::CallStatus::Ok;
        r.updated = true;
        return r;
    }

    svc::FinishGuildWarResult finish_guild_war_now(const svc::FinishGuildWarRequest& request) override {
        std::lock_guard<std::mutex> lock(mu);
        finishes.push_back(request);
        svc::FinishGuildWarResult r;
        r.status = svc::CallStatus::Ok;
        r.transitioned = true;
        r.war.war_guid = request.war_guid;
        r.war.end_reason = request.end_reason;
        r.war.date_ended_ms = request.date_ended_ms;
        r.war.surrendering_guild_id = request.surrendering_guild_id;
        return r;
    }

    svc::ListGuildWarsResult list_guild_wars(int64_t, int64_t, const std::string&, bool) override {
        std::lock_guard<std::mutex> lock(mu);
        return initial_list;
    }

    size_t finish_count() const {
        std::lock_guard<std::mutex> lock(mu);
        return finishes.size();
    }
    size_t declare_count() const {
        std::lock_guard<std::mutex> lock(mu);
        return declares.size();
    }
};

static bool test_war_surrender_rpc(PartyWorld& w, size_t who, uint8_t war_type, const std::array<uint32_t, 4>& war_guid) {
    if (!w[who].s) return false;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSurrenderWar");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "WarType", repl::Value::u64(war_type)) ||
        !test_guild_put_words(*rpc, params, "WarGuid", war_guid)) {
        return false;
    }
    const BunchWriter bw = client_rpc(pc, "ServerSurrenderWar", params);
    if (bw.bit_pos() == 0) return false;
    w.client_sends(w[who], {w[who].client.actor(w[who].s->channel_of(bs::Role::PlayerController), bw, true)});
    return true;
}

static bool test_war_send_chat(PartyWorld& w, size_t who, const std::string& quote) {
    if (!w[who].s) return false;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("SendChatMessage");
    repl::RpcParams params;
    bool ok = rpc != nullptr;
    auto put = [&](const char* path, repl::Value v) {
        if (ok) ok = repl::set_rpc_param(*rpc, params, path, std::move(v));
    };
    put("ChatData.m_bIsSelf", repl::Value::boolean(false));
    put("ChatData.SubjectName", repl::Value::str(w[who].s->name()));
    put("ChatData.Subject", repl::Value(repl::NameValue::hardcoded_name(0)));
    put("ChatData.TargetName", repl::Value::str(std::string()));
    put("ChatData.TargetGender", repl::Value::u64(0));
    put("ChatData.Target", repl::Value(repl::NameValue::hardcoded_name(0)));
    put("ChatData.Verb2nd", repl::Value(repl::TextValue{}));
    put("ChatData.Verb3rd", repl::Value(repl::TextValue{}));
    put("ChatData.Quote", repl::Value::str(quote));
    put("ChatData.Language", repl::Value(repl::NameValue::hardcoded_name(0)));
    put("ChatData.bCanLanguageBeUnderstood", repl::Value::boolean(true));
    put("ChatData.ChatCategory", repl::Value::u64(1));
    put("ChatData.DistanceSquared", repl::Value::f32(0.0f));
    put("ChatData.bSentFromGM", repl::Value::boolean(false));
    put("ChatData.LocationX", repl::Value::f32(0.0f));
    put("ChatData.LocationY", repl::Value::f32(0.0f));
    put("ChatData.EmblemDecorators", repl::Value::str(std::string()));
    put("ChatData.ItemAssociatedData", repl::Value(repl::ItemInstance{}));
    if (!ok) return false;
    const BunchWriter bw = client_rpc(pc, "SendChatMessage", params);
    if (bw.bit_pos() == 0) return false;
    w.client_sends(w[who], {w[who].client.actor(w[who].s->channel_of(bs::Role::PlayerController), bw, true)});
    return true;
}

static bool test_war_send_play_emote(PartyWorld& w, size_t who, const std::string& emote_name) {
    if (!w[who].s) return false;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerPlayEmote");
    repl::RpcParams params;
    if (!rpc || !repl::set_rpc_param(*rpc, params, "EmoteName", repl::Value::str(emote_name))) return false;
    const BunchWriter bw = client_rpc(pc, "ServerPlayEmote", params);
    if (bw.bit_pos() == 0) return false;
    w.client_sends(w[who], {w[who].client.actor(w[who].s->channel_of(bs::Role::PlayerController), bw, true)});
    return true;
}

static std::vector<repl::NotifyWarEndData> test_war_end_notifications(const PartyWorld& w, size_t who, size_t from) {
    std::vector<repl::NotifyWarEndData> out;
    for (const repl::RpcCall& c : test_war_pawn_calls(w, who, from)) {
        if (const auto parsed = repl::parse_notify_war_end(c)) out.push_back(*parsed);
    }
    return out;
}

static std::vector<std::string> test_war_chat_texts(const PartyWorld& w, size_t who, size_t from) {
    std::vector<std::string> out;
    for (const repl::RpcCall& c : test_guild_pc_calls(w, who, from)) {
        if (!c.decoded || !c.rpc || std::string(c.rpc->name) != "ClientReceiveChatMessages") continue;
        const repl::Value* msgs = repl::rpcf::value_of(*c.rpc, c.params, "Messages");
        const auto* list = msgs ? msgs->get_if<repl::ArrayValue>() : nullptr;
        if (!list) continue;
        for (const repl::ElementState& e : list->elements) {
            const repl::Value* msg = repl::rpcf::element_value(e, 1);
            if (const auto* s = msg ? msg->get_if<std::string>() : nullptr) out.push_back(*s);
        }
    }
    return out;
}

static bool test_war_guid_eq(const repl::GuidValue& g, const std::array<uint32_t, 4>& w) {
    return g.a == w[0] && g.b == w[1] && g.c == w[2] && g.d == w[3];
}

template <typename Pred>
static void wait_war_until(PartyWorld& w, Pred&& pred) {
    for (int i = 0; i < 200 && !pred(); ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
        w.step();
        w.fx.world->tick_world(world_time_at(w.t));
    }
    w.settle();
}

}  // namespace

static void test_guild_war_persistence_async_declare_relog_and_boot_hydrate() {
    std::printf("guild wars: async Postgres declare/refusal rollback, disconnect barrier, and boot hydration\n");
    std::fflush(stdout);
    FakeWarDbSink sink;
    PartyWorld w(war_fixture_db().string());
    w.fx.world->set_position_sink(&sink);
    int64_t wall_sec = 1'771'700'000ll;
    w.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct Guard {
        PlayerWorld* world;
        ~Guard() {
            world->set_position_sink(nullptr);
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } guard{w.fx.world.get()};

    const std::string ga_id_str = test_war_guild_id(20);
    const std::string gb_id_str = test_war_guild_id(21);
    const std::string gc_id_str = test_war_guild_id(22);
    svc::Character ra = party_record("db_war_alpha", {0x8101, 0, 0, 1});
    svc::Character rb = party_record("db_war_beta", {0x8102, 0, 0, 2});
    svc::Character rc = party_record("db_war_gamma", {0x8103, 0, 0, 3});
    ra = test_war_guild_char("db_war_alpha", {0x8101, 0, 0, 1}, ga_id_str, "War DB Alpha", 0, {{&ra, 0}}, 3, 5000);
    rb = test_war_guild_char("db_war_beta", {0x8102, 0, 0, 2}, gb_id_str, "War DB Beta", 0, {{&rb, 0}}, 1, 5100);
    rc = test_war_guild_char("db_war_gamma", {0x8103, 0, 0, 3}, gc_id_str, "War DB Gamma", 0, {{&rc, 0}}, 1, 5200);

    CHECK(w.enter(0, ra, identity()) && w.enter(1, rb, identity()) && w.enter(2, rc, identity()),
          "all three DB-backed war sessions enter");
    if (!w[0].s || !w[1].s || !w[2].s) return;
    const auto ga_guid = w[0].s->guild_id();
    const auto gb_guid = w[1].s->guild_id();
    const auto gc_guid = w[2].s->guild_id();

    // 1. Async refusal rolls back declarer cleanly without consuming scroll or creating war
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        sink.declare_status = svc::CallStatus::Refused;
        sink.declare_refusal = svc::DeclareGuildWarRefusal::ChargesExhausted;
        sink.declare_reason = "declaration charges exhausted";
        sink.delay_declare = std::chrono::milliseconds(20);
    }
    const size_t g0_ref = w[0].got.size();
    CHECK(test_war_declare(w, 0, gb_guid), "send ServerDeclareWar expecting async DB refusal");
    CHECK(w[0].s->guild_war_declare_pending() && w[0].s->bags_commit_pending() &&
              test_war_has_scroll(w, 0, 4, test_war_scroll_guid(5000)),
          "in-flight async declare locks bags_commit_pending and leaves scroll intact until DB answer");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    const auto errs_ref = test_war_errors(test_guild_replies(w, 0, g0_ref));
    CHECK(errs_ref.size() == 1 && errs_ref[0] == repl::guild_error::kDeclaringOrgOnCooldown &&
              test_war_has_scroll(w, 0, 4, test_war_scroll_guid(5000)) &&
              !w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid),
          "async DB ChargesExhausted sends cooldown guild error, keeps scroll, and creates no war");

    // 2. Async success consumes scroll in post-scroll DB snapshot & opens Phase 0 war across both guilds
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        sink.declare_status = svc::CallStatus::Ok;
        sink.declare_refusal = svc::DeclareGuildWarRefusal::None;
        sink.declare_reason.clear();
        sink.delay_declare = std::chrono::milliseconds(30);
    }
    const size_t g0_ok = w[0].got.size();
    CHECK(test_war_declare(w, 0, gb_guid), "send ServerDeclareWar expecting async DB commit");
    // Second declare while first commit is in flight is rejected immediately by bags_commit_pending()
    const size_t g0_dup = w[0].got.size();
    CHECK(test_war_declare(w, 0, gc_guid), "concurrent second ServerDeclareWar while in-flight is rejected");
    w.step();
    CHECK(test_war_errors(test_guild_replies(w, 0, g0_dup)).size() == 1,
          "concurrent declare while committing bags is refused immediately");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    CHECK(test_guild_slot_is_empty(w, 0, 4) && !w[0].s->inventory_dirty() &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid) &&
              test_war_display(*w[0].s)->size() == 1 && test_war_display(*w[1].s)->size() == 1 &&
              test_guild_data(*w[0].s)->war_charges.size() == 1,
          "async DB Ok removes scroll, clears inventory_dirty_, installs Phase 0 war on both guilds, and records 1 charge");
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        CHECK(sink.declares.size() == 2 && sink.declares.back().update_inventory &&
                  sink.declares.back().bags.items.size() + 1 == ra.items.size(),
              "DeclareGuildWar sent post-scroll bags snapshot cleanly to character service");
    }
    (void)g0_ok;

    // 3. Disconnect mid-Declare defers final stale hand_over_inventory, holds character_writes_pending, and commits war cleanly
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        sink.delay_declare = std::chrono::milliseconds(50);
        sink.inv_saves.clear();
    }
    CHECK(test_war_declare(w, 0, gc_guid), "declare second war Alpha->Gamma before abrupt disconnect");
    CHECK(w[0].s->guild_war_declare_pending() && w.fx.world->character_writes_pending(ra.id),
          "in-flight war declare blocks re-login via character_writes_pending");
    w[0].s->finish("abrupt disconnect mid-declare");
    w[0].s.reset();
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        CHECK(sink.inv_saves.empty(), "finish() mid-declare did NOT flush stale pre-consume bags over DeclareGuildWar");
    }
    wait_war_until(w, [&] { return !w.fx.world->character_writes_pending(ra.id); });
    CHECK(w.fx.world->guild_wars().has_active_war_between(ga_guid, gc_guid) &&
              test_war_display(*w[2].s)->size() == 1,
          "after disconnect mid-declare settles, login lock clears and Alpha->Gamma war activates for Gamma");

    // 4. World boot hydration: reload active Phase 0 war (+310s elapsed -> Phase 1), orphan missing-guild war -> OrgDisbanded, + rolling charge
    const std::string gd_id_str = test_war_guild_id(23);
    const std::string ge_id_str = test_war_guild_id(24);
    const std::string gf_missing = test_war_guild_id(25);
    FakeWarDbSink boot_sink;
    svc::GuildWarRecord rec_live;
    rec_live.war_guid = "aaaaaaaaaaaaaaaa0000000000000001";
    rec_live.war_record_id = 6064634127369637112ll;
    rec_live.war_type = 1;
    rec_live.declaring_guild_id = gd_id_str;
    rec_live.target_guild_id = ge_id_str;
    rec_live.declaring_guild_name = "Boot Delta";
    rec_live.target_guild_name = "Boot Epsilon";
    rec_live.current_phase = 0;
    rec_live.date_started_ms = (wall_sec - 310) * 1000ll;
    rec_live.date_phase_started_ms = (wall_sec - 310) * 1000ll;
    rec_live.phase_duration_ms = 300000ll;
    rec_live.kill_cap = 100;

    svc::GuildWarRecord rec_orphan;
    rec_orphan.war_guid = "aaaaaaaaaaaaaaaa0000000000000002";
    rec_orphan.war_record_id = 6064634127369637112ll;
    rec_orphan.war_type = 1;
    rec_orphan.declaring_guild_id = gf_missing;
    rec_orphan.target_guild_id = gd_id_str;
    rec_orphan.declaring_guild_name = "Ghost Guild";
    rec_orphan.target_guild_name = "Boot Delta";
    rec_orphan.current_phase = 1;
    rec_orphan.date_started_ms = (wall_sec - 500) * 1000ll;
    rec_orphan.date_phase_started_ms = (wall_sec - 200) * 1000ll;
    rec_orphan.phase_duration_ms = 7200000ll;
    rec_orphan.kill_cap = 100;

    boot_sink.initial_list.wars = {rec_live, rec_orphan};
    boot_sink.initial_list.charges = {{gd_id_str, (wall_sec - 120) * 1000ll, rec_live.war_guid}};
    boot_sink.initial_list.missing_guild_ids = {gf_missing};

    PartyWorld w_boot(war_fixture_db().string());
    w_boot.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    w_boot.fx.world->set_position_sink(&boot_sink);
    struct BootGuard {
        PlayerWorld* world;
        ~BootGuard() {
            world->set_position_sink(nullptr);
            world->set_wall_clock_for_test({});
        }
    } boot_guard{w_boot.fx.world.get()};

    wait_war_until(w_boot, [&] { return boot_sink.finish_count() >= 1; });
    svc::Character rd = party_record("boot_d", {0x8104, 0, 0, 4});
    svc::Character re = party_record("boot_e", {0x8105, 0, 0, 5});
    rd = test_war_guild_char("boot_d", {0x8104, 0, 0, 4}, gd_id_str, "Boot Delta", 0, {{&rd, 0}}, 0, 5300);
    re = test_war_guild_char("boot_e", {0x8105, 0, 0, 5}, ge_id_str, "Boot Epsilon", 0, {{&re, 0}}, 0, 5400);
    CHECK(w_boot.enter(0, rd, identity()) && w_boot.enter(1, re, identity()), "hydrated players enter restarted world");
    if (w_boot[0].s && w_boot[1].s) {
        const auto gd_guid = w_boot[0].s->guild_id();
        const auto ge_guid = w_boot[1].s->guild_id();
        const auto gd_disp = test_war_display(*w_boot[0].s);
        const repl::GuildData* d_data = test_guild_data(*w_boot[0].s);
        CHECK(w_boot.fx.world->guild_wars().are_guilds_at_war_flagged(gd_guid, ge_guid) &&
                  gd_disp && gd_disp->size() == 1 && (*gd_disp)[0].current_phase_index == 1 &&
                  d_data && d_data->war_charges.size() == 1 &&
                  test_war_own_has_alignment(w_boot, 0, kTestWarInstigator) &&
                  test_war_own_has_alignment(w_boot, 1, kTestWarRecipient),
              "boot hydration restores live war into Phase 1, restores rolling charge, and attaches alignments");
        bool saw_boot_orphan_disband = false;
        {
            std::lock_guard<std::mutex> lock(boot_sink.mu);
            for (const auto& f : boot_sink.finishes) {
                if (f.war_guid == rec_orphan.war_guid &&
                    f.end_reason == static_cast<int32_t>(repl::WarEndReason::OrgDisbanded)) {
                    saw_boot_orphan_disband = true;
                }
            }
        }
        CHECK(saw_boot_orphan_disband, "boot hydration closes war involving missing_guild_ids with OrgDisbanded");
    }
}
AOC_REGISTER_TEST(test_guild_war_persistence_async_declare_relog_and_boot_hydrate);

static void test_guild_war_surrender_disband_and_expiry_notify() {
    std::printf("guild wars: ServerSurrenderWar, /surrenderwar, OrgDisbanded, and 2h expiry ClientNotifyWarEnd\n");
    std::fflush(stdout);
    FakeWarDbSink sink;
    PartyWorld w(war_fixture_db().string());
    w.fx.world->set_position_sink(&sink);
    int64_t wall_sec = 1'771'800'000ll;
    w.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct Guard {
        PlayerWorld* world;
        ~Guard() {
            world->set_position_sink(nullptr);
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } guard{w.fx.world.get()};

    const std::string ga_id_str = test_war_guild_id(30);
    const std::string gb_id_str = test_war_guild_id(31);
    const std::string gc_id_str = test_war_guild_id(32);
    svc::Character ra = party_record("surr_a_lead", {0x8201, 0, 0, 1});
    svc::Character ra2 = party_record("surr_a_mem", {0x8202, 0, 0, 2});
    svc::Character rb = party_record("surr_b_lead", {0x8203, 0, 0, 3});
    svc::Character rc = party_record("surr_c_lead", {0x8204, 0, 0, 4});
    svc::Character rg = party_record("surr_noguild", {0x8205, 0, 0, 5});

    ra = test_war_guild_char("surr_a_lead", {0x8201, 0, 0, 1}, ga_id_str, "Surr Alpha", 0, {{&ra, 0}, {&ra2, 2}}, 3, 6000);
    ra2 = test_war_guild_char("surr_a_mem", {0x8202, 0, 0, 2}, ga_id_str, "Surr Alpha", 2, {{&ra, 0}, {&ra2, 2}}, 0, 6100);
    rb = test_war_guild_char("surr_b_lead", {0x8203, 0, 0, 3}, gb_id_str, "Surr Beta", 0, {{&rb, 0}}, 2, 6200);
    rc = test_war_guild_char("surr_c_lead", {0x8204, 0, 0, 4}, gc_id_str, "Surr Gamma", 0, {{&rc, 0}}, 1, 6300);

    CHECK(w.enter(0, ra, identity()) && w.enter(1, ra2, identity()) &&
              w.enter(2, rb, identity()) && w.enter(3, rc, identity()) && w.enter(4, rg, identity()),
          "all five surrender/expiry test sessions enter");
    if (!w[0].s || !w[1].s || !w[2].s || !w[3].s || !w[4].s) return;

    const auto ga_guid = w[0].s->guild_id();
    const auto gb_guid = w[2].s->guild_id();
    const auto gc_guid = w[3].s->guild_id();

    // Declare Alpha->Beta (async DB)
    CHECK(test_war_declare(w, 0, gb_guid), "Alpha declares war 1 vs Beta");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    const auto w_ab_opt = w.fx.world->guild_wars().active_war_between(ga_guid, gb_guid);
    CHECK(w_ab_opt.has_value(), "Alpha->Beta war exists in Phase 0");
    if (!w_ab_opt) return;
    const auto war_ab_guid = w_ab_opt->war_guid;

    // 1. Surrender blocked in Phase 0 spinup
    size_t g0 = w[0].got.size();
    CHECK(test_war_surrender_rpc(w, 0, 1, war_ab_guid), "leader calls ServerSurrenderWar during Phase 0");
    w.settle();
    auto errs0 = test_war_errors(test_guild_replies(w, 0, g0));
    CHECK(errs0.size() == 1 && errs0[0] == repl::guild_error::kInvalidGuildWarDeclaration &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid),
          "Phase 0 surrender is refused and war remains active");

    // Advance +300s -> Phase 1 active
    wall_sec += 300;
    w.settle();
    CHECK(w.fx.world->guild_wars().are_guilds_at_war_flagged(ga_guid, gb_guid) &&
              test_war_own_has_alignment(w, 0, kTestWarInstigator, &war_ab_guid) &&
              test_war_shown_has_alignment(w, 0, kTestWarInstigator),
          "Phase 1 attaches Instigator/Recipient on own and observer pawns");

    // 2. Guildless & non-permitted Member surrender blocked
    size_t g4 = w[4].got.size();
    CHECK(test_war_surrender_rpc(w, 4, 1, war_ab_guid), "guildless sends ServerSurrenderWar");
    w.settle();
    CHECK(test_war_errors(test_guild_replies(w, 4, g4)) == std::vector<uint8_t>{repl::guild_error::kNotInAGuild},
          "guildless surrender gets kNotInAGuild");

    size_t g1 = w[1].got.size();
    CHECK(test_war_surrender_rpc(w, 1, 1, war_ab_guid), "Member without bit 32 sends ServerSurrenderWar");
    w.settle();
    CHECK(test_war_errors(test_guild_replies(w, 1, g1)) == std::vector<uint8_t>{repl::guild_error::kInvalidGuildWarDeclaration} &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid),
          "Member without permission cannot surrender war");

    // 3. Leader calls ServerSurrenderWar -> ends war, sends ClientNotifyWarEnd to ALL online members of BOTH guilds, clears alignments, preserves charges
    g0 = w[0].got.size();
    g1 = w[1].got.size();
    size_t g2 = w[2].got.size();
    const size_t fin_before = sink.finish_count();
    CHECK(test_war_surrender_rpc(w, 0, 1, war_ab_guid), "Alpha leader surrenders Phase 1 war via RPC");
    wait_war_until(w, [&] { return sink.finish_count() > fin_before; });

    const auto ends0 = test_war_end_notifications(w, 0, g0);
    const auto ends1 = test_war_end_notifications(w, 1, g1);
    const auto ends2 = test_war_end_notifications(w, 2, g2);
    CHECK(ends0.size() == 1 && ends1.size() == 1 && ends2.size() == 1 &&
              test_war_guid_eq(ends0[0].historical.war_guid, war_ab_guid) &&
              ends0[0].historical.war_end_reason == repl::WarEndReason::Surrender &&
              test_war_guid_eq(ends0[0].historical.surrendering_org_guid, ga_guid) &&
              ends0[0].declaring_org_name == "Surr Alpha" && ends0[0].target_org_name == "Surr Beta" &&
              ends2[0].historical.war_end_reason == repl::WarEndReason::Surrender,
          "ServerSurrenderWar sends ClientNotifyWarEnd(Surrender) to all members of both Alpha and Beta");
    CHECK(!w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid) &&
              test_war_display(*w[0].s)->empty() && test_war_display(*w[2].s)->empty() &&
              !test_war_own_has_alignment(w, 0, kTestWarInstigator) &&
              !test_war_shown_has_alignment(w, 0, kTestWarInstigator) &&
              !test_war_own_has_alignment(w, 2, kTestWarRecipient) &&
              test_guild_data(*w[0].s)->war_charges.size() == 1,
          "surrender clears GuildWarData + alignments on self/observer pawns and preserves spent charge");

    // 4. Multi-war /surrenderwar chat command disambiguation + opponent-name selection, followed by OrgDisbanded & 2h Expiry
    CHECK(test_war_declare(w, 0, gb_guid), "Alpha declares war 2 vs Beta");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    CHECK(test_war_declare(w, 0, gc_guid), "Alpha declares war 3 vs Gamma");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    wall_sec += 300;
    w.settle();

    g0 = w[0].got.size();
    CHECK(test_war_send_chat(w, 0, "/surrenderwar"), "ambiguous bare /surrenderwar sent across 2 active wars");
    w.settle();
    const auto chat0 = test_war_chat_texts(w, 0, g0);
    bool saw_disambig = false;
    for (const std::string& line : chat0) {
        if (line.find("1)") != std::string::npos && line.find("2)") != std::string::npos) saw_disambig = true;
    }
    CHECK(saw_disambig && w.fx.world->guild_wars().active_war_count(ga_guid) == 2,
          "ambiguous /surrenderwar lists active wars and surrenders neither");

    // Specify Beta by name via /surrenderwar
    g0 = w[0].got.size();
    g2 = w[2].got.size();
    size_t g3 = w[3].got.size();
    const size_t fin_chat = sink.finish_count();
    CHECK(test_war_send_chat(w, 0, "/surrenderwar Surr Beta"), "leader surrenders Beta war via /surrenderwar <name>");
    wait_war_until(w, [&] { return sink.finish_count() > fin_chat; });
    CHECK(test_war_end_notifications(w, 0, g0).size() == 1 &&
              test_war_end_notifications(w, 2, g2).size() == 1 &&
              test_war_end_notifications(w, 3, g3).empty() &&
              !w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid) &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gc_guid),
          "/surrenderwar Surr Beta surrenders only Beta war and notifies Alpha + Beta without touching Gamma");

    // 5. OrgDisbanded via ServerDisbandGuild delivers ClientNotifyWarEnd(OrgDisbanded) to BOTH guilds and calls FinishGuildWar
    g0 = w[0].got.size();
    g3 = w[3].got.size();
    const size_t fin_disband = sink.finish_count();
    CHECK(test_guild_disband(w, 3), "Gamma leader disbands Gamma while at war with Alpha");
    wait_war_until(w, [&] { return sink.finish_count() > fin_disband; });
    const auto d_ends0 = test_war_end_notifications(w, 0, g0);
    const auto d_ends3 = test_war_end_notifications(w, 3, g3);
    CHECK(d_ends0.size() == 1 && d_ends3.size() == 1 &&
              d_ends0[0].historical.war_end_reason == repl::WarEndReason::OrgDisbanded &&
              d_ends3[0].historical.war_end_reason == repl::WarEndReason::OrgDisbanded &&
              !w.fx.world->guild_wars().has_active_war_between(ga_guid, gc_guid),
          "disbanding Gamma sends ClientNotifyWarEnd(OrgDisbanded) to both Alpha and Gamma and closes war");

    // 6. 2h Phase 1 duration expiry (300s + 7200s) delivers ClientNotifyWarEnd(Finished) & FinishGuildWar(Finished)
    // Refresh a fresh charge on Alpha via Beta declaring Beta->Alpha
    CHECK(test_war_declare(w, 2, ga_guid), "Beta declares war on Alpha for 2h expiry test");
    wait_war_until(w, [&] { return !w[2].s->guild_war_declare_pending(); });
    wall_sec += 300;
    w.settle();
    g0 = w[0].got.size();
    g2 = w[2].got.size();
    const size_t fin_exp = sink.finish_count();
    wall_sec += 7200;
    wait_war_until(w, [&] { return sink.finish_count() > fin_exp; });
    const auto e_ends0 = test_war_end_notifications(w, 0, g0);
    const auto e_ends2 = test_war_end_notifications(w, 2, g2);
    CHECK(e_ends0.size() == 1 && e_ends2.size() == 1 &&
              e_ends0[0].historical.war_end_reason == repl::WarEndReason::Finished &&
              e_ends2[0].historical.war_end_reason == repl::WarEndReason::Finished &&
              !test_war_own_has_alignment(w, 0, kTestWarRecipient) &&
              !test_war_own_has_alignment(w, 2, kTestWarInstigator) &&
              test_war_display(*w[0].s)->empty(),
          "2h Phase 1 expiry closes war with ClientNotifyWarEnd(Finished) and strips alignments cleanly");
}
AOC_REGISTER_TEST(test_guild_war_surrender_disband_and_expiry_notify);

static void test_guild_war_play_emote_surrender() {
    std::printf("guild wars: /surrenderwar routed through ServerPlayEmote, dead surrender, numbered suffix, and emote isolation\n");
    std::fflush(stdout);
    const std::string db = party_real_db();
    CHECK(fs::exists(db), ("the real content.db is there for emote surrender test: " + db).c_str());
    if (!fs::exists(db)) return;

    FakeWarDbSink sink;
    PartyWorld w(db);
    w.fx.world->set_position_sink(&sink);
    int64_t wall_sec = 1'771'850'000ll;
    w.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct Guard {
        PlayerWorld* world;
        ~Guard() {
            world->set_position_sink(nullptr);
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } guard{w.fx.world.get()};

    const std::string ga_id_str = test_war_guild_id(35);
    const std::string gb_id_str = test_war_guild_id(36);
    const std::string gc_id_str = test_war_guild_id(37);
    svc::Character ra = party_record("emo_a_lead", {0x8251, 0, 0, 1});
    svc::Character rb = party_record("emo_b_lead", {0x8252, 0, 0, 2});
    svc::Character rc = party_record("emo_c_lead", {0x8253, 0, 0, 3});
    ra = test_war_guild_char("emo_a_lead", {0x8251, 0, 0, 1}, ga_id_str, "Emo Alpha", 0, {{&ra, 0}}, 3, 6500);
    rb = test_war_guild_char("emo_b_lead", {0x8252, 0, 0, 2}, gb_id_str, "Emo Beta", 0, {{&rb, 0}}, 1, 6600);
    rc = test_war_guild_char("emo_c_lead", {0x8253, 0, 0, 3}, gc_id_str, "Emo Gamma", 0, {{&rc, 0}}, 0, 6700);

    CHECK(w.enter(0, ra, identity()) && w.enter(1, rb, identity()) && w.enter(2, rc, identity()),
          "all three emote surrender test sessions enter");
    if (!w[0].s || !w[1].s || !w[2].s) return;
    w.settle();

    const auto ga_guid = w[0].s->guild_id();
    const auto gb_guid = w[1].s->guild_id();
    const auto gc_guid = w[2].s->guild_id();

    // 1. Single active Phase 1 war: "wave" plays Emote_Wave, "surrender" routes to Emote_Surrender (not war surrender),
    //    "surrenderwarriors" is refused as unknown emote, and "surrenderwar" surrenders cleanly
    CHECK(test_war_declare(w, 0, gb_guid), "Alpha declares war 1 vs Beta");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    wall_sec += 300;
    w.settle();
    CHECK(w.fx.world->guild_wars().are_guilds_at_war_flagged(ga_guid, gb_guid), "war 1 entered Phase 1");

    const size_t played0 = w[0].s->emotes_played();
    const size_t refused0 = w[0].s->emotes_refused();
    CHECK(test_war_send_play_emote(w, 0, "wave"), "send ServerPlayEmote(wave)");
    w.settle();
    CHECK(w[0].s->emotes_played() == played0 + 1 && w[0].s->emotes_refused() == refused0 &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid),
          "ServerPlayEmote(wave) still plays normal emotes and leaves active war untouched");

    spdlog::default_logger()->flush();
    const size_t log_surr = g_log.str().size();
    CHECK(test_war_send_play_emote(w, 0, "surrender"), "send ServerPlayEmote(surrender)");
    w.settle();
    spdlog::default_logger()->flush();
    const std::string surr_log = g_log.str().substr(log_surr);
    CHECK(surr_log.find("Emote_Surrender") != std::string::npos &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid),
          "ServerPlayEmote(surrender) routes to Emote_Surrender and leaves active war untouched");

    const size_t refused_pre_bad = w[0].s->emotes_refused();
    const size_t log_bad = g_log.str().size();
    CHECK(test_war_send_play_emote(w, 0, "surrenderwarriors"), "send ServerPlayEmote(surrenderwarriors)");
    w.settle();
    spdlog::default_logger()->flush();
    const std::string bad_log = g_log.str().substr(log_bad);
    CHECK(w[0].s->emotes_refused() == refused_pre_bad + 1 &&
              bad_log.find("is not an emote") != std::string::npos &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid),
          "ServerPlayEmote(surrenderwarriors) is refused as unknown emote and leaves war untouched");

    size_t g0 = w[0].got.size();
    size_t g1 = w[1].got.size();
    const size_t fin1 = sink.finish_count();
    const size_t refused_pre_surr = w[0].s->emotes_refused();
    CHECK(test_war_send_play_emote(w, 0, "surrenderwar"), "send ServerPlayEmote(surrenderwar)");
    wait_war_until(w, [&] { return sink.finish_count() > fin1; });
    const auto ends0 = test_war_end_notifications(w, 0, g0);
    const auto ends1 = test_war_end_notifications(w, 1, g1);
    const auto chat_ok = test_war_chat_texts(w, 0, g0);
    bool saw_surrender_line = false;
    for (const std::string& line : chat_ok) {
        if (line.find("surrendered the war") != std::string::npos) saw_surrender_line = true;
    }
    CHECK(!w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid) &&
              w[0].s->emotes_refused() == refused_pre_surr &&
              ends0.size() == 1 && ends0[0].historical.war_end_reason == repl::WarEndReason::Surrender &&
              ends1.size() == 1 && ends1[0].historical.war_end_reason == repl::WarEndReason::Surrender &&
              saw_surrender_line,
          "ServerPlayEmote(surrenderwar) surrenders war cleanly with ClientNotifyWarEnd, chat notice, DB finish, and 0 emote refusals");

    // 2. Multi-war disambiguation via bare "surrenderwar" and numbered selection via "surrenderwar2"
    CHECK(test_war_declare(w, 0, gb_guid), "Alpha declares war 2 vs Beta");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    CHECK(test_war_declare(w, 0, gc_guid), "Alpha declares war 3 vs Gamma");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    wall_sec += 300;
    w.settle();
    CHECK(w.fx.world->guild_wars().active_war_count(ga_guid) == 2, "Alpha holds 2 active Phase 1 wars");

    g0 = w[0].got.size();
    const size_t fin_ambig = sink.finish_count();
    CHECK(test_war_send_play_emote(w, 0, "surrenderwar"), "send bare ServerPlayEmote(surrenderwar) with 2 wars");
    w.settle();
    const auto disambig_chat = test_war_chat_texts(w, 0, g0);
    bool saw_disambig = false;
    for (const std::string& line : disambig_chat) {
        if (line.find("1)") != std::string::npos && line.find("2)") != std::string::npos) saw_disambig = true;
    }
    CHECK(saw_disambig && w.fx.world->guild_wars().active_war_count(ga_guid) == 2 &&
              sink.finish_count() == fin_ambig && w[0].s->emotes_refused() == refused_pre_surr,
          "bare ServerPlayEmote(surrenderwar) across 2 wars lists disambiguation without surrendering or counting emote refusal");

    g0 = w[0].got.size();
    g1 = w[1].got.size();
    size_t g2 = w[2].got.size();
    const size_t fin2 = sink.finish_count();
    CHECK(test_war_send_play_emote(w, 0, "surrenderwar2"), "send ServerPlayEmote(surrenderwar2) to surrender 2nd war");
    wait_war_until(w, [&] { return sink.finish_count() > fin2; });
    CHECK(!w.fx.world->guild_wars().has_active_war_between(ga_guid, gc_guid) &&
              w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid) &&
              test_war_end_notifications(w, 0, g0).size() == 1 &&
              test_war_end_notifications(w, 2, g2).size() == 1 &&
              test_war_end_notifications(w, 1, g1).empty() &&
              w[0].s->emotes_refused() == refused_pre_surr,
          "ServerPlayEmote(surrenderwar2) surrenders only 2nd active war (Gamma) and notifies Alpha + Gamma");

    // 3. Dead guild leader can still surrender via ServerPlayEmote(surrenderwar), while normal "surrender" emote is refused when dead
    const size_t fin_beta_clear = sink.finish_count();
    CHECK(test_war_send_play_emote(w, 0, "surrenderwar1"), "clear remaining Beta war via surrenderwar1");
    wait_war_until(w, [&] { return sink.finish_count() > fin_beta_clear; });

    CHECK(test_war_declare(w, 1, ga_guid), "Beta declares war vs Alpha for dead-leader emote surrender test");
    wait_war_until(w, [&] { return !w[1].s->guild_war_declare_pending(); });
    wall_sec += 300;
    w.settle();

    CHECK(w[0].s->gm_kill(w[0].conn, w.t, "dead emote surrender test").ok && w[0].s->dead(), "Alpha leader killed");
    w.settle();
    const size_t refused_dead_pre = w[0].s->emotes_refused();
    CHECK(test_war_send_play_emote(w, 0, "surrender"), "dead Alpha leader sends regular surrender emote");
    w.settle();
    CHECK(w[0].s->emotes_refused() == refused_dead_pre + 1 &&
              w.fx.world->guild_wars().has_active_war_between(gb_guid, ga_guid),
          "dead leader is still refused normal surrender emote");

    g0 = w[0].got.size();
    g1 = w[1].got.size();
    const size_t fin3 = sink.finish_count();
    const size_t refused_dead_war = w[0].s->emotes_refused();
    CHECK(test_war_send_play_emote(w, 0, "surrenderwar"), "dead Alpha leader sends ServerPlayEmote(surrenderwar)");
    wait_war_until(w, [&] { return sink.finish_count() > fin3; });
    CHECK(!w.fx.world->guild_wars().has_active_war_between(gb_guid, ga_guid) &&
              test_war_end_notifications(w, 0, g0).size() == 1 &&
              test_war_end_notifications(w, 1, g1).size() == 1 &&
              w[0].s->emotes_refused() == refused_dead_war,
          "dead guild leader surrenders active war cleanly via ServerPlayEmote(surrenderwar)");
}
AOC_REGISTER_TEST(test_guild_war_play_emote_surrender);

static void test_guild_war_multiboot_guid_uniqueness() {
    std::printf("guild wars: multi-boot war_guid uniqueness across fresh PlayerWorld instances\n");
    std::fflush(stdout);
    PartyWorld w1(war_fixture_db().string());
    PartyWorld w2(war_fixture_db().string());
    const std::array<uint32_t, 4> ga{0x101u, 0, 0, 1};
    const std::array<uint32_t, 4> gb{0x102u, 0, 0, 2};
    const world::SupportedWarRule* r1 = w1.fx.world->guild_wars().supported_war(kTestWarV2);
    const world::SupportedWarRule* r2 = w2.fx.world->guild_wars().supported_war(kTestWarV2);
    CHECK(r1 != nullptr && r2 != nullptr, "both worlds load Deathmatch V2 rule");
    if (!r1 || !r2) return;
    const svc::GuildWarRecord g1 = w1.fx.world->guild_wars().build_declare_record(*r1, ga, "A", gb, "B", 1'772'000'000ll);
    const svc::GuildWarRecord g2 = w2.fx.world->guild_wars().build_declare_record(*r2, ga, "A", gb, "B", 1'772'000'000ll);
    CHECK(!g1.war_guid.empty() && !g2.war_guid.empty() && g1.war_guid != g2.war_guid &&
              g1.war_guid != "00000000000000000000000000000000",
          "two fresh worlds generate non-zero distinct war_guid values on boot");
}
AOC_REGISTER_TEST(test_guild_war_multiboot_guid_uniqueness);

static void test_guild_war_exclusion_undecided_disband_mid_declare_and_surrender_wartype() {
    std::printf("guild wars: cross-subsystem exclusions, undecided latch, orphan refusal save, disband-mid-declare, and WarType validation\n");
    std::fflush(stdout);
    FakeWarDbSink sink;
    PartyWorld w(war_fixture_db().string());
    w.fx.world->set_position_sink(&sink);
    int64_t wall_sec = 1'772'100'000ll;
    w.fx.world->set_wall_clock_for_test([&] { return wall_sec * 1000ll; });
    PlayerSession::wall_clock_for_test = [&] { return wall_sec * 1000ll; };
    struct Guard {
        PlayerWorld* world;
        ~Guard() {
            world->set_position_sink(nullptr);
            world->set_wall_clock_for_test({});
            PlayerSession::wall_clock_for_test = nullptr;
        }
    } guard{w.fx.world.get()};

    const std::string ga_id_str = test_war_guild_id(40);
    const std::string gb_id_str = test_war_guild_id(41);
    const std::string gc_id_str = test_war_guild_id(42);
    svc::Character ra = party_record("blk_alpha", {0x8301, 0, 0, 1});
    svc::Character rb = party_record("blk_beta", {0x8302, 0, 0, 2});
    svc::Character rc = party_record("blk_gamma", {0x8303, 0, 0, 3});
    ra = test_war_guild_char("blk_alpha", {0x8301, 0, 0, 1}, ga_id_str, "Blk Alpha", 0, {{&ra, 0}}, 3, 7000);
    rb = test_war_guild_char("blk_beta", {0x8302, 0, 0, 2}, gb_id_str, "Blk Beta", 0, {{&rb, 0}}, 1, 7100);
    rc = test_war_guild_char("blk_gamma", {0x8303, 0, 0, 3}, gc_id_str, "Blk Gamma", 0, {{&rc, 0}}, 2, 7200);

    CHECK(w.enter(0, ra, identity()) && w.enter(1, rb, identity()) && w.enter(2, rc, identity()),
          "all three blocker test sessions enter");
    if (!w[0].s || !w[1].s || !w[2].s) return;
    const auto ga_guid = w[0].s->guild_id();
    const auto gb_guid = w[1].s->guild_id();
    const auto gc_guid = w[2].s->guild_id();

    // 1. Cross-subsystem exclusions: login_check rejects submit, and in-flight declare blocks leave/disband/peer bag writers
    w.fx.world->login_began(ra.id, 999);
    const size_t g0_login = w[0].got.size();
    CHECK(test_war_declare(w, 0, gb_guid), "ServerDeclareWar sent while login_pending is active");
    w.settle();
    {
        svc::DeclareGuildWarRequest login_req;
        login_req.character_id = ra.id;
        CHECK(w.fx.world->guild_war_jobs()->submit_declare(std::move(login_req)) == 0,
              "GuildWarJobs::submit_declare directly refuses while login_check is true");
    }
    CHECK(!w[0].s->guild_war_declare_pending() && !w.fx.world->guild_war_saving(ra.id) &&
              test_war_errors(test_guild_replies(w, 0, g0_login)).size() == 1 &&
              test_war_has_scroll(w, 0, 4, test_war_scroll_guid(7000)),
          "login_pending blocks GuildWarJobs::submit_declare without locking session or spending scroll");
    w.fx.world->login_ended(999);

    // Put Declare in-flight with 60ms delay; verify peer subsystem exclusion (leave, disband) AND mid-declare target disband cleanup!
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        sink.declare_status = svc::CallStatus::Ok;
        sink.delay_declare = std::chrono::milliseconds(60);
    }
    CHECK(test_war_declare(w, 0, gb_guid), "Alpha submits DeclareGuildWar vs Beta before mid-declare disband");
    CHECK(w[0].s->bags_commit_pending() && w[0].s->guild_war_declare_pending(),
          "in-flight guild war declare holds bags_commit_pending()");

    const size_t g0_lv = w[0].got.size();
    CHECK(test_guild_leave(w, 0), "Alpha leader tries ServerLeaveGuild while war declare is in flight");
    w.step();
    const auto lv_rep = test_guild_reply(test_guild_replies(w, 0, g0_lv), "ClientGuildRequestFailed");
    CHECK(lv_rep && test_guild_reply_text(*lv_rep, "Message") == "A guild war declaration is in progress.",
          "ServerLeaveGuild is refused while guild war declare is in flight");

    const size_t g0_dis = w[0].got.size();
    CHECK(test_guild_disband(w, 0), "Alpha leader tries ServerDisbandGuild while war declare is in flight");
    w.step();
    const auto dis_rep = test_guild_reply(test_guild_replies(w, 0, g0_dis), "ClientGuildRequestFailed");
    CHECK(dis_rep && test_guild_reply_text(*dis_rep, "Message") == "A guild war declaration is in progress.",
          "ServerDisbandGuild is refused while guild war declare is in flight");

    // Now Beta disbands BEFORE Alpha's DeclareGuildWar commits -> post-commit reconciliation closes zombie war cleanly!
    const size_t fin_mid = sink.finish_count();
    CHECK(test_guild_disband(w, 1), "Beta disbands while Alpha's DeclareGuildWar is in flight");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending() && sink.finish_count() > fin_mid; });
    CHECK(!w.fx.world->guild_wars().has_active_war_between(ga_guid, gb_guid),
          "post-commit disband reconciliation closes war immediately when target disbanded mid-declare");
    bool saw_mid_org_disband = false;
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        for (const auto& f : sink.finishes) {
            if (f.end_reason == static_cast<int32_t>(repl::WarEndReason::OrgDisbanded)) saw_mid_org_disband = true;
        }
    }
    CHECK(saw_mid_org_disband && test_war_display(*w[0].s)->empty(),
          "mid-declare disbanded target emits FinishGuildWar(OrgDisbanded) and leaves Alpha with no zombie war");

    // 2. Surrender WarType check (Blocker 5) + kGuildFinishWarType (11) check
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        sink.delay_declare = std::chrono::milliseconds(0);
    }
    CHECK(test_war_declare(w, 0, gc_guid), "Alpha declares war on Gamma for WarType surrender test");
    wait_war_until(w, [&] { return !w[0].s->guild_war_declare_pending(); });
    wall_sec += 300;
    w.settle();
    const auto w_ac = w.fx.world->guild_wars().active_war_between(ga_guid, gc_guid);
    CHECK(w_ac.has_value(), "Alpha->Gamma war entered Phase 1");
    if (w_ac) {
        size_t g0_wt = w[0].got.size();
        CHECK(test_war_surrender_rpc(w, 0, 2, w_ac->war_guid), "send ServerSurrenderWar with invalid WarType=2");
        w.settle();
        const auto wt_replies = test_guild_replies(w, 0, g0_wt);
        const auto wt_fail = test_guild_reply(wt_replies, "ClientGuildRequestFailed");
        CHECK(test_war_errors(wt_replies) == std::vector<uint8_t>{repl::guild_error::kInvalidGuildWarDeclaration} &&
                  wt_fail && test_guild_reply_whole(*wt_fail, "RequestType") == 11 &&
                  w.fx.world->guild_wars().has_active_war_between(ga_guid, gc_guid),
              "ServerSurrenderWar(WarType=2) is refused with kGuildFinishWarType(11) and war remains active");

        size_t g0_ok_s = w[0].got.size();
        const size_t fin_wt = sink.finish_count();
        CHECK(test_war_surrender_rpc(w, 0, 1, w_ac->war_guid), "send ServerSurrenderWar with WarType=1");
        wait_war_until(w, [&] { return sink.finish_count() > fin_wt; });
        const auto s_ok = test_guild_reply(test_guild_replies(w, 0, g0_ok_s), "ClientGuildRequestSucceeded");
        CHECK(s_ok && test_guild_reply_whole(*s_ok, "RequestType") == 11,
              "valid WarType=1 surrender sends ClientGuildRequestSucceeded with kGuildFinishWarType(11)");
    }

    // 3. Unavailable exhausts retries -> undecided latch blocks finish() from overwriting DB bags
    w.fx.world->set_guild_war_job_config({1, std::chrono::milliseconds(0)});
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        sink.declare_status = svc::CallStatus::Unavailable;
        sink.declare_reason = "timed out";
        sink.inv_saves.clear();
    }
    CHECK(test_war_declare(w, 0, gc_guid), "Alpha sends DeclareGuildWar hitting Unavailable");
    wait_war_until(w, [&] { return w[0].s->guild_war_undecided(); });
    CHECK(w[0].s->guild_war_undecided() && w[0].s->failed() && w[0].s->bags_commit_pending(),
          "Unavailable DeclareGuildWar latches guild_war_undecided_ and fails session closed");
    {
        std::lock_guard<std::mutex> lock(sink.mu);
        // Only the pre-declare flush (before submit) ran; finish() on undecided NEVER overwrote DB bags!
        CHECK(sink.inv_saves.empty(), "undecided session never overwrites DB bags on failure/finish");
    }

    // 4. Disconnect mid-refusal with dirty pre-declare bags flushes before_bags on clean Refused completion
    w[2].s->finish("reenter");
    w[2].s.reset();
    svc::Character rc_relog = test_guild_relog(rc, sink, gc_id_str);
    if (!rc_relog.guild.has_value()) rc_relog.guild = rc.guild;
    CHECK(w.enter(2, rc_relog, identity()), "Gamma leader enters for disconnect+refusal before_bags test");
    if (w[2].s) {
        // 4a. Mismatched-ticket commit installs war cleanly into world even when online session doesn't hold ticket
        {
            std::lock_guard<std::mutex> lock(sink.mu);
            sink.declare_status = svc::CallStatus::Ok;
            sink.declare_refusal = svc::DeclareGuildWarRefusal::None;
            sink.delay_declare = std::chrono::milliseconds(0);
        }
        const std::string gd_id_str = test_war_guild_id(43);
        svc::Character rd = party_record("blk_delta", {0x8304, 0, 0, 4});
        rd = test_war_guild_char("blk_delta", {0x8304, 0, 0, 4}, gd_id_str, "Blk Delta", 0, {{&rd, 0}}, 1, 7300);
        CHECK(w.enter(3, rd, identity()), "Delta session enters for mismatched-ticket commit test");
        if (w[3].s) {
            const auto gd_guid = w[3].s->guild_id();
            const world::SupportedWarRule* dm = w.fx.world->guild_wars().supported_war(kTestWarV2);
            if (dm) {
                svc::DeclareGuildWarRequest direct_req;
                direct_req.character_id = rc_relog.id;
                direct_req.war = w.fx.world->guild_wars().build_declare_record(*dm, gc_guid, "Blk Gamma", gd_guid, "Blk Delta", wall_sec);
                direct_req.consumed_at_ms = wall_sec * 1000ll;
                const uint64_t t_ext = w.fx.world->guild_war_jobs()->submit_declare(std::move(direct_req));
                CHECK(t_ext > 0, "external DeclareGuildWar submitted for Gamma without session ticket");
                wait_war_until(w, [&] { return w.fx.world->guild_wars().has_active_war_between(gc_guid, gd_guid); });
                CHECK(w.fx.world->guild_wars().has_active_war_between(gc_guid, gd_guid) &&
                          test_war_display(*w[2].s)->size() == 1,
                      "mismatched-ticket Ok completion installs war cleanly into world for online session");
            }
        }

        // 4b. Two-way bag exclusion with Mail claim (declare->mail deferral and mail->declare refusal)
        const std::string kWarMailId = "77770000000000000000000000000001";
        {
            svc::Mail m;
            m.id = kWarMailId;
            m.sender = "Courier";
            m.subject = "Supplies";
            m.issued_at_ms = wall_sec * 1000ll;
            svc::MailItem mi;
            mi.item.item_record_id = 6064630214426886486ll;
            mi.item.instance_guid = test_war_scroll_guid(7999);
            mi.item.quantity = 1;
            mi.item.quality = 1;
            mi.item.created_at_ms = wall_sec * 1000ll;
            m.items.push_back(mi);
            std::lock_guard<std::mutex> lock(sink.mu);
            sink.reply_mails = {m};
            sink.mail_claims = 0;
            sink.delay_claim = std::chrono::milliseconds(50);
        }
        CHECK(test_mail_refresh(w, 2) && test_mail_detail(w, 2, kWarMailId), "Gamma opens mail item ready to claim");
        w.settle();
        // Hold mail claim in flight and verify ServerDeclareWar is refused!
        const size_t g2_mail_block = w[2].got.size();
        const std::string ge_id_str = test_war_guild_id(44);
        svc::Character re = party_record("blk_eps", {0x8305, 0, 0, 5});
        re = test_war_guild_char("blk_eps", {0x8305, 0, 0, 5}, ge_id_str, "Blk Epsilon", 0, {{&re, 0}}, 0, 7400);
        CHECK(w.enter(4, re, identity()), "Epsilon enters for mail exclusion target");
        if (w[4].s) {
            const auto ge_guid = w[4].s->guild_id();
            CHECK(test_mail_claim(w, 2, kWarMailId, 0, false), "Gamma starts Mail claim in flight");
            w.step();
            CHECK(test_war_declare(w, 2, ge_guid), "Gamma attempts ServerDeclareWar while mail claim is in flight");
            w.step();
            CHECK(test_war_errors(test_guild_replies(w, 2, g2_mail_block)).size() == 1 &&
                      !w[2].s->guild_war_declare_pending() &&
                      test_war_has_scroll(w, 2, 4, test_war_scroll_guid(7200)),
                  "in-flight mail claim refuses concurrent ServerDeclareWar and preserves scroll");
            wait_war_until(w, [&] { return w[2].s->mail_pending() == 0; });

            // Now hold DeclareGuildWar in flight and verify ServerClaimMailItem is deferred by mail_claims_held()!
            {
                std::lock_guard<std::mutex> lock(sink.mu);
                sink.mail_claims = 0;
                sink.declare_status = svc::CallStatus::Refused;
                sink.declare_refusal = svc::DeclareGuildWarRefusal::ChargesExhausted;
                sink.delay_declare = std::chrono::milliseconds(50);
            }
            CHECK(test_war_declare(w, 2, ge_guid), "Gamma holds DeclareGuildWar in flight before mail claim");
            CHECK(test_mail_claim(w, 2, kWarMailId, 0, false), "Gamma sends ServerClaimMailItem during in-flight Declare");
            w.step();
            {
                std::lock_guard<std::mutex> lock(sink.mu);
                CHECK(sink.mail_claims == 0, "in-flight DeclareGuildWar defers concurrent Mail claim via mail_claims_held()");
            }
            wait_war_until(w, [&] { return !w[2].s->guild_war_declare_pending() && w[2].s->mail_pending() == 0; });
        }

        // 4c. Mutate bags so inventory_dirty_ is true before declaring war + disconnect -> refusal flushes before_bags!
        w[2].s->inventory_may_be_unsaved();
        {
            std::lock_guard<std::mutex> lock(sink.mu);
            sink.declare_status = svc::CallStatus::Refused;
            sink.declare_refusal = svc::DeclareGuildWarRefusal::ChargesExhausted;
            sink.declare_reason = "charges exhausted";
            sink.delay_declare = std::chrono::milliseconds(40);
            sink.inv_saves.clear();
        }
        CHECK(test_war_declare(w, 2, ga_guid), "Gamma declares war with dirty inventory before immediate disconnect");
        w[2].s->finish("disconnect before refusal answer");
        w[2].s.reset();
        wait_war_until(w, [&] { return !w.fx.world->guild_war_saving(rc_relog.id); });
        {
            std::lock_guard<std::mutex> lock(sink.mu);
            CHECK(!sink.inv_saves.empty(),
                  "clean refusal after disconnect flushes pre-declare before_bags cleanly to sink");
        }
    }
}
AOC_REGISTER_TEST(test_guild_war_exclusion_undecided_disband_mid_declare_and_surrender_wartype);
