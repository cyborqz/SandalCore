// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_node_helpers.cpp: compiled Glint and node helpers for split registered items-session TUs
// ============================================================================
#include "items_session_glint_helpers.h"
#include "items_session_node_path_helpers.h"

namespace {

std::string gc_trace_local(const std::vector<repl::RpcCall>& calls) {
    std::string out;
    const auto add = [&out](const std::string& part) { out += (out.empty() ? "" : " | ") + part; };
    const auto name_of = [](int64_t record) -> std::string {
        for (size_t k = 0; k < 6; ++k) {
            if (record == gc::kKinds[k]) return gc::kNames[k];
        }
        if (record == gc::kTaxVoucher) return "Voucher";
        if (record == gc::kCrate) return "Crate";
        if (record == gc::kCoal) return "Coal";
        if (record == gc::kPross) return "Pross";
        if (record == gc::kRaven) return "Raven";
        if (record == gc::kCertificate) return "Certificate";
        return "#" + std::to_string(record);
    };
    for (const repl::RpcCall& c : calls) {
        if (!c.rpc) continue;
        const std::string n = c.rpc->name;
        if (n == "ClientShowCurrencyCallout") {
            const int64_t tier = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "CurrencyTierDefGuid"), 0).value_or(0);
            const int64_t delta = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "Delta"), 0).value_or(0);
            add(std::string("callout ") + (tier == items::kGlintTier ? "Glint" : tier == items::kMoneyTier ? "Money" : "?") + " " + std::to_string(delta));
        } else if (n == "ClientReceiveStorageEvent" && c.decoded) {
            const auto ev = repl::parse_storage_event(c);
            if (!ev || ev->targets.empty() || ev->targets[0].slots.empty()) continue;
            const bool remove = ev->type == static_cast<uint8_t>(repl::StorageEventType::Remove);
            add(std::string(remove ? "R:" : ev->callout.has_value() ? "A*:" : "A:") + name_of(static_cast<int64_t>(ev->item.record_id)) + " x" + std::to_string(ev->targets[0].slots[0].count));
        }
    }
    return out;
}

std::vector<repl::RpcCall> gcs_chain_calls_local(const Harness& h, size_t i) {
    std::vector<repl::RpcCall> out;
    if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) return out;
    const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
    if (!blocks) return out;
    for (const auto& b : *blocks) {
        if (!b.header.is_actor || b.header.has_rep_layout) continue;
        size_t p = b.payload_pos;
        auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
        if (calls) {
            for (auto& c : *calls) out.push_back(std::move(c));
        }
    }
    return out;
}

struct GcKindsLocal {
    bool remove = false, callout = false, add = false;
};

GcKindsLocal gcs_kinds_local(const std::string& trace) {
    GcKindsLocal k;
    for (size_t at = 0; at < trace.size();) {
        const size_t end = std::min(trace.find(" | ", at), trace.size());
        const std::string call = trace.substr(at, end - at);
        if (call.rfind("R:", 0) == 0) k.remove = true;
        else if (call.rfind("callout", 0) == 0) k.callout = true;
        else if (call.rfind("A:", 0) == 0 || call.rfind("A*:", 0) == 0) k.add = true;
        at = end + 3;
    }
    return k;
}

std::string gcf_kind_name_local(int64_t record) {
    for (size_t k = 0; k < 6; ++k) {
        if (record == gc::kKinds[k]) return gc::kNames[k];
    }
    return "#" + std::to_string(record);
}

int64_t gcf_mirror_value_local(const Harness& h, int64_t* dim = nullptr) {
    int64_t value = 0;
    if (dim) *dim = 0;
    for (const auto& [key, item] : h.mirror.storage) {
        for (size_t k = 0; k < 6; ++k) {
            if (static_cast<int64_t>(item.record_id) == gc::kKinds[k]) value += static_cast<int64_t>(item.quantity) * gc::kValue[k];
        }
        if (dim && static_cast<int64_t>(item.record_id) == gc::kKinds[1]) *dim += item.quantity;
    }
    return value;
}

int64_t gcf_remembered_value_local(const Harness& h, int64_t* dim = nullptr) {
    int64_t value = 0;
    if (dim) *dim = 0;
    for (int st = 0; st <= 5; ++st) {
        for (int slot = 0; slot < 200; ++slot) {
            const repl::ItemInstance* r = h.s->bootstrap().item_at(static_cast<bootstrap::ItemStorage>(st), slot);
            if (!r || !r->has_item) continue;
            for (size_t k = 0; k < 6; ++k) {
                if (static_cast<int64_t>(r->record_id) == gc::kKinds[k]) value += static_cast<int64_t>(r->quantity) * gc::kValue[k];
            }
            if (dim && static_cast<int64_t>(r->record_id) == gc::kKinds[1]) *dim += r->quantity;
        }
    }
    return value;
}

std::vector<std::string> gcf_apply_strict_local(GcfModel& m, const std::vector<repl::ItemStorageEvent>& events, const bootstrap::SessionGuids& guids) {
    std::vector<std::string> bad;
    int n = 0;
    for (const repl::ItemStorageEvent& ev : events) {
        ++n;
        if (ev.targets.size() != 1 || ev.targets[0].slots.size() != 1) {
            bad.push_back("event " + std::to_string(n) + " has odd targets");
            continue;
        }
        const int storage = Mirror::storage_of(guids, ev.targets[0].object);
        const repl::StorageEventSlot& sl = ev.targets[0].slots[0];
        const std::pair<int, int> key{storage, sl.slot};
        const auto at = m.find(key);
        const std::string where = "event " + std::to_string(n) + " " + gcf_kind_name_local(static_cast<int64_t>(ev.item.record_id)) + " @" + std::to_string(storage) + "/" + std::to_string(sl.slot);
        if (ev.type == static_cast<uint8_t>(repl::StorageEventType::Add)) {
            if (at != m.end()) {
                if (at->second.record_id != ev.item.record_id || at->second.quality != ev.item.quality) bad.push_back(where + ": Add into a slot that holds another item");
                else at->second.quantity += static_cast<uint32_t>(sl.count);
            } else {
                repl::ItemInstance it = ev.item;
                it.quantity = static_cast<uint32_t>(sl.count);
                m[key] = it;
            }
        } else if (ev.type == static_cast<uint8_t>(repl::StorageEventType::Remove)) {
            if (at == m.end()) bad.push_back(where + ": Remove from an empty slot");
            else if (!(at->second.guid == ev.item.guid)) bad.push_back(where + ": Remove names another instance than the slot holds");
            else if (sl.count < 1 || static_cast<uint32_t>(sl.count) > at->second.quantity) bad.push_back(where + ": Remove of " + std::to_string(sl.count) + " from a stack of " + std::to_string(at->second.quantity));
            else {
                at->second.quantity -= static_cast<uint32_t>(sl.count);
                if (at->second.quantity == 0) m.erase(at);
            }
        }
    }
    return bad;
}

std::string gcf_diff_local(const GcfModel& m, const PlayerSession& s) {
    std::string out;
    std::map<std::pair<int, int>, svc::InventoryItem> server;
    for (const svc::InventoryItem& it : s.inventory().items()) server[{static_cast<int>(bootstrap::item_storage_of(it.container)), it.slot}] = it;
    for (const auto& [key, it] : server) {
        const auto c = m.find(key);
        if (c == m.end()) out += gcf_kind_name_local(it.item_record_id) + "@" + std::to_string(key.first) + "/" + std::to_string(key.second) + " server x" + std::to_string(it.quantity) + " client none; ";
        else if (static_cast<int64_t>(c->second.record_id) != it.item_record_id || items::guid_hex(c->second.guid) != it.instance_guid || static_cast<int64_t>(c->second.quantity) != it.quantity) {
            out += gcf_kind_name_local(it.item_record_id) + "@" + std::to_string(key.first) + "/" + std::to_string(key.second) + " server x" + std::to_string(it.quantity) + " client x" + std::to_string(c->second.quantity) + "; ";
        }
    }
    for (const auto& [key, it] : m) {
        if (!server.count(key)) out += gcf_kind_name_local(static_cast<int64_t>(it.record_id)) + "@" + std::to_string(key.first) + "/" + std::to_string(key.second) + " client x" + std::to_string(it.quantity) + " server none; ";
    }
    return out;
}

}  // namespace

std::vector<svc::InventoryItem> gc_bags(const std::vector<gc::Stack>& stacks) {
    Harness probe(tls_character(0, {}, {}, "cyb", 100000, 10), true, true, ws_real_db());
    std::vector<svc::InventoryItem> out;
    if (!probe.s) return out;
    items::Inventory inv = probe.s->inventory();
    const items::ContentItemCatalog catalog(*probe.fx.content);
    for (const gc::Stack& s : stacks) {
        std::string error;
        const auto rec = probe.fx.content->item(s.record, error);
        if (!rec) {
            std::printf("  [FAIL] the item %lld is not in content.db: %s\n", static_cast<long long>(s.record), error.c_str());
            ++g_fail;
            continue;
        }
        svc::InventoryItem it;
        it.container = Bag;
        it.item_record_id = s.record;
        it.quantity = s.quantity;
        it.quality = std::max(1, rec->default_quality);
        it.durability = rec->max_durability_at(it.quality);
        it.created_at_ms = 1'771'299'474'000ll;
        it.instance_guid = inv.fresh_guid();
        const items::Outcome o = s.slot >= 0 ? inv.add_at(R0, s.slot, it, catalog) : inv.grant({it}, catalog);
        if (!o.ok) {
            std::printf("  [FAIL] the test bags cannot take item %lld x%d: %s\n", static_cast<long long>(s.record), s.quantity, o.refusal.c_str());
            ++g_fail;
        }
    }
    for (const svc::InventoryItem& it : inv.items()) {
        if (it.container != svc::ItemContainer::Equipment) out.push_back(it);
    }
    return out;
}

int64_t gc_value(const PlayerSession& s) {
    int64_t v = 0;
    for (size_t k = 0; k < 6; ++k) v += s.inventory().count_of(gc::kKinds[k]) * gc::kValue[k];
    return v;
}

int64_t gc_held(const PlayerSession& s, size_t kind) { return s.inventory().count_of(gc::kKinds[kind]); }

void gc_link_shop(Harness& h) {
    std::string error;
    auto data = h.fx.content->vendor_data(error);
    if (!data) {
        std::printf("  [FAIL] the shops do not read: %s\n", error.c_str());
        ++g_fail;
        return;
    }
    data->asset_links[gc::kAsset] = gc::kTownHall;
    h.fx.world->set_town_shops(vendor::TownShops(std::move(*data)));
}

std::vector<GcStep> gcs_play(Harness& h, int ms) {
    std::vector<GcStep> out;
    size_t seen = h.got.size();
    int quiet = 0;
    for (int at = 20; (at <= ms || quiet < 3) && at <= ms + 5000; at += 20) {
        h.step();
        const bool grew = h.got.size() > seen;
        GcStep step;
        step.at_ms = at;
        std::vector<repl::RpcCall> all;
        for (; seen < h.got.size(); ++seen) {
            std::vector<repl::RpcCall> calls = gcs_chain_calls_local(h, seen);
            const std::string text = gc_trace_local(calls);
            if (!text.empty()) step.chains.push_back(text);
            for (repl::RpcCall& c : calls) all.push_back(std::move(c));
        }
        step.trace = gc_trace_local(all);
        quiet = (!grew && h.s->join_pending() == 0 && h.s->replies_pending() == 0) ? quiet + 1 : 0;
        if (!step.trace.empty()) out.push_back(std::move(step));
    }
    return out;
}

std::string gcs_steps_text(const std::vector<GcStep>& steps) {
    std::string out;
    for (const GcStep& st : steps) {
        out += (out.empty() ? "" : " ; ") + std::string("@") + std::to_string(st.at_ms) + " ms [";
        for (size_t i = 0; i < st.chains.size(); ++i) out += (i ? " || " : "") + st.chains[i];
        out += "]";
    }
    return out;
}

std::string gcs_split_problems(const std::vector<GcStep>& steps) {
    std::string out;
    int last_remove = -1, first_after = -1;
    for (size_t i = 0; i < steps.size(); ++i) {
        const GcKindsLocal k = gcs_kinds_local(steps[i].trace);
        if (k.remove) last_remove = static_cast<int>(i);
        if ((k.callout || k.add) && first_after < 0) first_after = static_cast<int>(i);
        if (k.remove && (k.callout || k.add)) out += "the step at " + std::to_string(steps[i].at_ms) + " ms holds a Remove together with the callout or an Add; ";
    }
    if (last_remove < 0) out += "no Remove was sent; ";
    if (first_after < 0) out += "no callout or Add was sent; ";
    if (last_remove >= 0 && first_after >= 0) {
        if (last_remove > first_after) {
            out += "a Remove comes after the callout or an Add; ";
        } else if (last_remove < first_after) {
            const int gap = steps[static_cast<size_t>(first_after)].at_ms - steps[static_cast<size_t>(last_remove)].at_ms;
            if (gap != 40) out += "the callout and the Adds come " + std::to_string(gap) + " ms after the last Remove, not 40; ";
        }
        if (steps[static_cast<size_t>(first_after)].trace.rfind("callout", 0) != 0) out += "the callout is not the first call of its step; ";
    }
    return out;
}

void gcs_check_views(Harness& h, GcfModel model, size_t from, int64_t value, int64_t dim, const char* what) {
    std::string broken;
    for (const std::string& b : gcf_apply_strict_local(model, ws_storage_events_since(h, from), h.s->bootstrap().setup().guids)) broken += b + "; ";
    CHECK(broken.empty(), (std::string(what) + ": every event follows the client's own rules [" + broken + "]").c_str());
    const std::string diff = gcf_diff_local(model, *h.s);
    CHECK(diff.empty(), (std::string(what) + ": a client rebuilt from the events holds what the bags hold [" + diff + "]").c_str());
    int64_t mirror_dim = 0, remembered_dim = 0;
    const int64_t mirror_value = gcf_mirror_value_local(h, &mirror_dim), remembered_value = gcf_remembered_value_local(h, &remembered_dim);
    CHECK(gc_value(*h.s) == value && gc_held(*h.s, 1) == dim && mirror_value == value && mirror_dim == dim && remembered_value == value && remembered_dim == dim,
          (std::string(what) + ": the bags, the test client and the remembered copy hold " + std::to_string(value) + " Glint with " + std::to_string(dim) + " Dim [" + std::to_string(gc_value(*h.s)) + ", " +
           std::to_string(mirror_value) + ", " + std::to_string(remembered_value) + "]").c_str());
}

nsh::Data* nsh_data() {
    static nsh::Data data;
    static bool tried = false;
    if (tried) return data.nodes ? &data : nullptr;
    tried = true;
    const char* path = ws_real_db();
    if (!path) return nullptr;
    std::string error;
    data.nodes = world::CityNodes::load(path, error);
    if (!data.nodes) {
        std::printf("  [FAIL] the city nodes do not load: %s\n", error.c_str());
        ++g_fail;
        return nullptr;
    }
    data.nodes->apply_snapshot({{nsh::kJoeva, 4, 0, 0}});
    data.rules = world::CitizenshipRules::load(path, error);
    data.election_rules = world::ElectionRules::load(path, error);
    auto db = content::ContentDb::open(path, error);
    if (db) {
        if (auto dialogue = db->dialogue_data(error)) data.book.emplace(std::move(*dialogue));
    }
    if (!data.rules || !data.book) {
        std::printf("  [FAIL] the citizenship rules or the conversations do not read: %s\n", error.c_str());
        ++g_fail;
        return nullptr;
    }
    return &data;
}

svc::Character nsh_character(int64_t glint, int32_t vouchers, int level) {
    std::vector<svc::InventoryItem> items;
    if (glint > 0) items.push_back(make_item(ItemContainer::Resource0, 0, items::kGlintT1Item, 700, static_cast<int32_t>(glint)));
    if (vouchers > 0) items.push_back(make_item(Bag, 0, nsh::kVoucher, 701, vouchers));
    svc::Character c = tls_character(0, {}, std::move(items), "cyb", 100000, level);
    c.has_position = true;
    c.position = {nsh::kJoevaX, nsh::kJoevaY, nsh::kJoevaZ, 0};
    return c;
}

NshSheriff nsh_prepare(Harness& h, nsh::Data& d, aoc::worldd::tests::FakeNodeStore* store, const world::NodeStateWriter::Config& writer) {
    NshSheriff out;
    h.fx.world->set_city_nodes(d.nodes.get());
    h.fx.world->set_citizenship_rules(*d.rules);
    if (store) h.fx.world->set_node_state_api(store, writer);
    h.fx.world->set_elections(d.election_rules.value_or(world::ElectionRules{}), "");
    h.fx.world->set_dialogue(dl::Book(*d.book));
    tls_apply_shops(h);
    std::string error;
    const auto captured = spawns::CapturedData::load(error);
    const spawns::OpenTemplate* t = captured ? captured->template_for(spawns::kGmVendorArchetype) : nullptr;
    if (!t) {
        std::printf("  [FAIL] no vendor template for the Sheriff: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    spawns::InstanceParams p;
    p.x = nsh::kJoevaX + 300;
    p.y = nsh::kJoevaY;
    p.z = nsh::kJoevaZ;
    p.server_id = kServerId;
    p.seed = 0x5151u;
    auto w = spawns::instantiate(*t, [&] { return h.fx.guids.next(); }, p, error);
    if (!w) {
        std::printf("  [FAIL] the Sheriff does not instantiate: %s\n", error.c_str());
        ++g_fail;
        return out;
    }
    w->npc.is_gm_vendor = false;
    w->npc.vendor_guid = 0;
    w->npc.asset_guid = 0;
    w->npc.instance_guid = 0;
    w->npc.dialogue_root = nsh::kRoot;
    w->npc.name = "Sheriff of Joeva";
    world::allow_inputs(w->actor);
    out.component = w->npc.interact_component;
    out.id = w->id;
    if (!h.fx.world->registry().add(std::move(*w))) {
        std::printf("  [FAIL] the registry refuses the Sheriff\n");
        ++g_fail;
        return out;
    }
    ws_phase_in(h);
    return out;
}

BunchWriter nsh_choice(int64_t node, int32_t index) {
    repl::DialogueResponse r;
    r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::Choice);
    r.node = node;
    r.node_type_id = repl::kDialogueNodeTypeId;
    r.choice_index = index;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
    const auto params = rpc ? repl::dialogue_response_params(*rpc, r) : std::nullopt;
    return params ? actor_rpc(pc, "ServerSelectDialogueChoice", *params) : BunchWriter();
}

bool nsh_talk(Harness& h, const NshSheriff& s) {
    h.t += milliseconds(300);
    h.request(ws_interact(s.component), h.pawn_ch);
    return h.s->talk().open() && h.s->talk().state().shown_node == nsh::kLines;
}

NshCallout nsh_callout_since(const Harness& h, size_t from) {
    NshCallout out;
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
                if (f.field != layout->field || f.delta.changed.empty()) continue;
                const auto& v = f.delta.changed[0].values.values;
                const auto msg = v.find(2), type = v.find(8), size = v.find(7);
                out.seen = true;
                if (msg != v.end() && msg->second.get_if<std::string>()) out.text = *msg->second.get_if<std::string>();
                if (type != v.end() && type->second.get_if<uint64_t>()) out.type = *type->second.get_if<uint64_t>();
                if (size != v.end() && size->second.get_if<int64_t>()) out.point_size = *size->second.get_if<int64_t>();
                return out;
            }
        }
    }
    return out;
}

int64_t nsh_vouchers(const PlayerSession& s) { return s.inventory().count_of(nsh::kVoucher); }
int64_t nsh_glint(const PlayerSession& s) { return s.inventory().count_of(items::kGlintT1Item); }

void nsh_send_rate(Harness& h, const std::string& tag, float percent) {
    h.t += milliseconds(500);
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSetTaxOverride");
    repl::RpcParams p;
    repl::NodeTaxDetails details;
    details.node = nsh::kJoeva;
    repl::NodeTaxEntry e;
    e.tag = tag;
    e.tax_percent = percent;
    details.entries.push_back(e);
    if (rpc) repl::set_rpc_param(*rpc, p, "TaxUpdates", repl::Value(std::move(details)));
    h.request(actor_rpc(pc, "ServerSetTaxOverride", p), h.pc_ch);
}

bool nsh_pump(Harness& h, const std::function<bool()>& done, int limit_ms) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(limit_ms);
    while (!done()) {
        if (std::chrono::steady_clock::now() > until) return false;
        h.fx.world->poll_node_state();
        h.step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

BunchWriter nsh_pc_call(const char* name) {
    BunchWriter out;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc(name);
    if (!rpc) return out;
    const repl::RpcParams params;
    BunchWriter field;
    bool failed = false;
    repl::write_rpc_field(pc, *rpc, params, field, {}, &failed);
    if (failed) return out;
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

std::optional<repl::NodeTaxDetails> ntx_table_since(const Harness& h, size_t from) {
    for (const repl::RpcCall& c : rso_calls_since(h, from)) {
        if (c.rpc && std::string(c.rpc->name) == "ClientSetNodeTaxTable") return repl::parse_node_tax_table(c);
    }
    return std::nullopt;
}

vendor::TaxRate ntx_client_rate(const repl::NodeTaxDetails& table, std::string tag) {
    while (!tag.empty()) {
        for (const repl::NodeTaxEntry& e : table.entries) {
            if (e.tag == tag && e.flag_a && e.flag_b) return vendor::TaxRate{e.tax_percent, e.flat_tax, true};
        }
        const size_t dot = tag.rfind('.');
        if (dot == std::string::npos) break;
        tag.resize(dot);
    }
    return vendor::TaxRate{};
}

int64_t nsh_int(const repl::RpcCall& c, const char* path) { return repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, path), 0).value_or(-1); }

const repl::RpcCall* nsh_last(const std::vector<repl::RpcCall>& calls, const char* name) {
    const repl::RpcCall* found = nullptr;
    for (const repl::RpcCall& c : calls) {
        if (c.rpc && std::string(c.rpc->name) == name) found = &c;
    }
    return found;
}

void nsh_close(Harness& h) {
    repl::DialogueResponse r;
    r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::SubDialogue);
    r.quest_response = static_cast<uint8_t>(repl::SubDialogueResponse::Close);
    r.node_type_id = repl::kDialogueNodeTypeId;
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSelectDialogueChoice");
    const auto params = rpc ? repl::dialogue_response_params(*rpc, r) : std::nullopt;
    h.t += milliseconds(300);
    if (params) h.request(actor_rpc(pc, "ServerSelectDialogueChoice", *params), h.pc_ch);
}
