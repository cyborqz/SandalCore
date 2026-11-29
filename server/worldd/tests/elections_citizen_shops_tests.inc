// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// Node citizenship: contributed by MrJambix in #19.
// ============================================================================
//  tests/elections_citizen_shops_tests.inc: the shops' citizenship predicates (vendor/town_shops.h)
//  (included by elections_registered.inc)
// ============================================================================

/// The shops' citizenship predicates (vendor/town_shops.h ShopFacts): Node_GetActorCityNode of the player is the node the player is a citizen of, of the shopkeeper the
/// settlement it stands in.  The two shapes the data's 210 citizen listings take, on two real nodes (content.db; skipped without it).
void test_citizen_shops() {
    std::printf("the shops' citizen-only listings\n");
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : "dist/content/content.db";
    if (!std::filesystem::exists(path)) {
        std::printf("  [skip] SKIP: no %s\n", path.c_str());
        return;
    }
    std::string error;
    const std::unique_ptr<CityNodes> nodes = CityNodes::load(path, error);
    CHECK(nodes != nullptr, "(the real city nodes load)");
    if (!nodes) return;
    // two nodes that stand inside their own zones: a shopkeeper at one's location is in it
    const CityNodeInfo* here = nullptr;
    const CityNodeInfo* other = nullptr;
    for (const CityNodeInfo& n : nodes->nodes()) {
        const CityNodeInfo* at = nodes->by_rank(nodes->node_at(n.x, n.y).node_rank);
        if (!at || at->guid != n.guid) continue;
        if (!here) here = &n;
        else if (!other) other = &n;
    }
    CHECK(here && other, "(two nodes that stand in their own zones)");
    if (!here || !other) return;
    const auto holds = [&](const std::string& expression, int64_t citizen_of) {
        aoc::worldd::vendor::ShopFacts f;
        f.nodes = nodes.get();
        f.player_x = here->x;   // the player stands at the shop, in `here`
        f.player_y = here->y;
        f.has_npc = true;
        f.npc_x = here->x;
        f.npc_y = here->y;
        f.citizen_node = citizen_of;
        const auto v = aoc::worldd::dialogue::evaluate_expression(expression, f);
        return v && v->i != 0;
    };
    // "Must be a citizen of this settlement"
    const std::string citizen_here = "Node_GetActorCityNode(GetInteractionTarget()) == Node_GetActorCityNode(GetPlayer())";
    CHECK(holds(citizen_here, here->guid), "a citizen of the shopkeeper's settlement may buy its citizens' listing");
    CHECK(!holds(citizen_here, 0), "a player who is no citizen may not, though standing in the settlement (before, anyone standing there could)");
    CHECK(!holds(citizen_here, other->guid), "nor may a citizen of another node");
    // "Must not be a citizen of <node>"
    const std::string not_citizen_of = "Node_GetActorCityNode(GetPlayer()) != $#8574414081702566619:" + std::to_string(here->guid) + "$";
    CHECK(holds(not_citizen_of, 0) && holds(not_citizen_of, other->guid), "a listing for those who are not its citizens holds for a non-citizen standing there, and another node's citizen");
    CHECK(!holds(not_citizen_of, here->guid), "... and not for its own citizen");
    CHECK(holds("Node_IsPlayerCitizenOfNode(GetPlayer(), $#8574414081702566619:" + std::to_string(here->guid) + "$)", here->guid) && !holds("Node_IsPlayerCitizen(GetPlayer())", 0),
          "Node_IsPlayerCitizenOfNode and Node_IsPlayerCitizen read the citizenship too");
}
AOC_REGISTER_TEST(test_citizen_shops);

// ---- the citizen vendor (the recipe shops milestone, step 2) ------------------------------------------------------------------------------

namespace cvf {
constexpr int64_t kShop = 6064632298155343872ll;                  // Node_Citizen_Vendor
constexpr int64_t kTypeVendorInstance = 6064630594306572335ll;    // Node_Vendor_NodeType_Scientific: the Town Hall's type vendor
constexpr int64_t kCitizenAsset = 6064632384032473093ll;          // the population asset Node_Citizen_Vendor
constexpr int64_t kScrollOffer = 6064632299630494522ll;           // the offer of the first tab's listings
constexpr int64_t kSecondChance[3] = {6064632224513916970ll, 6064632224513916986ll, 6064632224513917024ll};
}  // namespace cvf

/// A point inside the zone of `node` (its centre, or the nearest of a 5 m grid around it); false when there is none within 200 m.
static bool cvf_inside(const CityNodes& nodes, const CityNodeInfo& node, double& x, double& y) {
    for (int ring = 0; ring <= 40; ++ring) {
        for (int i = -ring; i <= ring; ++i) {
            for (int j = -ring; j <= ring; ++j) {
                if (std::max(std::abs(i), std::abs(j)) != ring) continue;
                const double px = node.x + i * 500.0, py = node.y + j * 500.0;
                if (nodes.node_at(px, py).node_rank == node.rank) {
                    x = px;
                    y = py;
                    return true;
                }
            }
        }
    }
    return false;
}

/// The city nodes and the shops of the real content.db, and the citizen vendor's first tab; false (counted) when they do not read.
static bool cvf_load(const std::string& path, std::unique_ptr<CityNodes>& nodes, aoc::worldd::content::VendorData& data, int64_t& tab0) {
    std::string error;
    nodes = CityNodes::load(path, error);
    CHECK(nodes != nullptr, "(the real city nodes load)");
    if (!nodes) return false;
    auto db = aoc::worldd::content::ContentDb::open(path, error);
    CHECK(db.has_value(), "(the real content.db opens)");
    if (!db) return false;
    auto loaded = db->vendor_data(error);
    CHECK(loaded.has_value(), "(the shops read)");
    if (!loaded) return false;
    data = std::move(*loaded);
    const auto def = data.defs.find(cvf::kShop);
    CHECK(def != data.defs.end() && def->second.name == "Node_Citizen_Vendor" && def->second.inventories.size() == 29, "(the citizen vendor has its 29 tabs)");
    if (def == data.defs.end() || def->second.inventories.empty()) return false;
    tab0 = def->second.inventories[0];
    return true;
}

/// Node_GetNodeType, the node's ENodeType as the data compares it: its number, with its name as an enum text.  The 12 recipe rows of the citizen vendor's first tab read it (each node
/// type holds 3 of them), and the tab's own rule is the citizenship.
void test_citizen_vendor_node_type() {
    std::printf("the citizen vendor: Node_GetNodeType, and the 12 recipe rows of its first tab at a node of each type\n");
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : "dist/content/content.db";
    if (!std::filesystem::exists(path)) {
        std::printf("  [skip] SKIP: no %s\n", path.c_str());
        return;
    }
    std::unique_ptr<CityNodes> nodes;
    aoc::worldd::content::VendorData data;
    int64_t tab0 = 0;
    if (!cvf_load(path, nodes, data, tab0)) return;
    using aoc::worldd::dialogue::ExprValue;
    struct Expect {
        const char*      node;
        int              type;
        const char*      text;
        std::vector<int> rows;   // the listings of tab 0 whose own rule holds there
    };
    const Expect expect[] = {{"Joeva", 1, "ENodeType::Scientific", {9, 10, 11}}, {"Halcyon", 2, "ENodeType::Divine", {0, 1, 2}}, {"Winstead", 3, "ENodeType::Martial", {3, 4, 5}},
                             {"New Aela", 4, "ENodeType::Economic", {6, 7, 8}}};
    for (const Expect& e : expect) {
        const CityNodeInfo* n = nodes->by_name(e.node);
        CHECK(n != nullptr && n->type == e.type, (std::string("(") + e.node + " is a node of type " + std::to_string(e.type) + ")").c_str());
        double x = 0, y = 0;
        if (!n || !cvf_inside(*nodes, *n, x, y)) {
            CHECK(false, (std::string("(a shopkeeper can stand in ") + e.node + "'s zone)").c_str());
            continue;
        }
        aoc::worldd::vendor::ShopFacts f;
        f.nodes = nodes.get();
        f.player_x = x;
        f.player_y = y;
        f.has_npc = true;
        f.npc_x = x;
        f.npc_y = y;
        f.citizen_node = n->guid;
        const auto direct = f.call("Node_GetNodeType", {ExprValue::of(n->guid)});
        CHECK(direct && direct->i == e.type && direct->text == e.text, (std::string("Node_GetNodeType of ") + e.node + " is " + e.text + " (" + std::to_string(e.type) + ")").c_str());
        // the rows of the first tab: the tab's rule is the citizenship, each listing's own rule is its node type
        std::vector<int> holding;
        for (int ord = 0; ord < 12; ++ord) {
            const auto preds = data.predicates.find({tab0, ord});
            bool all = preds != data.predicates.end() && !preds->second.empty();
            if (all) {
                for (const auto& p : preds->second) {
                    const auto v = aoc::worldd::dialogue::evaluate_expression(p.expression, f);
                    all = all && v && v->i != 0;
                }
            }
            if (all) holding.push_back(ord);
        }
        CHECK(holding == e.rows, (std::string("at ") + e.node + " the rows that hold are the three of its type").c_str());
        const auto tab_rule = data.predicates.find({tab0, -1});
        bool citizen_holds = tab_rule != data.predicates.end() && !tab_rule->second.empty(), stranger_holds = citizen_holds;
        if (tab_rule != data.predicates.end()) {
            for (const auto& p : tab_rule->second) {
                const auto yes = aoc::worldd::dialogue::evaluate_expression(p.expression, f);
                citizen_holds = citizen_holds && yes && yes->i != 0;
                f.citizen_node = 0;
                const auto no = aoc::worldd::dialogue::evaluate_expression(p.expression, f);
                stranger_holds = stranger_holds && no && no->i != 0;
                f.citizen_node = n->guid;
            }
        }
        CHECK(citizen_holds && !stranger_holds && tab_rule->second.front().failure == "Must be a citizen of this settlement",
              "the tab's rule holds for a citizen of the node and not for a stranger, and says \"Must be a citizen of this settlement\"");
    }
    // what answers nothing: a node the world does not have, no node, a call with the wrong number of arguments (the rule then does not hold)
    aoc::worldd::vendor::ShopFacts f;
    f.nodes = nodes.get();
    CHECK(!f.call("Node_GetNodeType", {ExprValue::of(1234567)}).has_value() && !f.call("Node_GetNodeType", {ExprValue::of(0)}).has_value(), "an unknown node and node 0 have no type");
    CHECK(!f.call("Node_GetNodeType", {}).has_value() && !f.call("Node_GetNodeType", {ExprValue::of(1), ExprValue::of(2)}).has_value(), "a call with no argument or with two has no value");
    aoc::worldd::vendor::ShopFacts none;   // no registry at all
    CHECK(!none.call("Node_GetNodeType", {ExprValue::of(1)}).has_value(), "with no node registry it has no value");
    CHECK(!aoc::worldd::dialogue::evaluate_expression("Node_GetNodeType(1234567) == (ENodeType::Scientific)", f).has_value(), "a rule that asks the type of an unknown node does not evaluate: it does not hold");
    // a node of the Default type answers its own name, and holds none of the 12 rows
    const CityNodeInfo* plain = nullptr;
    for (const CityNodeInfo& n : nodes->nodes()) {
        if (n.type == 0 && !plain) plain = &n;
    }
    const auto plain_type = plain ? f.call("Node_GetNodeType", {ExprValue::of(plain->guid)}) : std::nullopt;
    CHECK(plain_type && plain_type->i == 0 && plain_type->text == "ENodeType::Default", "a node of the Default type answers ENodeType::Default");
}
AOC_REGISTER_TEST(test_citizen_vendor_node_type);

/// The shop: switched on, linked from the Town Hall's type vendor, and the price of its recipes in node currency (the price and the node's goods tax, the client's rounding).
void test_citizen_vendor_prices_in_node_currency() {
    std::printf("the citizen vendor is an open shop and quotes node currency: the price and the node's goods tax, whole carts, one currency per cart\n");
    const char* env = std::getenv("AOC_CONTENT_DB");
    const std::string path = env && *env ? env : "dist/content/content.db";
    if (!std::filesystem::exists(path)) {
        std::printf("  [skip] SKIP: no %s\n", path.c_str());
        return;
    }
    std::unique_ptr<CityNodes> nodes;
    aoc::worldd::content::VendorData data;
    int64_t tab0 = 0;
    if (!cvf_load(path, nodes, data, tab0)) return;
    namespace cvv = aoc::worldd::vendor;
    namespace cvi = aoc::worldd::items;
    using Cart = aoc::protocol::repl::VendorPurchaseCart;
    const auto cart_of = [](std::vector<std::pair<int64_t, int32_t>> lines) {
        Cart c;
        c.vendor = cvf::kShop;
        for (const auto& [item, quantity] : lines) c.items.push_back({item, quantity, std::nullopt, cvf::kScrollOffer});
        return c;
    };
    const cvv::TownShops::Holds all_hold = [](const aoc::worldd::content::VendorPredicateRow&) { return true; };
    const cvv::TownShops::Holds none_hold = [](const aoc::worldd::content::VendorPredicateRow&) { return false; };
    const cvv::TownShops shops(data);
    CHECK(shops.is_open(cvf::kShop), "Node_Citizen_Vendor is one of the open shops");
    CHECK(shops.shop_of(cvf::kTypeVendorInstance, 0) == cvf::kShop && shops.shop_of(0, cvf::kCitizenAsset) == cvf::kShop, "the Town Hall's type vendor (its instance) and the citizen vendor's own asset open it");
    const cvv::TaxRate rate = shops.default_rate(cvf::kShop);
    CHECK(rate.found && rate.percent == 0.5f && rate.flat == 0, "its tax is the default goods tax: 50 percent");
    // the three recipes of Second Chance, alone and together
    for (int i = 0; i < 3; ++i) {
        const int64_t base[3] = {480, 1280, 2080};
        const cvv::TownShops::Quote q = shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[i], 1}}), rate, all_hold);
        CHECK(q.ok && q.currency == cvi::kNodeCurrencyTier && q.total == base[i] + base[i] / 2 && q.lines.size() == 1 && q.lines[0].unit == q.total,
              (std::string("a Second Chance recipe at ") + std::to_string(base[i]) + " is quoted in node currency at " + std::to_string(base[i] + base[i] / 2)).c_str());
    }
    const cvv::TownShops::Quote three = shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 3}}), rate, all_hold);
    const cvv::TownShops::Quote all = shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 1}, {cvf::kSecondChance[1], 1}, {cvf::kSecondChance[2], 1}}), rate, all_hold);
    CHECK(three.ok && three.total == 3 * 720 && all.ok && all.total == 720 + 1920 + 3120 && all.lines.size() == 3, "three of one cost 3 x 720, one of each 720 + 1,920 + 3,120");
    // a mayor's rate (25 percent and 7 flat) and none at all
    const cvv::TaxRate mayor{0.25f, 7, true};
    const cvv::TownShops::Quote at_mayor = shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 1}}), mayor, all_hold);
    const cvv::TownShops::Quote untaxed = shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 1}}), cvv::TaxRate{}, all_hold);
    CHECK(at_mayor.ok && at_mayor.total == 607 && untaxed.ok && untaxed.total == 480, "at the mayor's rate 480 costs 480 + ceil(120 + 7) = 607, and with no tax row 480");
    // what is refused: a listing whose rules do not hold, an item the shop does not list, a line with no offer, a quantity of 0
    const cvv::TownShops::Quote locked = shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 1}}), rate, none_hold);
    CHECK(!locked.ok && locked.refusal.find("not for sale to this player") != std::string::npos && locked.total == 0 && locked.lines.empty(), "a listing whose rules do not hold is refused whole");
    Cart no_offer = cart_of({{cvf::kSecondChance[0], 1}});
    no_offer.items[0].optional_b.reset();
    CHECK(!shops.quote(cvf::kShop, no_offer, rate, all_hold).ok, "a line that does not name the listing's offer is refused");
    CHECK(!shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 0}}), rate, all_hold).ok && !shops.quote(cvf::kShop, cart_of({{1234, 1}}), rate, all_hold).ok,
          "a quantity of 0 and an item the shop does not list are refused");
    // one currency to a cart: a listing made one in money makes a cart that holds a node currency recipe too refused whole; the largest quantity of node currency
    aoc::worldd::content::VendorData copy = data;
    for (aoc::worldd::content::VendorPriceRow& row : copy.prices[cvf::kShop][cvf::kSecondChance[1]]) row.currency = cvi::kMoneyTier;
    const cvv::TownShops mixed(copy);
    const cvv::TownShops::Quote one_money = mixed.quote(cvf::kShop, cart_of({{cvf::kSecondChance[1], 1}}), rate, all_hold);
    const cvv::TownShops::Quote both = mixed.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 1}, {cvf::kSecondChance[1], 1}}), rate, all_hold);
    const cvv::TownShops::Quote both_reversed = mixed.quote(cvf::kShop, cart_of({{cvf::kSecondChance[1], 1}, {cvf::kSecondChance[0], 1}}), rate, all_hold);
    CHECK(one_money.ok && one_money.currency == cvi::kMoneyTier, "(a listing in money quotes in money)");
    CHECK(!both.ok && both.refusal.find("mixes two") != std::string::npos && !both_reversed.ok && both_reversed.refusal.find("mixes two") != std::string::npos,
          "a cart of a node currency listing and a money one is refused whole, whichever comes first");
    aoc::worldd::content::VendorData dear = data;
    for (aoc::worldd::content::VendorPriceRow& row : dear.prices[cvf::kShop][cvf::kSecondChance[0]]) row.price = cvi::kNodeCurrencyCap;
    const cvv::TownShops dear_shops(dear);
    const cvv::TownShops::Quote with_tax = dear_shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 1}}), rate, all_hold);
    CHECK(!with_tax.ok && with_tax.refusal.find("more than can be held") != std::string::npos, "a price that with its tax is over the largest quantity of node currency is refused");
    const cvv::TownShops::Quote at_cap = dear_shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 1}}), cvv::TaxRate{}, all_hold);
    const cvv::TownShops::Quote over_cap = dear_shops.quote(cvf::kShop, cart_of({{cvf::kSecondChance[0], 2}}), cvv::TaxRate{}, all_hold);
    CHECK(at_cap.ok && at_cap.total == cvi::kNodeCurrencyCap && !over_cap.ok && over_cap.refusal.find("more than can be held") != std::string::npos,
          "a cart that costs exactly the largest quantity is quoted and two of them are refused");
}
AOC_REGISTER_TEST(test_citizen_vendor_prices_in_node_currency);
