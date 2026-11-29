// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_kept_effects_tests.inc: the buffs that stay through a logout, in the saver and at the log-in barrier (migration 0038)
//
//  The kept effects ride in the same call as the bags, so the one barrier that already holds a log-in until the character's queued and running writes are done (the saver's
//  character_busy, asked by LoginService) holds for them too.  These checks use the saver with the held-write fake of mail_saver_tests.inc: the effects arrive in the call with
//  the items they were saved with, the latest save wins whole, a claim or a trade that drops a queued bag drops its effects with it, and a log-in that comes at once after a
//  logout waits and reads the effects of the last save, not an older one's.
//  Registered with AOC_REGISTER_TEST; included from area_session_registered.inc after mail_saver_tests.inc.
// ============================================================================

namespace {

static svc::SavedEffect test_kept_effect(int64_t guid, int64_t end_ms) {
    svc::SavedEffect e;
    e.effect_guid = guid;
    e.stacks = 1;
    e.end_ms = end_ms;
    e.duration_ms = 3'600'000;
    e.mods = {{109183598614140ll, 26.0}};
    e.item_record_id = 6064630417664311553ll;
    e.item_quality = 6;
    return e;
}

}  // namespace

static void test_the_saver_writes_the_kept_effects_with_the_bags() {
    std::printf("the saver passes the kept effects to the character service in the call that stores the bags, and the latest save wins whole\n");
    std::fflush(stdout);
    MailSaverApi api;
    api.inventory_gate_id = "char-b";
    api.inventory_gate_on = true;
    CharacterSaver saver(api);
    saver.save_inventory("char-b", {test_mail_saver_item(70)});   // held in the worker: it keeps the worker busy, so the next two queue and the second replaces the first
    CHECK(api.inventory_gate.wait_entered(), "the worker reached the held write of another character");
    const svc::SavedEffect first = test_kept_effect(11, 1'800'000'100'000ll), second = test_kept_effect(12, 1'800'000'200'000ll);
    saver.save_inventory("char-a", {test_mail_saver_item(71)}, {}, {}, {}, {}, {first});
    saver.save_inventory("char-a", {test_mail_saver_item(72)}, {}, {}, {}, {}, {second});
    api.inventory_gate.release();
    CHECK(saver.flush(std::chrono::seconds(5)), "the saver finishes");
    CHECK(api.effect_writes.size() == 1 && api.effect_writes[0] == std::vector<svc::SavedEffect>{second}, "one write carried effects: the newer save's, whole (the older one was replaced while it waited)");
    size_t with_items = 0;
    for (const auto& write : api.inventory_writes) with_items += !write.empty() && write[0].instance_guid == test_mail_saver_hex(72) ? 1 : 0;
    CHECK(with_items == 1, "and it is the write of the newer bags: items and effects are one call");
    // an empty list is a save too: it removes what the character kept
    saver.save_inventory("char-a", {test_mail_saver_item(73)}, {}, {}, {}, {}, {});
    CHECK(saver.flush(std::chrono::seconds(5)) && api.effect_writes.size() == 2 && api.effect_writes[1].empty(), "an empty list of effects is written as one, so a buff that ended is removed");
}

static void test_a_save_that_does_not_name_the_kept_effects_leaves_the_queued_ones() {
    std::printf("a six-argument bag save that replaces a queued save keeps that save's kept effects: it never clears them\n");
    std::fflush(stdout);
    MailSaverApi api;
    api.inventory_gate_id = "char-b";
    api.inventory_gate_on = true;
    CharacterSaver saver(api);
    saver.save_inventory("char-b", {test_mail_saver_item(150)});   // held in the worker: the saves of char-a queue behind it
    CHECK(api.inventory_gate.wait_entered(), "the worker reached the held write of another character");
    const svc::SavedEffect kept = test_kept_effect(17, 1'800'000'600'000ll);
    saver.save_inventory("char-a", {test_mail_saver_item(151)}, {}, {}, {}, {}, {kept});   // the periodic save of the session: bags and the kept effects
    saver.save_inventory("char-a", {test_mail_saver_item(152)}, {}, {}, {}, {});            // a later save of the bags that names no effects (a writer that does not know them)
    api.inventory_gate.release();
    CHECK(saver.flush(std::chrono::seconds(5)), "the saver finishes");
    size_t with_newer_bags = 0;
    for (const auto& write : api.inventory_writes) with_newer_bags += !write.empty() && write[0].instance_guid == test_mail_saver_hex(152) ? 1 : 0;
    CHECK(with_newer_bags == 1, "the newer bags are written");
    CHECK(api.effect_writes.size() == 1 && api.effect_writes[0] == std::vector<svc::SavedEffect>{kept}, "and in the same call the kept effects the replaced save carried (they are not set back to none)");
    // with nothing queued, a save that names none writes none: the service leaves the rows as they are
    saver.save_inventory("char-a", {test_mail_saver_item(153)}, {}, {}, {}, {});
    CHECK(saver.flush(std::chrono::seconds(5)) && api.effect_writes.size() == 1, "a six-argument save with nothing queued carries no effects");
    // a seven-argument save still replaces them whole, and an empty list clears them
    saver.save_inventory("char-a", {test_mail_saver_item(154)}, {}, {}, {}, {}, {kept});
    saver.save_inventory("char-a", {test_mail_saver_item(155)}, {}, {}, {}, {}, {});
    CHECK(saver.flush(std::chrono::seconds(5)) && api.effect_writes.size() >= 2 && api.effect_writes.back().empty(), "a save that names an empty list still clears them");
}

static void test_a_claim_that_drops_a_queued_bag_drops_its_kept_effects_too() {
    std::printf("a bag queued with kept effects before a mail claim is dropped with them: the claim writes the newer bags and the effects are sent again by the session's next save\n");
    std::fflush(stdout);
    MailSaverApi api;
    api.inventory_gate_id = "char-b";
    api.inventory_gate_on = true;
    CharacterSaver saver(api);
    saver.save_inventory("char-b", {test_mail_saver_item(80)});
    CHECK(api.inventory_gate.wait_entered(), "the worker reached the held write of another character");
    saver.save_inventory("char-a", {test_mail_saver_item(81)}, {}, {}, {}, {}, {test_kept_effect(13, 1'800'000'300'000ll)});
    const svc::MailClaimResult claimed = saver.claim_mail_items("char-a", {{test_mail_saver_hex(7), test_mail_saver_hex(82)}}, {test_mail_saver_item(82)}, {}, {}, {}, {});
    api.inventory_gate.release();
    CHECK(claimed.status == svc::CallStatus::Ok && saver.flush(std::chrono::seconds(5)), "the claim answers Ok and the saver finishes");
    CHECK(api.effect_writes.empty(), "the dropped bag's effects are never written after the claim: they belong to bags that are no longer the character's");
}

static void test_a_login_after_a_logout_waits_and_reads_the_last_kept_effects() {
    std::printf("a log-in that comes at once after a logout waits while the bags and the kept effects of the logout are queued or running, and loads the effects of the last save\n");
    std::fflush(stdout);
    MailSaverApi api;
    const std::string id = test_mail_saver_hex(0xbbed);
    api.inventory_writes.push_back({test_mail_saver_item(91)});   // what the service holds from an earlier save
    api.effect_writes.push_back({test_kept_effect(10, 1'800'000'000'000ll)});
    api.inventory_gate_id = id;
    api.inventory_gate_on = true;
    CharacterSaver saver(api);
    const svc::SavedEffect earlier = test_kept_effect(14, 1'800'000'400'000ll), last = test_kept_effect(15, 1'800'000'500'000ll);
    saver.save_inventory(id, {test_mail_saver_item(92)}, {}, {}, {}, {}, {earlier});   // the old session's periodic save: held in the worker
    CHECK(api.inventory_gate.wait_entered(), "the worker reached the held write");
    saver.save_inventory(id, {test_mail_saver_item(93)}, {}, {}, {}, {}, {last});   // the logout's own save, queued behind it
    CHECK(saver.character_busy(id), "the character is busy: one write runs and one is queued");
    SaverLoginGateway gateway;
    SaverLoginCharacters characters(api);
    LoginService service(gateway, characters);
    LoginService::Barrier barrier;
    barrier.writes_pending = [&saver](const std::string& who) { return saver.character_busy(who); };
    barrier.bound = std::chrono::seconds(10);
    barrier.poll = std::chrono::milliseconds(2);
    service.set_barrier(barrier);
    auto login = std::async(std::launch::async, [&] { return service.login(LoginRequest{id, std::string(32, 'a')}, 7); });   // the relog, 100 ms after the logout
    CHECK(login.wait_for(std::chrono::milliseconds(150)) == std::future_status::timeout, "the log-in waits");
    CHECK(characters.loads == 0, "and reads nothing meanwhile: the kept effects it would read are the older ones");
    api.inventory_gate.release();
    CHECK(login.wait_for(std::chrono::seconds(5)) == std::future_status::ready, "it goes on when both writes are done");
    const LoginResult r = login.get();
    CHECK(r.accepted && r.character.items.size() == 1 && r.character.items[0].instance_guid == test_mail_saver_hex(93), "it loads the bags of the logout's save");
    CHECK(r.character.effects == std::vector<svc::SavedEffect>{last}, "and the kept effects of the same save: not the held write's, not the earlier ones");
    CHECK(saver.flush(std::chrono::seconds(5)) && !saver.character_busy(id), "and the saver is idle");
}

AOC_REGISTER_TEST(test_the_saver_writes_the_kept_effects_with_the_bags);
AOC_REGISTER_TEST(test_a_save_that_does_not_name_the_kept_effects_leaves_the_queued_ones);
AOC_REGISTER_TEST(test_a_claim_that_drops_a_queued_bag_drops_its_kept_effects_too);
AOC_REGISTER_TEST(test_a_login_after_a_logout_waits_and_reads_the_last_kept_effects);
