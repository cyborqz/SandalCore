// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_harnesses.cpp: compiled area-session harnesses
//  (AroundHarness, VendorHarness, CrowdHarness, ViewRig, interaction readers)
// ============================================================================
#include "area_session_fixture.h"

AroundHarness::AroundHarness() {
    populate();
    start();
}

void AroundHarness::populate() {
    const spawns::OpenTemplate* wolf = fx.npc_template("Wolf");
    const spawns::OpenTemplate* any = wolf ? wolf : fx.npc_template();
    const spawns::OpenTemplate* gather = fx.gatherable_template();
    if (!any || !gather) {
        std::printf("  [FAIL] no templates\n");
        std::exit(2);
    }
    near_a = fx.add(*any, kCx + 2000, kCy);
    near_b = fx.add(*any, kCx, kCy + 10000);
    snapshot = fx.add(*any, kCx - 25000, kCy);
    far_away = fx.add(*any, kCx, kCy - 60000);
    node = fx.add(*gather, kCx + 3000, kCy + 3000);
}

vendor::GmVendors test_vendors() {
    std::vector<vendor::GmVendor> defs;
    vendor::GmVendor gear;
    gear.guid = 6064634098852102156ll;
    gear.name = "PTR_ONLY_Vendor_Gear_0-9";
    gear.kind = "Gear";
    gear.label = "GM Gear 0-9";
    gear.items = {fi::kMace1H, fi::kShield, fi::kRingA, fi::kRingB, fi::kPotion, fi::kHeavyChest};
    gear.listings = 6;
    gear.tabs = 1;
    defs.push_back(gear);
    vendor::GmVendor other;
    other.guid = 6064634360064966680ll;
    other.name = "PTR_ONLY_Vendor_Materials";
    other.kind = "Materials";
    other.label = "GM Materials";
    other.items = {fi::kGatherCape};
    other.listings = 1;
    other.tabs = 1;
    defs.push_back(other);
    return vendor::GmVendors::from_defs(std::move(defs));
}

VendorHarness::VendorHarness(svc::Character r) : Harness(std::move(r)) {
    populate();
    start();
}

void VendorHarness::populate() {
    fx.world->set_gm_vendors(test_vendors());
    const spawns::OpenTemplate* vendor_t = fx.captured->template_for(spawns::kGmVendorArchetype);
    const spawns::OpenTemplate* wolf = fx.npc_template();
    if (!vendor_t || !wolf) {
        std::printf("  [FAIL] no vendor template\n");
        std::exit(2);
    }
    gm = fx.add(*vendor_t, kCx + 800, kCy, true, gear_def, "GM Gear 0-9");
    gm2 = fx.add(*vendor_t, kCx, kCy + 900, true, mats_def, "GM Materials");
    gm_far = fx.add(*vendor_t, kCx + 4000, kCy, true, gear_def, "GM Far");
    gm_unseen = fx.add(*vendor_t, kCx, kCy - 60000, true, gear_def, "GM Unseen");
    plain = fx.add(*wolf, kCx - 700, kCy);
}

uint64_t VendorHarness::component_of(uint64_t actor) const {
    const world::WorldActor* a = fx.world->registry().find(actor);
    return a ? a->npc.interact_component : 0;
}

void VendorHarness::talk_to(uint64_t actor) { client_request(interact(component_of(actor)), pawn_ch); }

repl::VendorPurchaseCart cart_of(int64_t vendor, std::vector<std::pair<int64_t, int32_t>> items) {
    repl::VendorPurchaseCart c;
    c.vendor = vendor;
    for (const auto& [record, qty] : items) c.items.push_back({record, qty, std::nullopt, std::nullopt});
    return c;
}

CrowdHarness::CrowdHarness(size_t count) : n(count) {
    populate();
    start();
}

void CrowdHarness::populate() {
    const spawns::OpenTemplate* wolf = fx.npc_template("Wolf");
    const spawns::OpenTemplate* any = wolf ? wolf : fx.npc_template();
    for (size_t i = 0; i < n; ++i) {
        const double r = 500.0 + 34000.0 * static_cast<double>(i) / static_cast<double>(n);
        const double a = static_cast<double>(i) * 2.399963;
        fx.add(*any, kCx + r * std::cos(a), kCy + r * std::sin(a));
    }
}

std::optional<InteractSeen> read_interact(const fake::Delivered& d, const world::WorldActor& a) {
    const repl::Subobject* comp = nullptr;
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (s.obj.schema && std::string(s.obj.schema->name) == "UInteractableComponent") comp = &s;
    }
    if (!comp || d.close) return std::nullopt;
    const size_t end = d.content.bit_pos();
    std::optional<std::vector<repl::BlockView>> blocks;
    for (size_t start = 0; start < (d.open ? 2000u : 1u) && start < end; ++start) {
        auto got = repl::read_content_blocks(d.content.data(), end, start);
        if (!got || got->empty() || !(*got)[0].header.is_actor) continue;
        if (d.open && got->size() != a.actor.subobjects.size() + 1) continue;
        blocks = std::move(got);
        break;
    }
    if (!blocks) return std::nullopt;
    InteractSeen out;
    bool found = false;
    for (const repl::BlockView& b : *blocks) {
        if (b.header.is_actor || b.header.object.ObjectId != comp->guid.ObjectId) continue;
        found = true;
        const size_t block_end = b.payload_pos + b.payload_bits;
        size_t pos = b.payload_pos;
        if (b.header.has_rep_layout) {
            const auto st = repl::read_rep_block(*comp->obj.schema, d.content.data(), block_end, pos, comp->obj.opts);
            if (!st) return std::nullopt;
            if (const repl::Value* v = st->get(*comp->obj.schema, "CanInputActivate")) {
                if (const auto* arr = v->get_if<repl::ArrayValue>()) {
                    for (const repl::ElementState& el : arr->elements) {
                        const auto it = el.values.find(1);
                        out.can_input.push_back(it != el.values.end() && it->second.get_if<bool>() && *it->second.get_if<bool>());
                    }
                }
            }
        }
        if (pos < block_end) {
            const auto fields = repl::read_fast_array_fields(*comp->obj.schema, d.content.data(), block_end, pos, comp->obj.opts);
            if (!fields) return std::nullopt;
            for (const char* name : {"InteractVisibleStateMap", "InteractGameplayStateMap"}) {
                const auto* f = comp->obj.schema->field(name);
                for (const repl::FastArrayField& field : *fields) {
                    if (!f || field.field != f->index) continue;
                    for (const auto& ch : field.delta.changed) {
                        const auto k = ch.values.values.find(1);
                        const auto w = ch.values.values.find(2);
                        const auto* key = k == ch.values.values.end() ? nullptr : k->second.get_if<int64_t>();
                        const auto* wrap = w == ch.values.values.end() ? nullptr : w->second.get_if<repl::GuidToBoolWrapper>();
                        if (!key || !wrap) continue;
                        out.sent_maps = true;
                        auto& list = out.maps[name][*key];
                        list.clear();
                        for (const auto& pr : wrap->pairs) {
                            if (pr.second) list.push_back(pr.first);
                        }
                    }
                }
            }
        }
    }
    if (!found) return std::nullopt;
    return out;
}

std::vector<const fake::Delivered*> chains_of(const Harness& h, uint64_t id) {
    std::vector<const fake::Delivered*> out;
    const uint32_t channel = h.s->actor_view()->channel_of(id);
    if (channel == 0) return out;
    for (const fake::Delivered& d : h.got) {
        if (d.channel != channel || d.close) continue;
        if (d.open) out.clear();
        out.push_back(&d);
    }
    return out;
}

size_t listed(const world::WorldActor& a, const char* map) {
    for (const repl::Subobject& s : a.actor.subobjects) {
        if (!s.obj.schema || std::string(s.obj.schema->name) != "UInteractableComponent") continue;
        const repl::FastArrayState* arr = s.obj.arrays.find(s.obj.schema->field(map)->index);
        size_t n = 0;
        if (arr) {
            for (const repl::FastArrayItem& it : arr->items()) {
                const auto v = it.values.values.find(2);
                if (v != it.values.values.end() && v->second.get_if<repl::GuidToBoolWrapper>()) n += v->second.get_if<repl::GuidToBoolWrapper>()->pairs.size();
            }
        }
        return n;
    }
    return 0;
}

bool lists_only(const InteractSeen& seen, const repl::GuidValue& who, const std::vector<int64_t>& keys) {
    for (const char* name : {"InteractVisibleStateMap", "InteractGameplayStateMap"}) {
        const auto m = seen.maps.find(name);
        if (m == seen.maps.end()) return false;
        for (const int64_t key : keys) {
            const auto l = m->second.find(key);
            if (l == m->second.end() || l->second.size() != 1 || !(l->second[0] == who)) return false;
        }
    }
    return true;
}

ViewRig::ViewRig(world::ActorRegistry& reg, std::optional<repl::GuidValue> player)
    : conn(ConnectionConfig{conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870}, t0),
      client(conn::OuterHeader{0x500c7696u, 0, 5}, conn::CustomField{0x38, 0x21, 0xc7, 0x0d, 0x43, 0x5d}, 14265, 15870) {
    ActorView::Config cfg;
    cfg.player_guid = player;
    view = std::make_unique<ActorView>(reg, cfg, [](uint32_t) { return false; });
}

ViewRig::~ViewRig() = default;

void ViewRig::run(double x, double y, int steps) {
    for (int i = 0; i < steps; ++i) {
        t += milliseconds(67);
        view->tick(conn, x, y, t);
        for (auto& pkt : conn.flush(t)) {
            const auto r = client.receive(pkt);
            for (const auto& d : r.delivered) got.push_back(d);
        }
        conn.receive(client.packet({}), t);
        for (const AckEvent& e : conn.take_ack_events()) view->on_ack(e);
    }
}
