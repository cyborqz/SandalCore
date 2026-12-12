// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Random coffers and choose-one selectors: contributed by war-drayv in #16.
// ============================================================================
//  tests/items_session_chests_tests.inc: chests (random coffers and choose-one selectors)
//  Included from items_session_registered.inc; the program runs the registered tests through aoc_tests::run.
// ============================================================================

static std::vector<svc::InventoryItem> chest_worn_items(const svc::Character& rec) {
    std::vector<svc::InventoryItem> items;
    for (const auto& it : rec.items) {
        if (it.container == Worn) items.push_back(it);
    }
    return items;
}

static BunchWriter select_reward(int32_t index) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectReward");
    repl::RpcParams p;
    if (!rpc || !repl::set_rpc_param(*rpc, p, "Index", repl::Value::i64(index))) return BunchWriter();
    return actor_rpc(pc, "ServerSelectReward", p);
}

static BunchWriter cancel_reward() {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    return actor_rpc(pc, "ServerCancelSelectReward", {});
}

/// A move of one chest to another bag slot, as the client sends it (the item's own record, instance and quantity).
static BunchWriter chest_move(Harness& h, int from, int to, const std::string& guid, int64_t record) {
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    repl::ItemStorageEvent ev;
    ev.type = static_cast<uint8_t>(repl::StorageEventType::Move);
    const auto gv = items::guid_of(guid);
    ev.item.has_item = true;
    ev.item.record_id = static_cast<uint64_t>(record);
    ev.item.quantity = 1;
    ev.item.quality = 1;
    if (gv) ev.item.guid = *gv;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    ev.move_source.object = g.backpack;
    ev.move_source.slots.push_back({from, 1, gv ? *gv : repl::GuidValue{}});
    repl::StorageEventContainer target;
    target.object = g.backpack;
    target.slots.push_back({to, 1, gv ? *gv : repl::GuidValue{}});
    ev.targets.push_back(target);
    const auto& cg = h.s->bootstrap().setup().character_guid;
    ev.instigator = repl::GuidValue{cg[0], cg[1], cg[2], cg[3]};
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    const auto params = rpc ? repl::storage_event_params(*rpc, ev) : std::nullopt;
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

void test_chests() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Chests: skipped (no real content.db)\n");
        return;
    }
    std::printf("Chests: a selector's window and choice, a cancel, and a random coffer\n");
    constexpr int64_t kSelector = 6064634654234247330ll, kSelectorTable = 6064634654246109347ll;
    constexpr int64_t kLongbow = 6064634654088298644ll, kShortbow = 6064634654088364183ll,
                      kWand = 6064634654088364185ll, kTome = 6064634654088298642ll;
    constexpr int64_t kCoffer = 6064634008145100806ll;   // Lootbox_Commission_RVR_Cull_lvl1
    constexpr int64_t kStacked = 6064633950439145478ll;  // CSQ_RVR_0111_EotGH_WaysOfThePast_RewardBox
    constexpr int64_t kRations = 6064632025123913728ll;

    // the selector: the window, the choice, the grant and the chest's removal
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kSelector, 900, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        const size_t events_before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(900)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(900)), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.reward_windows.size() == 1, "the selector opens ClientOpenRewardSelection");
        if (h.mirror.reward_windows.size() == 1) {
            const repl::RewardInstance& win = h.mirror.reward_windows.back();
            CHECK(win.items.size() == 4, "the window lists its four options");
            CHECK(win.items.size() == 4 && win.items[0].record_id == kLongbow && win.items[1].record_id == kShortbow &&
                      win.items[2].record_id == kWand && win.items[3].record_id == kTome,
                  "... in the table's order");
            CHECK(win.source_reward_tables.size() == 1 && win.source_reward_tables[0].first == kSelectorTable,
                  "... and names the selection table as their source");
        }
        CHECK(h.mirror.reward_window_items.size() == 1 && items::guid_hex(h.mirror.reward_window_items[0]) == guid_n(900),
              "the window names the chest's own instance");
        h.client_sends({h.client.actor(h.pc_ch, select_reward(2), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.events.size() == events_before + 2, "the choice sends one Add and one Remove");
        if (h.mirror.events.size() >= events_before + 2) {
            const auto& add = h.mirror.events[events_before];
            const auto& remove = h.mirror.events[events_before + 1];
            CHECK(add.type == static_cast<uint8_t>(repl::StorageEventType::Add) && add.item.record_id == kWand,
                  "the chosen Wand is added");
            CHECK(remove.type == static_cast<uint8_t>(repl::StorageEventType::Remove) && remove.item.record_id == kSelector,
                  "the chest is removed");
            CHECK(add.callout.has_value() && remove.callout.has_value(), "the item and the chest carry their usual popups");
        }
        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "the chest left the bag");
        bool wand = false;
        for (const svc::InventoryItem& it : h.s->inventory().items()) wand = wand || it.item_record_id == kWand;
        CHECK(wand, "the chosen item is in the bags");
    }

    // the first option: Index 0 is the default and is not on the wire; it must still be selectable
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kSelector, 903, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(903)), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.reward_windows.size() == 1, "(the window opens for the first-option test)");
        const size_t before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pc_ch, select_reward(0), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.events.size() == before + 2, "choosing index 0 sends the Add and the Remove");
        if (h.mirror.events.size() >= before + 2) {
            CHECK(h.mirror.events[before].type == static_cast<uint8_t>(repl::StorageEventType::Add) &&
                  h.mirror.events[before].item.record_id == kLongbow,
                  "the first option (Longbow) is granted");
            CHECK(h.mirror.events[before + 1].type == static_cast<uint8_t>(repl::StorageEventType::Remove) &&
                  h.mirror.events[before + 1].item.record_id == kSelector,
                  "the chest is removed");
        }
        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "the chest left the bag after index 0");
    }

    // stacked options: the table's quantity, not one
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kStacked, 906, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(906)), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.reward_windows.size() == 1, "(the stacked selector opens)");
        if (h.mirror.reward_windows.size() == 1) {
            const repl::RewardInstance& win = h.mirror.reward_windows.back();
            CHECK(win.items.size() == 3 && win.items[0].record_id == kRations && win.items[0].quantity == 10,
                  "the window shows ten Rations, the table's quantity");
            CHECK(win.items.size() == 3 && win.items[1].quantity == 5 && win.items[2].quantity == 5,
                  "... and five of each salve");
        }
        const size_t before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pc_ch, select_reward(0), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.events.size() == before + 2, "(the stacked pick sends the Add and the Remove)");
        if (h.mirror.events.size() >= before + 2) {
            CHECK(h.mirror.events[before].type == static_cast<uint8_t>(repl::StorageEventType::Add) &&
                  h.mirror.events[before].item.record_id == kRations && h.mirror.events[before].item.quantity == 10,
                  "ten Rations are granted, not one");
        }
    }

    // a cancel leaves the chest and sends nothing
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kSelector, 901, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        const size_t events_before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(901)), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.reward_windows.size() == 1, "(the window opens)");
        h.client_sends({h.client.actor(h.pc_ch, cancel_reward(), true)});
        for (int i = 0; i < 5; ++i) h.step();
        CHECK(h.mirror.events.size() == events_before && h.s->inventory().at(Bag, 4) != nullptr,
              "a cancel leaves the chest and sends nothing");
    }

    // a random coffer: no window, the rolled items in the bags and the coffer consumed
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kCoffer, 902, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        const size_t events_before = h.mirror.events.size();
        const int64_t node_before = h.s->wallet().balance(items::kNodeCurrency);
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(902)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(902)), true)});
        for (int i = 0; i < 20; ++i) h.step();
        CHECK(h.mirror.reward_windows.empty(), "a random coffer does not open the selection window");
        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "the coffer is consumed");
        size_t adds = 0, removes = 0;
        for (size_t i = events_before; i < h.mirror.events.size(); ++i) {
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Add)) ++adds;
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Remove)) ++removes;
        }
        const int64_t node_gained = h.s->wallet().balance(items::kNodeCurrency) - node_before;
        CHECK((adds == 1 && node_gained == 0) || (adds == 0 && node_gained > 0),
              "a single-pick RVR coffer grants either one item Add or Node Currency, never >=2 rewards");
        CHECK(removes == 1, "the coffer is removed");
    }
}
AOC_REGISTER_TEST(test_chests);

void test_chest_refusals() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Chest refusals: skipped (no real content.db)\n");
        return;
    }
    std::printf("Chests: a pick with no window, an index out of range, a moved chest and a full bag\n");
    constexpr int64_t kSelector = 6064634654234247330ll;
    constexpr int64_t kLongbow = 6064634654088298644ll;

    // no window open
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        rec.items = chest_worn_items(rec);
        Harness h(rec, true, true, path);
        const size_t before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pc_ch, select_reward(0), true)});
        for (int i = 0; i < 5; ++i) h.step();
        CHECK(h.mirror.events.size() == before && !h.s->failed(), "a pick with no window open changes nothing");
    }

    // an index out of range
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kSelector, 907, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(907)), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.reward_windows.size() == 1, "(the window opens for the out-of-range test)");
        const size_t before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pc_ch, select_reward(99), true)});
        for (int i = 0; i < 5; ++i) h.step();
        CHECK(h.mirror.events.size() == before && h.s->inventory().at(Bag, 4) != nullptr,
              "an index out of range grants nothing and leaves the chest");
    }

    // the chest moved before the pick
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kSelector, 908, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(908)), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.reward_windows.size() == 1, "(the window opens for the moved-chest test)");
        h.request(chest_move(h, 4, 5, guid_n(908), kSelector), h.pc_ch);
        for (int i = 0; i < 5; ++i) h.step();
        CHECK(h.s->inventory().at(Bag, 5) != nullptr, "(the chest is in slot 5 now)");
        const size_t before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pc_ch, select_reward(0), true)});
        for (int i = 0; i < 5; ++i) h.step();
        bool granted = false;
        for (const svc::InventoryItem& it : h.s->inventory().items()) granted = granted || it.item_record_id == kLongbow;
        CHECK(h.mirror.events.size() == before && !granted && h.s->inventory().at(Bag, 5) != nullptr,
              "a chest moved after its window opened grants nothing and stays");
    }

    // a full bag
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        for (int s = 0; s < 70; ++s) {
            if (s == 4) continue;
            items.push_back(make_item(Bag, s, fi::kPotion, 1000 + s, 1));
        }
        items.push_back(make_item(Bag, 4, kSelector, 909, 1));
        rec.items = items;
        Harness h(rec, true, true, path);
        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(909)), true)});
        for (int i = 0; i < 10; ++i) h.step();
        CHECK(h.mirror.reward_windows.size() == 1, "(the window opens with a full bag)");
        const size_t before = h.mirror.events.size();
        h.client_sends({h.client.actor(h.pc_ch, select_reward(0), true)});
        for (int i = 0; i < 5; ++i) h.step();
        CHECK(h.mirror.events.size() == before && h.s->inventory().at(Bag, 4) != nullptr,
              "a full bag grants nothing, sends nothing and leaves the chest");
        CHECK(h.mirror.reward_windows.size() == 1, "... and the window stays open");
    }
}
AOC_REGISTER_TEST(test_chest_refusals);

static int64_t wallet_amount_of(const std::vector<svc::WalletEntry>& entries, int64_t currency) {
    for (const svc::WalletEntry& e : entries) {
        if (e.currency_guid == currency) return e.amount;
    }
    return 0;
}

static std::vector<std::string> chest_callouts_since(const Harness& h, size_t from) {
    std::vector<std::string> out;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const auto layout = repl::fast_array_layout(pc, "CalloutQueueReplication");
    for (size_t i = from; layout && i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            const auto fields = repl::read_fast_array_fields(pc, h.got[i].content.data(), b.payload_pos + b.payload_bits, pos);
            if (!fields) continue;
            for (const repl::FastArrayField& f : *fields) {
                if (f.field != layout->field) continue;
                for (const auto& c : f.delta.changed) {
                    const auto msg = c.values.values.find(2);
                    if (msg != c.values.values.end()) {
                        if (const auto* s = msg->second.get_if<std::string>()) out.push_back(*s);
                    }
                }
            }
        }
    }
    return out;
}

static bool has_record_in_items(const std::vector<svc::InventoryItem>& items, int64_t record) {
    for (const svc::InventoryItem& it : items) {
        if (it.item_record_id == record) return true;
    }
    return false;
}

static int64_t count_record_in_items(const std::vector<svc::InventoryItem>& items, int64_t record) {
    int64_t total = 0;
    for (const svc::InventoryItem& it : items) {
        if (it.item_record_id == record) total += it.quantity;
    }
    return total;
}

namespace {

/// Minimal trade peer owned by held-trade tests for exercising world_bags_saving().
class ChestGhost : public trade::TradePeer {
public:
    explicit ChestGhost(std::string id) : id_(std::move(id)) {}
    std::string character_id() const override { return id_; }
    bool can_commit_trade() const override { return true; }
    bool collect_trade_offer(const trade::OfferSide&, std::vector<svc::InventoryItem>& out) const override {
        out.clear();
        return true;
    }
    trade::PlanError plan_trade_side(const trade::OfferSide&, const std::vector<svc::InventoryItem>&, int64_t, trade::TradeSidePlan& out) const override {
        out.persist.character_id = id_;
        return trade::PlanError::None;
    }
    trade::TradeBeforeSnapshot capture_before_trade_snapshot() const override {
        trade::TradeBeforeSnapshot before;
        before.character_id = id_;
        return before;
    }
    void apply_committed_trade(const trade::TradeSidePlan&) override {}
    void on_trade_commit_aborted() override {}
    void on_trade_commit_undecided() override {}

private:
    std::string id_;
};

class ChestHeldTrade {
public:
    explicit ChestHeldTrade(Harness& h) : h_(h) {}
    ChestHeldTrade(const ChestHeldTrade&) = delete;
    ChestHeldTrade& operator=(const ChestHeldTrade&) = delete;
    ~ChestHeldTrade() {
        let_go();
        if (!started_) return;
        trade::TradeBook& book = *h_.fx.world->trade_book();
        book.disconnect(kOne, 0, kOnePawn);
        book.disconnect(kTwo, 0, kTwoPawn);
    }

    bool start(const std::string& character_id) {
        h_.sink.on_commit = [this](const svc::CommitTradeRequest&) {
            std::unique_lock<std::mutex> lock(mu_);
            entered_ = true;
            cv_.notify_all();
            cv_.wait(lock, [this] { return released_; });
            return svc::CommitTradeResult{svc::CallStatus::Ok, false, {}};
        };
        one_ = std::make_unique<ChestGhost>(character_id);
        two_ = std::make_unique<ChestGhost>("0000000000000000000000000000c0de");
        trade::TradeBook& book = *h_.fx.world->trade_book();
        const double now = world_time_at(h_.t);
        started_ = true;
        book.connect(kOne, "Chest ghost one", kOnePawn, one_.get());
        book.connect(kTwo, "Chest ghost two", kTwoPawn, two_.get());
        const trade::PlayerStatus ready{true, false, false, false};
        book.update_status(kOne, kOnePawn, ready, now);
        book.update_status(kTwo, kTwoPawn, ready, now);
        book.update_position(kOne, kOnePawn, 0, 0, 0);
        book.update_position(kTwo, kTwoPawn, 0, 0, 0);
        if (book.request(kOne, kTwo, now) != 0) return false;
        if (!book.respond(kTwo, kOne, static_cast<uint8_t>(repl::TradeRequestResponse::Accept), now)) return false;
        const trade::ActiveTrade* active = book.active_trade(kOne);
        if (!active) return false;
        const trade::TradeGuid guid = active->guid;
        if (!book.apply_offer(kOne, guid, 1, true, {}, {}, 500)) return false;
        if (!book.lock_trade(kOne, guid, now + 3) || !book.lock_trade(kTwo, guid, now + 3)) return false;
        if (!book.confirm_trade(kOne, guid, now + 6) || !book.confirm_trade(kTwo, guid, now + 6)) return false;
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait_for(lock, std::chrono::seconds(3), [this] { return entered_; });
        return entered_;
    }

    void let_go() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            released_ = true;
        }
        cv_.notify_all();
    }

    bool wait_settled(Harness& h, const std::string& character_id) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (h.fx.world->trade_saving(character_id)) {
            if (std::chrono::steady_clock::now() > until) return false;
            h.fx.world->tick_world(world_time_at(h.t));
            h.step();
            std::this_thread::sleep_for(milliseconds(5));
        }
        return true;
    }

private:
    static constexpr trade::PlayerGuid kOne{0x6157u, 0u, 0u, 1u}, kTwo{0x6157u, 0u, 0u, 2u};
    static constexpr uint64_t          kOnePawn = 0x7b001, kTwoPawn = 0x7b002;
    Harness&                           h_;
    std::unique_ptr<ChestGhost>        one_, two_;
    std::mutex                         mu_;
    std::condition_variable            cv_;
    bool                               entered_ = false, released_ = false, started_ = false;
};

class ChestDropLatch {
public:
    explicit ChestDropLatch(Harness& h) {
        h.sink.on_drop = [st = st_](const svc::DropWorldCrateRequest&) {
            {
                std::lock_guard<std::mutex> lock(st->mu);
                st->in_call = true;
            }
            st->cv.notify_all();
            std::unique_lock<std::mutex> lock(st->mu);
            st->cv.wait(lock, [&] { return st->go; });
            return svc::DropWorldCrateResult{svc::CallStatus::Ok, false, {}};
        };
    }
    ~ChestDropLatch() { let_go(); }
    ChestDropLatch(const ChestDropLatch&) = delete;
    ChestDropLatch& operator=(const ChestDropLatch&) = delete;

    bool wait_in_call() const {
        std::unique_lock<std::mutex> lock(st_->mu);
        return st_->cv.wait_for(lock, std::chrono::seconds(3), [&] { return st_->in_call; });
    }
    void let_go() const {
        {
            std::lock_guard<std::mutex> lock(st_->mu);
            st_->go = true;
        }
        st_->cv.notify_all();
    }

private:
    struct State {
        std::mutex              mu;
        std::condition_variable cv;
        bool                    in_call = false;
        bool                    go = false;
    };
    std::shared_ptr<State> st_ = std::make_shared<State>();
};

}  // namespace

void test_coffer_gold_and_full_purse() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Coffer gold/full-purse: skipped (no real content.db)\n");
        return;
    }
    std::printf("Coffers: PTR_ONLY_Gold_Chest capped grant, callout, OwnerInfo.Currencies, atomic save, and full-purse refusal\n");
    constexpr int64_t kGoldChest = 6064634529066844169ll;  // PTR_ONLY_Gold_Chest (250,000 Gold -> 2.5B copper)

    // Gold chest with partial copper room below kMoneyCap (500,000 copper room)
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kGoldChest, 920, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 9'500'000ll}};
        Harness h(rec, true, true, path);
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t updates_before = h.mirror.currencies_updates;
        const size_t events_before = h.mirror.events.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(920)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(920)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.mirror.reward_windows.empty(), "PTR_ONLY_Gold_Chest opens without a reward-selection window");
        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "PTR_ONLY_Gold_Chest is consumed after granting copper");
        CHECK(h.s->wallet().copper() == items::kMoneyCap, "wallet copper clamps cleanly at kMoneyCap (10,000,000)");
        CHECK(h.mirror.currency_callouts.size() == callouts_before + 1 &&
                  h.mirror.currency_callouts.back().tier == items::kMoneyTier &&
                  h.mirror.currency_callouts.back().delta == 500'000ll,
              "ClientShowCurrencyCallout reports kMoneyTier with exact clamped delta (+500,000)");
        CHECK(h.mirror.currencies_updates == updates_before + 1 &&
                  h.mirror.currencies[items::kCopperCurrency] == items::kMoneyCap,
              "OwnerInfo.Currencies replicates updated copper cap");
        size_t removes = 0, adds = 0;
        for (size_t i = events_before; i < h.mirror.events.size(); ++i) {
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Remove)) ++removes;
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Add)) ++adds;
        }
        CHECK(removes == 1 && adds == 0, "gold-only coffer sends exactly one Remove event and zero Adds");
        CHECK(h.sink.inventories.size() == inv_before + 1, "gold-only coffer commits one atomic inventory+wallet save");
        if (h.sink.inventories.size() == inv_before + 1) {
            const auto& saved = h.sink.inventories.back();
            CHECK(!has_record_in_items(saved.items, kGoldChest) &&
                      wallet_amount_of(saved.wallet, items::kCopperCurrency) == items::kMoneyCap,
                  "... saved snapshot drops coffer and stores updated wallet balance");
        }
    }

    // Full purse at kMoneyCap: zero-reward gold coffer must refuse and stay intact
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kGoldChest, 921, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, items::kMoneyCap}};
        Harness h(rec, true, true, path);
        const size_t inv_before = h.sink.inventories.size();
        const size_t applied_before = h.s->item_requests_applied();
        const size_t refused_before = h.s->item_requests_refused();
        const size_t events_before = h.mirror.events.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t updates_before = h.mirror.currencies_updates;
        const size_t got_before = h.got.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(921)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(921)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) != nullptr && h.s->inventory().at(Bag, 4)->item_record_id == kGoldChest,
              "full-purse refusal keeps PTR_ONLY_Gold_Chest in bag");
        CHECK(h.s->wallet().copper() == items::kMoneyCap, "wallet stays at kMoneyCap");
        CHECK(h.s->item_requests_refused() == refused_before + 1 && h.s->item_requests_applied() == applied_before,
              "full-purse increments item_requests_refused without applying");
        CHECK(h.mirror.events.size() == events_before, "full-purse refusal sends zero storage mutations (and blocks on_item_activated fallthrough)");
        CHECK(h.mirror.currency_callouts.size() == callouts_before && h.mirror.currencies_updates == updates_before,
              "full-purse emits zero currency callouts or currency updates");
        const auto text_callouts = chest_callouts_since(h, got_before);
        CHECK(std::find(text_callouts.begin(), text_callouts.end(), "Your purse is full.") != text_callouts.end(),
              "full-purse emits centered UI callout \"Your purse is full.\" via CalloutQueueReplication");
        CHECK(h.sink.inventories.size() == inv_before, "full-purse performs zero saves");
    }
}
AOC_REGISTER_TEST(test_coffer_gold_and_full_purse);

void test_coffer_node_currency_and_relog() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Coffer node currency: skipped (no real content.db)\n");
        return;
    }
    std::printf("Coffers: single-pick Lootbox_Commission_RVR_Cull_lvl1 (+2 Node Currency + relog, Glint compression, T1 Glint) and lvl10 single-pick\n");
    constexpr int64_t kCoffer = 6064634008145100806ll;        // Lootbox_Commission_RVR_Cull_lvl1
    constexpr int64_t kCofferLvl10 = 6064634008148574215ll;   // Lootbox_Commission_RVR_Cull_lvl10
    constexpr int64_t kGlintT2Item = 6064629147780775936ll;   // Certificate_T2_Glint (Dim Glint, default quality 21)

    // 1. Pinned seed 12: single-pick selects NodeReputation_G1 -> +2 Node_Currency_Def with 0 item Adds + relog persistence.
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kCoffer, 930, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 1000}, {items::kNodeCurrency, 50}};

        Harness h(rec, true, true, path);
        h.s->set_chest_rng_for_test(12);
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t updates_before = h.mirror.currencies_updates;
        const size_t events_before = h.mirror.events.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(930)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(930)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "RVR commission coffer is consumed");
        size_t adds = 0, removes = 0;
        for (size_t i = events_before; i < h.mirror.events.size(); ++i) {
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Add)) ++adds;
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Remove)) ++removes;
        }
        CHECK(adds == 0 && removes == 1, "single-pick currency roll removes the coffer with zero item Adds");
        CHECK(h.s->wallet().balance(items::kNodeCurrency) == 52, "Node Currency balance advances from 50 to 52");
        CHECK(h.mirror.currency_callouts.size() == callouts_before + 1 &&
                  h.mirror.currency_callouts.back().tier == items::kNodeCurrencyTier &&
                  h.mirror.currency_callouts.back().delta == 2,
              "ClientShowCurrencyCallout reports kNodeCurrencyTier with delta +2");
        CHECK(h.mirror.currencies_updates == updates_before + 1 &&
                  h.mirror.currencies[items::kNodeCurrency] == 52,
              "OwnerInfo.Currencies updates Node Currency to 52");
        CHECK(h.sink.inventories.size() == inv_before + 1, "node currency + coffer consumption commit in one save");

        if (h.sink.inventories.size() == inv_before + 1) {
            const auto saved = h.sink.inventories.back();
            CHECK(!has_record_in_items(saved.items, kCoffer) &&
                      wallet_amount_of(saved.wallet, items::kNodeCurrency) == 52,
                  "saved inventory+wallet snapshot persists coffer consumption and 52 Node Currency");
            h.s->finish("quit");
            svc::Character rec2 = cyb_record();
            rec2.level = 25;
            rec2.items = saved.items;
            rec2.wallet = saved.wallet;
            Harness h2(rec2, true, true, path);
            CHECK(h2.s->wallet().balance(items::kNodeCurrency) == 52 &&
                      h2.mirror.currencies[items::kNodeCurrency] == 52,
                  "Node Currency balance persists across logout and rejoin");
        }
    }

    // 2. Pinned seed 1: single-pick rolls Glint_G1 (10x Certificate_T1_Glint) -> compressed to 1x Certificate_T2_Glint (quality 21), 0 wallet currency callouts.
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kCoffer, 931, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 1000}, {items::kNodeCurrency, 50}};

        Harness h(rec, true, true, path);
        h.s->set_chest_rng_for_test(1);
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t updates_before = h.mirror.currencies_updates;
        const size_t events_before = h.mirror.events.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(931)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(931)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "compressed-Glint RVR roll consumes coffer cleanly");
        size_t adds = 0, removes = 0;
        for (size_t i = events_before; i < h.mirror.events.size(); ++i) {
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Add)) ++adds;
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Remove)) ++removes;
        }
        const auto bag_items = h.s->inventory().items();
        int32_t t2_quality = 0;
        for (const svc::InventoryItem& it : bag_items) {
            if (it.container == R0 && it.item_record_id == kGlintT2Item) t2_quality = it.quality;
        }
        CHECK(adds == 1 && removes == 1, "compressed-Glint RVR roll grants 1 item Add and removes the coffer");
        CHECK(count_record_in_items(bag_items, kGlintT2Item) == 1 && t2_quality == 21 &&
                  count_record_in_items(bag_items, items::kGlintT1Item) == 0,
              "10x Certificate_T1_Glint compresses into 1x Certificate_T2_Glint (quality 21) in Resource0");
        CHECK(h.s->wallet().balance(items::kNodeCurrency) == 50, "compressed-Glint roll leaves Node Currency unchanged at 50");
        CHECK(h.mirror.currency_callouts.size() == callouts_before && h.mirror.currencies_updates == updates_before,
              "compressed-Glint RVR roll emits zero wallet/tier currency callouts or currency updates");
        CHECK(h.sink.inventories.size() == inv_before + 1, "compressed-Glint RVR roll saves once cleanly");
    }

    // 3. Pinned seed 5: single-pick rolls 6x Certificate_T1_Glint (under 10: stays T1), 0 wallet currency callouts.
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kCoffer, 932, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 1000}, {items::kNodeCurrency, 50}};

        Harness h(rec, true, true, path);
        h.s->set_chest_rng_for_test(5);
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t updates_before = h.mirror.currencies_updates;
        const size_t events_before = h.mirror.events.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(932)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(932)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "T1-Glint RVR roll consumes coffer cleanly");
        size_t adds = 0, removes = 0;
        for (size_t i = events_before; i < h.mirror.events.size(); ++i) {
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Add)) ++adds;
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Remove)) ++removes;
        }
        const auto bag_items = h.s->inventory().items();
        CHECK(adds == 1 && removes == 1, "T1-Glint RVR roll grants 1 item Add and removes the coffer");
        CHECK(count_record_in_items(bag_items, items::kGlintT1Item) == 6 &&
                  count_record_in_items(bag_items, kGlintT2Item) == 0,
              "6x Certificate_T1_Glint stays T1 without compression");
        CHECK(h.s->wallet().balance(items::kNodeCurrency) == 50, "T1-Glint RVR roll leaves Node Currency unchanged at 50");
        CHECK(h.mirror.currency_callouts.size() == callouts_before && h.mirror.currencies_updates == updates_before,
              "T1-Glint RVR roll emits zero currency callouts or currency updates");
        CHECK(h.sink.inventories.size() == inv_before + 1, "T1-Glint RVR roll saves once cleanly");
    }

    // 4. Lootbox_Commission_RVR_Cull_lvl10 across 20 opens: every single open produces at most 1 reward (+5 Node Currency with 0 items, or <=1 item stack with 0 Node Currency).
    {
        constexpr int kOpens = 20;
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        for (int i = 0; i < kOpens; ++i) items.push_back(make_item(Bag, i, kCofferLvl10, 933 + static_cast<uint32_t>(i), 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 1000}, {items::kNodeCurrency, 50}};

        Harness h(rec, true, true, path);
        bool every_single_pick = true;
        bool saw_node_five = false;
        bool saw_item_only = false;
        for (int i = 0; i < kOpens; ++i) {
            const size_t events_before = h.mirror.events.size();
            const int64_t node_before = h.s->wallet().balance(items::kNodeCurrency);
            h.client_sends({h.client.actor(h.pawn_ch, item_used(3, i, guid_n(933 + static_cast<uint32_t>(i))), true),
                            h.client.actor(h.pawn_ch, item_activate(3, i, guid_n(933 + static_cast<uint32_t>(i))), true)});
            for (int step = 0; step < 10; ++step) h.step();
            h.step(seconds(2));

            std::set<int64_t> added_records;
            size_t coffer_removes = 0;
            for (size_t e = events_before; e < h.mirror.events.size(); ++e) {
                if (h.mirror.events[e].type == static_cast<uint8_t>(repl::StorageEventType::Add)) {
                    added_records.insert(static_cast<int64_t>(h.mirror.events[e].item.record_id));
                }
                if (h.mirror.events[e].type == static_cast<uint8_t>(repl::StorageEventType::Remove) &&
                    static_cast<int64_t>(h.mirror.events[e].item.record_id) == kCofferLvl10) {
                    ++coffer_removes;
                }
            }
            const int64_t node_delta = h.s->wallet().balance(items::kNodeCurrency) - node_before;
            if (h.s->inventory().at(Bag, i) != nullptr || coffer_removes != 1) every_single_pick = false;
            if (node_delta == 5 && added_records.empty()) saw_node_five = true;
            else if (node_delta == 0 && added_records.size() == 1) saw_item_only = true;
            else every_single_pick = false;
        }
        CHECK(every_single_pick && saw_node_five && saw_item_only,
              "Lootbox_Commission_RVR_Cull_lvl10 grants exactly 1 reward per open (+5 Node Currency with 0 items, or 1 item with 0 currency)");
    }
}
AOC_REGISTER_TEST(test_coffer_node_currency_and_relog);

void test_coffer_carried_glint_and_overflow() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Coffer carried Glint: skipped (no real content.db)\n");
        return;
    }
    std::printf("Coffers: carried-tier Glint breakdown into Resource0, callout matching placed delta, zero OwnerInfo.Currencies pollution, and overflow\n");
    constexpr int64_t kCoffer = 6064634008145100806ll;
    constexpr int64_t kCofferTable = 6064634008916789788ll;
    constexpr int64_t kGlintT1Def = 6064629147830648834ll;
    constexpr int64_t kGlintT2Item = 6064629147780775936ll;
    constexpr int64_t kExpr27 = 2547;  // real ab_expr in content.db yielding constant 27

    auto install_glint_table = [](PlayerWorld& w) {
        const abilities::Catalog* cat = w.ability_catalog();
        if (!cat) return;
        std::map<int64_t, content::LootTable> tables;
        content::LootTable lt;
        lt.guid = kCofferTable;
        lt.name = "TestGlintCoffer";
        content::LootContainer lc;
        lc.grant = "Always";
        lc.algo = "All";
        content::LootReward lr;
        lr.currency.push_back({kGlintT1Def, kExpr27});
        lc.rewards.push_back(std::move(lr));
        lt.containers.push_back(std::move(lc));
        tables.emplace(lt.guid, std::move(lt));
        w.set_rewards_for_test(combat::RewardBook(*cat, std::move(tables), 0));
    };

    // Case 1: Empty Resource0 accepts full 27 Glint -> 2 T2 + 7 T1, callout == 27, OwnerInfo.Currencies untouched
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kCoffer, 940, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 1000}};
        Harness h(rec, true, true, path, install_glint_table);
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t updates_before = h.mirror.currencies_updates;

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(940)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(940)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        const auto bag_items = h.s->inventory().items();
        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "carried-Glint coffer is consumed");
        CHECK(count_record_in_items(bag_items, kGlintT2Item) == 2 &&
                  count_record_in_items(bag_items, items::kGlintT1Item) == 7,
              "27 carried Glint breaks down into 2 Certificate_T2_Glint + 7 Certificate_T1_Glint in bags");
        CHECK(h.mirror.currency_callouts.size() == callouts_before + 1 &&
                  h.mirror.currency_callouts.back().tier == items::kGlintTier &&
                  h.mirror.currency_callouts.back().delta == 27,
              "ClientShowCurrencyCallout reports kGlintTier with full delta 27");
        CHECK(h.mirror.currencies.count(kGlintT1Def) == 0 && h.mirror.currencies.count(items::kGlintTier) == 0 &&
                  h.mirror.currencies_updates == updates_before,
              "carried Glint does not pollute Wallet or OwnerInfo.Currencies");
        CHECK(h.sink.inventories.size() == inv_before + 1, "carried-Glint coffer commits one save");
    }

    // Case 2: Partial fit in Resource0 (only room for 3 T1 Glint) -> 2 T2 + 4 T1 overflow to pile, callout == 3
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        svc::InventoryItem glint_stack = make_item(R0, 0, items::kGlintT1Item, 700, 7);  // 7/10 T1 -> room for 3 more
        glint_stack.durability = 0.0f;  // matches Certificate_T1_Glint's real max_durability_at(1)
        items.push_back(glint_stack);
        for (int s = 1; s < 24; ++s) items.push_back(make_item(R0, s, fr::kCoal, 700 + s, 20));
        items.push_back(make_item(Bag, 4, kCoffer, 941, 1));
        rec.items = items;
        Harness h(rec, true, true, path, install_glint_table);
        const size_t callouts_before = h.mirror.currency_callouts.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(941)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(941)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        const auto bag_items = h.s->inventory().items();
        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "partial-fit Glint coffer is consumed (overflow drops to pile)");
        CHECK(count_record_in_items(bag_items, items::kGlintT1Item) == 10 &&
                  count_record_in_items(bag_items, kGlintT2Item) == 0,
              "only the 3 T1 Glint that fit enter Resource0");
        CHECK(h.mirror.currency_callouts.size() == callouts_before + 1 &&
                  h.mirror.currency_callouts.back().tier == items::kGlintTier &&
                  h.mirror.currency_callouts.back().delta == 3,
              "ClientShowCurrencyCallout reports only the 3 Glint placed in bags, excluding overflow");
    }

    // Case 3: Completely full Resource0 (0 Glint fit) -> 0 currency callouts
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        for (int s = 0; s < 24; ++s) items.push_back(make_item(R0, s, fr::kCoal, 750 + s, 20));
        items.push_back(make_item(Bag, 4, kCoffer, 942, 1));
        rec.items = items;
        Harness h(rec, true, true, path, install_glint_table);
        const size_t callouts_before = h.mirror.currency_callouts.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(942)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(942)), true)});
        for (int i = 0; i < 20; ++i) h.step();

        const auto bag_items = h.s->inventory().items();
        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "full-bag Glint coffer still opens and drops all 27 to ground pile");
        CHECK(count_record_in_items(bag_items, items::kGlintT1Item) == 0 &&
                  count_record_in_items(bag_items, kGlintT2Item) == 0,
              "no Glint enters the full Resource0 bag");
        CHECK(h.mirror.currency_callouts.size() == callouts_before, "zero Glint callouts when all carried Glint overflowed");
    }
}
AOC_REGISTER_TEST(test_coffer_carried_glint_and_overflow);

void test_coffer_in_flight_refusals() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Coffer in-flight refusals: skipped (no real content.db)\n");
        return;
    }
    std::printf("Coffers: world_bags_saving() and bags_commit_pending() refuse without consuming or falling through to item activation\n");
    constexpr int64_t kGoldChest = 6064634529066844169ll;
    constexpr int64_t kCrateItemRecord = 6064630197684338693ll;

    // 1) world_bags_saving() active from a background trade commit on the character's ID
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kGoldChest, 950, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 1000}};
        Harness h(rec, true, true, path);
        ChestHeldTrade held(h);
        const std::string cid = h.s->character_id();
        CHECK(held.start(cid) && h.s->world_bags_saving(), "(world_bags_saving is true while trade commit holds worker)");

        const size_t inv_before = h.sink.inventories.size();
        const size_t applied_before = h.s->item_requests_applied();
        const size_t refused_before = h.s->item_requests_refused();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t updates_before = h.mirror.currencies_updates;

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(950)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(950)), true)});
        for (int i = 0; i < 10; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) != nullptr && h.s->inventory().at(Bag, 4)->item_record_id == kGoldChest,
              "world_bags_saving keeps coffer intact in bag");
        CHECK(h.s->wallet().copper() == 1000, "world_bags_saving leaves copper unchanged");
        CHECK(h.s->item_requests_refused() == refused_before + 1 && h.s->item_requests_applied() == applied_before,
              "world_bags_saving refuses item use without applying");
        CHECK(h.mirror.currency_callouts.size() == callouts_before && h.mirror.currencies_updates == updates_before &&
                  h.sink.inventories.size() == inv_before,
              "world_bags_saving emits zero callouts/updates and saves nothing");

        held.let_go();
        CHECK(held.wait_settled(h, cid), "(trade commit settles)");
    }

    // 2) bags_commit_pending() active during an in-flight ground crate drop
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        svc::InventoryItem crate = make_item(Worn, items::equip::CargoHold, kCrateItemRecord, 951, 1);
        items.push_back(crate);
        items.push_back(make_item(Bag, 4, kGoldChest, 952, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 1000}};
        Harness h(rec, true, true, path);
        ChestDropLatch latch(h);
        h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
        h.settle();
        h.s->teach_ability(content::kGuidDropCrate);
        const BunchWriter trig = ability_trigger(h.s->bootstrap().setup().guids.ability, content::kGuidDropCrate, 701, 0);
        h.client_sends({h.client.actor(h.pawn_ch, trig, true)});
        for (int i = 0; i < 80; ++i) h.step();
        CHECK(latch.wait_in_call() && h.s->bags_commit_pending(), "(bags_commit_pending is true during crate drop)");

        const size_t inv_before = h.sink.inventories.size();
        const size_t refused_before = h.s->item_requests_refused();
        const size_t callouts_before = h.mirror.currency_callouts.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(952)), true),
                        h.client.actor(h.pawn_ch, item_activate(3, 4, guid_n(952)), true)});
        for (int i = 0; i < 10; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) != nullptr && h.s->inventory().at(Bag, 4)->item_record_id == kGoldChest,
              "bags_commit_pending keeps coffer intact in bag");
        CHECK(h.s->wallet().copper() == 1000, "bags_commit_pending leaves copper unchanged");
        CHECK(h.s->item_requests_refused() == refused_before + 1 &&
                  h.mirror.currency_callouts.size() == callouts_before &&
                  h.sink.inventories.size() == inv_before,
              "bags_commit_pending emits zero callouts and saves nothing");

        latch.let_go();
        for (int i = 0; i < 200 && h.s->bags_commit_pending(); ++i) {
            std::this_thread::sleep_for(milliseconds(2));
            h.step();
        }
        h.settle();
    }
}
AOC_REGISTER_TEST(test_coffer_in_flight_refusals);

void test_coffer_open_lootbox_ability_loading_and_trigger() {
    const char* path = professions_db_path();
    if (!path) {
        std::printf("Coffer Open_Lootbox loading/trigger: skipped (no real content.db)\n");
        return;
    }
    std::printf("Coffers: Open_Lootbox in ReplicatedRecordsToLoad (login + sync_item_abilities), companion ServerTriggerAbility opens once with zero ClientEndAbility\n");
    constexpr int64_t kGoldChest = 6064634529066844169ll;

    auto has_record = [](const std::vector<int64_t>& v, int64_t g) { return std::find(v.begin(), v.end(), g) != v.end(); };

    // 1. Login with a coffer in bag: Open_Lootbox is in ReplicatedRecordsToLoad (not KnownAbilities), and companion trigger opens once without ClientEndAbility.
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kGoldChest, 960, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, 9'500'000ll}};
        Harness h(rec, true, true, path);
        const bs::PlayerSetup& setup = h.s->bootstrap().setup();

        CHECK(has_record(h.mirror.records, content::kGuidOpenLootbox) &&
                  has_record(h.s->record_abilities(), content::kGuidOpenLootbox) &&
                  !has_record(h.mirror.known, content::kGuidOpenLootbox) &&
                  !has_record(h.s->known_abilities(), content::kGuidOpenLootbox),
              "login carrying a coffer lists Open_Lootbox in ReplicatedRecordsToLoad without adding to KnownAbilities");

        const svc::InventoryItem* chest = h.s->inventory().at(Bag, 4);
        CHECK(chest != nullptr, "(coffer sits in slot 4)");
        if (!chest) return;

        const size_t ends_before = h.s->ability_ends_sent();
        const size_t triggers_before = h.s->ability_triggers();
        const size_t inv_before = h.sink.inventories.size();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t events_before = h.mirror.events.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(960)), true),
                        h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, content::kGuidOpenLootbox, 810, 4, items::to_instance(*chest), 3), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) == nullptr, "ServerItemUsed + ServerTriggerAbility(Open_Lootbox) consumes the coffer");
        size_t removes = 0, adds = 0;
        for (size_t i = events_before; i < h.mirror.events.size(); ++i) {
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Remove)) ++removes;
            if (h.mirror.events[i].type == static_cast<uint8_t>(repl::StorageEventType::Add)) ++adds;
        }
        CHECK(removes == 1 && adds == 0, "companion ServerTriggerAbility does not double-open the chest");
        CHECK(h.s->wallet().copper() == items::kMoneyCap &&
                  h.mirror.currency_callouts.size() == callouts_before + 1 &&
                  h.sink.inventories.size() == inv_before + 1,
              "gold grant, callout, and single save succeed with companion Open_Lootbox trigger");
        CHECK(h.s->ability_triggers() == triggers_before + 1 &&
                  h.s->ability_ends_sent() == ends_before &&
                  h.s->item_requests_refused() == 0 &&
                  h.s->uses_refused() == 0,
              "companion ServerTriggerAbility(Open_Lootbox) is handled cleanly with zero ClientEndAbility and zero refusals");
    }

    // 2. Full purse with ServerItemUsed + ServerTriggerAbility(Open_Lootbox): keeps chest intact, sends "Your purse is full.", zero ClientEndAbility.
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        std::vector<svc::InventoryItem> items = chest_worn_items(rec);
        items.push_back(make_item(Bag, 4, kGoldChest, 961, 1));
        rec.items = items;
        rec.wallet = {{items::kCopperCurrency, items::kMoneyCap}};
        Harness h(rec, true, true, path);
        const bs::PlayerSetup& setup = h.s->bootstrap().setup();
        const svc::InventoryItem* chest = h.s->inventory().at(Bag, 4);
        CHECK(chest != nullptr, "(coffer sits in slot 4 for full-purse trigger check)");
        if (!chest) return;

        const size_t ends_before = h.s->ability_ends_sent();
        const size_t callouts_before = h.mirror.currency_callouts.size();
        const size_t got_before = h.got.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, 4, guid_n(961)), true),
                        h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, content::kGuidOpenLootbox, 811, 4, items::to_instance(*chest), 3), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, 4) != nullptr && h.s->inventory().at(Bag, 4)->item_record_id == kGoldChest,
              "full-purse with companion Open_Lootbox trigger leaves chest intact");
        CHECK(h.mirror.currency_callouts.size() == callouts_before && h.s->ability_ends_sent() == ends_before,
              "full-purse with companion trigger emits zero currency callouts and zero ClientEndAbility");
        const auto text_callouts = chest_callouts_since(h, got_before);
        CHECK(std::find(text_callouts.begin(), text_callouts.end(), "Your purse is full.") != text_callouts.end(),
              "full-purse with companion Open_Lootbox trigger emits \"Your purse is full.\" callout");
    }

    // 3. Mid-session pickup: starts without coffer (not loaded), gm_give_item + sync_item_abilities pushes Open_Lootbox, then opening succeeds cleanly.
    {
        svc::Character rec = cyb_record();
        rec.level = 25;
        rec.items = chest_worn_items(rec);
        rec.wallet = {{items::kCopperCurrency, 9'500'000ll}};
        Harness h(rec, true, true, path);
        const bs::PlayerSetup& setup = h.s->bootstrap().setup();

        CHECK(!has_record(h.mirror.records, content::kGuidOpenLootbox) &&
                  !has_record(h.s->record_abilities(), content::kGuidOpenLootbox),
              "login without coffers does not list Open_Lootbox");

        h.client_sends({h.client.actor(h.pawn_ch, actor_rpc(class_named("PlayerPawn_C"), "ServerClientIsReadyToPhaseIn", {}), true)});
        h.settle();

        const auto given = h.s->gm_give_item(h.conn, kGoldChest, 1, h.t, "test");
        CHECK(given.ok, "(gm_give_item places coffer mid-session)");
        h.settle();

        CHECK(has_record(h.s->record_abilities(), content::kGuidOpenLootbox) &&
                  has_record(h.mirror.records, content::kGuidOpenLootbox) &&
                  !has_record(h.s->known_abilities(), content::kGuidOpenLootbox),
              "sync_item_abilities dynamically pushes Open_Lootbox into ReplicatedRecordsToLoad when a coffer enters bags");

        std::optional<svc::InventoryItem> given_chest;
        for (const svc::InventoryItem& it : h.s->inventory().items()) {
            if (it.container == Bag && it.item_record_id == kGoldChest) {
                given_chest = it;
                break;
            }
        }
        CHECK(given_chest.has_value(), "(dynamic coffer sits in Backpack)");
        if (!given_chest) return;

        const int32_t slot = given_chest->slot;
        const std::string guid = given_chest->instance_guid;
        const repl::ItemInstance inst = items::to_instance(*given_chest);
        const size_t refused_before = h.s->item_requests_refused();
        const size_t uses_before = h.s->uses_refused();
        const size_t ends_before = h.s->ability_ends_sent();
        const size_t callouts_before = h.mirror.currency_callouts.size();

        h.client_sends({h.client.actor(h.pawn_ch, item_used(3, slot, guid), true),
                        h.client.actor(h.pawn_ch, trigger_with_item(setup.guids.ability, content::kGuidOpenLootbox, 812, slot, inst, 3), true)});
        for (int i = 0; i < 20; ++i) h.step();

        CHECK(h.s->inventory().at(Bag, slot) == nullptr && h.s->wallet().copper() == items::kMoneyCap &&
                  h.mirror.currency_callouts.size() == callouts_before + 1 &&
                  h.s->ability_ends_sent() == ends_before &&
                  h.s->item_requests_refused() == refused_before &&
                  h.s->uses_refused() == uses_before,
              "dynamically synced coffer opens via ServerItemUsed + Open_Lootbox trigger with zero ClientEndAbility");
    }
}
AOC_REGISTER_TEST(test_coffer_open_lootbox_ability_loading_and_trigger);
