// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  items_session_mirror.cpp: Mirror replication parser and RPC wire builders for test_worldd_items_session
// ============================================================================
#include "items_session_fixture.h"
#include "protocol/repl/replicator.h"
#include "protocol/wire/packet_reader.h"

namespace {

/// Skips Unreal's Pawn SerializeNewActor prefix on an opening pawn bunch so initial subobjects (OwnerInfo.Currencies) decode cleanly.
std::optional<size_t> pawn_open_header_bits(const uint8_t* data, size_t byte_size, size_t bit_pos) {
    aoc::protocol::wire::PacketReader r(data, byte_size, bit_pos);
    auto skip_guid = [&] {
        r.read_uint32();
        r.read_uint32();
        r.read_uint32();
        r.read_uint32();
    };
    skip_guid();  // actor
    skip_guid();  // archetype
    skip_guid();  // level
    auto skip_vector = [&] {
        if (!r.read_bit()) return true;
        if (!r.read_bit()) return false;
        return repl::read_quantized_vector(r).has_value();
    };
    if (!skip_vector()) return std::nullopt;
    if (r.read_bit()) {
        const auto rot = repl::read_struct("FRotator", r);
        if (!rot) return std::nullopt;
    }
    if (!skip_vector() || !skip_vector()) return std::nullopt;
    if (r.overflowed()) return std::nullopt;
    return r.pos();
}

}  // namespace

Mirror::Mirror() = default;
Mirror::~Mirror() = default;

int Mirror::storage_of(const bs::SessionGuids& g, const emit::FIntrepidNetworkGUID& o) {
    for (int i = 0; i < 3; ++i) {
        if (o == g.resource_storage[static_cast<size_t>(i)]) return 3 + i;
    }
    return o == g.backpack ? 0 : o == g.equipment ? 1 : o == g.quest_storage ? 2 : -1;
}

void Mirror::absorb(const fake::Delivered& d, uint32_t pc_ch, uint32_t pawn_ch, uint32_t channel) {
    const size_t chain = absorbed++;
    current_chain = chain;
    if (d.close) return;
    if (d.content.bit_pos() == 8) return;
    if (d.open) {
        if (channel != pawn_ch || d.content.bit_pos() == 0) return;
        const size_t bytes = (d.content.bit_pos() + 7) / 8;
        const auto header_bits = pawn_open_header_bits(d.content.data(), bytes, d.content.bit_pos());
        if (!header_bits) return;
        const auto open_views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), *header_bits);
        if (!open_views) return;
        for (const repl::BlockView& v : *open_views) {
            if (!v.header.is_actor && v.header.object == guids.owner_info && owner_class) owner_block(d, v);
        }
        return;
    }
    const auto views = repl::read_content_blocks(d.content.data(), d.content.bit_pos(), 0);
    if (!views) {
        if (d.content.bit_pos() > 0) ++unreadable;
        return;
    }
    for (const repl::BlockView& v : *views) {
        const size_t end = v.payload_pos + v.payload_bits;
        size_t p = v.payload_pos;
        if (channel == pc_ch && !v.header.is_actor && v.header.object == guids.xp_tracker) {
            tracker_block(d, v);
            continue;
        }
        if (channel == pc_ch && v.header.is_actor) {
            if (v.header.has_rep_layout) continue;
            const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
            const auto calls = repl::read_rpc_fields(pc, d.content.data(), end, p);
            if (!calls) continue;
            for (const repl::RpcCall& c : *calls) {
                if (!c.decoded) continue;
                pc_calls.push_back(c.rpc->name);
                if (std::string(c.rpc->name) == "ClientUpdateSkillOnActionbar") {
                    if (const auto u = repl::parse_update_skill_on_actionbar(c)) {
                        skill_updates.push_back(*u);
                        sequence.push_back("U");
                    } else {
                        ++unreadable;
                    }
                }
                if (std::string(c.rpc->name) == "ClientReceiveActionbarSlotPayload") {
                    if (const auto payload = repl::parse_actionbar_payload(c)) {
                        bar_payloads.push_back(*payload);
                        for (const repl::ActionbarSlot& slot : payload->slots) {
                            if (slot.use.use_type == repl::ActionbarUseType::None) bar.erase({slot.bank_index, slot.slot_index});
                            else bar[{slot.bank_index, slot.slot_index}] = slot.use;
                        }
                        sequence.push_back("P");
                    } else {
                        ++unreadable;
                    }
                }
                if (std::string(c.rpc->name) == "ClientOpenRewardSelection") {
                    const repl::Value* value = repl::rpcf::value_of(*c.rpc, c.params, "InData.RewardInstance");
                    const auto* reward = value ? value->get_if<repl::RewardInstance>() : nullptr;
                    if (!reward) {
                        ++unreadable;
                    } else {
                        reward_windows.push_back(*reward);
                        repl::GuidValue activated;
                        const auto word = [&](const char* path, uint32_t& out) {
                            const repl::Value* val = repl::rpcf::value_of(*c.rpc, c.params, path);
                            const int64_t* i = val ? val->get_if<int64_t>() : nullptr;
                            if (i) out = static_cast<uint32_t>(*i);
                        };
                        word("InData.ActivatedItemGuid.A", activated.a);
                        word("InData.ActivatedItemGuid.B", activated.b);
                        word("InData.ActivatedItemGuid.C", activated.c);
                        word("InData.ActivatedItemGuid.D", activated.d);
                        reward_window_items.push_back(activated);
                        sequence.push_back("W");
                    }
                }
                if (std::string(c.rpc->name) == "ClientReceiveStorageEvent") {
                    const auto ev = repl::parse_storage_event(c);
                    if (!ev || ev->targets.size() != 1 || ev->targets[0].slots.size() != 1) {
                        ++unreadable;
                        continue;
                    }
                    events.push_back(*ev);
                    const int s = storage_of(guids, ev->targets[0].object);
                    const std::pair<int, int> key{s, ev->targets[0].slots[0].slot};
                    if (ev->type == static_cast<uint8_t>(repl::StorageEventType::Add)) {
                        const auto held_it = storage.find(key);
                        if (held_it != storage.end() && held_it->second.guid == ev->item.guid) held_it->second.quantity += ev->item.quantity;
                        else storage[key] = ev->item;
                    } else {
                        const auto held_it = storage.find(key);
                        const int32_t leaves = ev->targets[0].slots[0].count;
                        if (held_it != storage.end() && leaves > 0 && leaves < held_it->second.quantity) held_it->second.quantity -= leaves;
                        else storage.erase(key);
                    }
                } else if (std::string(c.rpc->name) == "ClientReceiveStoragePayload") {
                    absorb_payload(repl::parse_storage_payload(c));
                } else if (std::string(c.rpc->name) == "ClientShowCurrencyCallout") {
                    const auto tier = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "CurrencyTierDefGuid"), 0);
                    const auto delta = repl::rpcf::int_or(repl::rpcf::value_of(*c.rpc, c.params, "Delta"), 0);
                    if (tier && delta) currency_callouts.push_back({*tier, *delta});
                    else ++unreadable;
                }
            }
        } else if (channel == pawn_ch) {
            if (v.header.is_actor) {
                if (v.header.has_rep_layout) continue;
                const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
                const auto calls = repl::read_rpc_fields(pawn, d.content.data(), end, p);
                if (calls) {
                    for (const repl::RpcCall& c : *calls) {
                        if (c.decoded && std::string(c.rpc->name) == "ClientReceiveStoragePayload") absorb_payload(repl::parse_storage_payload(c));
                        if (c.decoded && std::string(c.rpc->name) == "BroadcastPlayLevelUpEffects") {
                            const schema::RepCommand* cmd = repl::rpc_command(*c.rpc, "InLevel");
                            const auto it = cmd ? c.params.values.find(cmd->handle) : c.params.values.end();
                            const int64_t* lv = it != c.params.values.end() ? it->second.get_if<int64_t>() : nullptr;
                            level_ups.push_back(lv ? static_cast<int>(*lv) : -1);
                            const schema::RepCommand* catcmd = repl::rpc_command(*c.rpc, "Category");
                            const auto cit = catcmd ? c.params.values.find(catcmd->handle) : c.params.values.end();
                            const int64_t* cat = cit != c.params.values.end() ? cit->second.get_if<int64_t>() : nullptr;
                            level_up_categories.push_back(cat ? *cat : -1);
                        }
                    }
                }
                continue;
            }
            if (v.header.object == guids.ability && ability_class) ability_block(d, v);
            if (v.header.object == guids.stats) {
                ++stat_blocks;
                if (stats_class) stats_block(d, v, chain);
            }
            if (v.header.object == guids.base_character_info && info_class) {
                const size_t before = held_updates.size();
                held_block(d, v, info_class);
                if (held_updates.size() > before) held_chains.push_back(chain);
            }
            if (v.header.object == guids.owner_info && owner_class) owner_block(d, v);
            if (v.header.object == guids.appearance && appearance_class) appearance_block(d, v);
            for (int i = 0; i < 3; ++i) {
                if (v.header.has_rep_layout && v.header.object == guids.resource_storage[static_cast<size_t>(i)]) resource_block(d, v, i, chain);
            }
        }
    }
}

void Mirror::resource_block(const fake::Delivered& d, const repl::BlockView& v, int index, size_t chain) {
    const schema::ClassSchema& cls = class_named("UResourceStorageComponent");
    size_t p = v.payload_pos;
    const size_t end = v.payload_pos + v.payload_bits;
    const auto rep = repl::read_rep_block(cls, d.content.data(), end, p);
    if (!rep) {
        ++unreadable;
        return;
    }
    ResourceBlock b;
    b.chain = chain;
    b.index = index;
    if (const repl::Value* list = rep->get(cls, "StorageMaxStackSizeModifiers")) {
        if (const auto* array = list->get_if<repl::ArrayValue>()) b.list = *array;
    }
    resource_blocks.push_back(std::move(b));
}

void Mirror::absorb_payload(const std::optional<repl::StoragePayload>& payload) {
    if (!payload) {
        ++unreadable;
        return;
    }
    ++payloads;
    payload_targets.push_back(payload->target);
    payload_data.push_back(*payload);
    payload_chains.push_back(current_chain);
    const int s = storage_of(guids, payload->target);
    if (s < 0) return;
    for (auto it = storage.begin(); it != storage.end();) it = it->first.first == s ? storage.erase(it) : std::next(it);
    for (const repl::StorageSlot& slot : payload->storage) {
        if (slot.item.has_item) storage[{s, slot.slot}] = slot.item;
    }
}

void Mirror::tracker_block(const fake::Delivered& d, const repl::BlockView& v) {
    size_t p = v.payload_pos;
    const size_t end = v.payload_pos + v.payload_bits;
    const schema::ClassSchema& cls = tracker.schema();
    if (v.header.has_rep_layout && !repl::read_rep_block(cls, d.content.data(), end, p)) {
        ++unreadable;
        return;
    }
    if (p >= end) return;
    const auto fields = repl::read_fast_array_fields(cls, d.content.data(), end, p);
    if (!fields) {
        ++unreadable;
        return;
    }
    for (const repl::FastArrayField& f : *fields) {
        if (!tracker.apply(f)) ++unreadable;
    }
    ++tracker_updates;
    sequence.push_back("L");
}

void Mirror::stats_block(const fake::Delivered& d, const repl::BlockView& v, size_t chain) {
    size_t p = v.payload_pos;
    const size_t end = v.payload_pos + v.payload_bits;
    repl::CodecOptions opts;
    opts.stat_int32_extended = stat_extended;
    if (v.header.has_rep_layout && !repl::read_rep_block(*stats_class, d.content.data(), end, p, opts)) {
        ++unreadable;
        return;
    }
    if (p >= end) return;
    const auto fields = repl::read_fast_array_fields(*stats_class, d.content.data(), end, p, opts);
    if (!fields) {
        ++unreadable;
        return;
    }
    StatUpdate u;
    u.chain = chain;
    for (const repl::FastArrayField& f : *fields) {
        const std::string name = stats_class->field(f.field)->name;
        if (name == "CurrentEffects") {
            effects_added += f.delta.changed.size();
            effects_removed += f.delta.deleted.size();
            for (const int32_t id : f.delta.deleted) {
                effect_items.erase(id);
                sequence.push_back("E-");
            }
            if (!f.delta.changed.empty()) effect_chains.push_back(chain);
            for (const auto& c : f.delta.changed) {
                EffectSeen e;
                if (const auto g = c.values.values.find(2); g != c.values.values.end() && g->second.get_if<int64_t>()) e.guid = *g->second.get_if<int64_t>();
                if (const auto st = c.values.values.find(3); st != c.values.values.end() && st->second.get_if<double>()) e.start = *st->second.get_if<double>();
                if (const auto dur = c.values.values.find(4); dur != c.values.values.end() && dur->second.get_if<float>()) e.duration = *dur->second.get_if<float>();
                if (const auto tk = c.values.values.find(5); tk != c.values.values.end() && tk->second.get_if<float>()) e.tick = *tk->second.get_if<float>();
                if (const auto sk = c.values.values.find(6); sk != c.values.values.end() && sk->second.get_if<int64_t>()) e.stacks = *sk->second.get_if<int64_t>();
                effect_items[c.id] = e;
                sequence.push_back("E+");
            }
        }
        if (name.rfind("StatRepInt32", 0) != 0) continue;
        auto& items = stat_items[name];
        for (const int32_t id : f.delta.deleted) {
            items.erase(id);
            ++u.deleted;
        }
        for (const auto& c : f.delta.changed) {
            const auto it = c.values.values.find(1);
            const auto* s = it != c.values.values.end() ? it->second.get_if<repl::StatInt32Inst>() : nullptr;
            if (!s) {
                ++unreadable;
                continue;
            }
            items[c.id] = *s;
            u.changed[name].insert(s->record);
        }
    }
    if (!u.changed.empty() || u.deleted) {
        stat_updates.push_back(std::move(u));
        sequence.push_back("S");
    }
}

void Mirror::ability_block(const fake::Delivered& d, const repl::BlockView& v) {
    if (!v.header.has_rep_layout) return;
    size_t p = v.payload_pos;
    const size_t end = v.payload_pos + v.payload_bits;
    const auto st = repl::read_rep_block(*ability_class, d.content.data(), end, p);
    if (!st) {
        ++unreadable;
        return;
    }
    bool changed = false;
    const std::pair<const char*, std::vector<int64_t>*> lists[] = {{"KnownAbilities", &known}, {"ReplicatedRecordsToLoad", &records}};
    for (const auto& [name, list] : lists) {
        const repl::Value* val = st->get(*ability_class, name);
        const repl::ArrayValue* a = val ? val->get_if<repl::ArrayValue>() : nullptr;
        if (!a) continue;
        list->resize(a->elements.size());
        for (size_t i = 0; i < a->elements.size(); ++i) {
            const auto it = a->elements[i].values.find(1);
            if (it != a->elements[i].values.end() && it->second.get_if<int64_t>()) (*list)[i] = *it->second.get_if<int64_t>();
        }
        changed = true;
    }
    if (changed) sequence.push_back("A");
}

void Mirror::held_block(const fake::Delivered& d, const repl::BlockView& v, const schema::ClassSchema* cls) {
    size_t p = v.payload_pos;
    const size_t end = v.payload_pos + v.payload_bits;
    if (v.header.has_rep_layout) {
        const auto st = repl::read_rep_block(*cls, d.content.data(), end, p);
        if (!st) {
            ++unreadable;
            return;
        }
        if (const repl::Value* lv = st->get(*cls, "Level")) {
            if (const int64_t* n = lv->get_if<int64_t>()) level = static_cast<int>(*n);
        }
    }
    if (p >= end) return;
    const auto fields = repl::read_fast_array_fields(*cls, d.content.data(), end, p);
    if (!fields) {
        ++unreadable;
        return;
    }
    for (const repl::FastArrayField& f : *fields) {
        if (std::string(cls->field(f.field)->name) != "HeldItems") continue;
        for (const int32_t id : f.delta.deleted) held.erase(id);
        for (const auto& c : f.delta.changed) {
            const auto key = c.values.values.find(1);
            const auto rec = c.values.values.find(2);
            held[c.id] = {key != c.values.values.end() && key->second.get_if<uint64_t>() ? static_cast<int>(*key->second.get_if<uint64_t>()) : 0,
                          rec != c.values.values.end() && rec->second.get_if<int64_t>() ? *rec->second.get_if<int64_t>() : 0};
        }
        held_key = f.delta.array_key;
        held_updates.emplace_back(f.delta.array_key, static_cast<int>(f.delta.changed.size()));
    }
}

void Mirror::owner_block(const fake::Delivered& d, const repl::BlockView& v) {
    if (v.payload_bits == 0) return;
    size_t p = v.payload_pos;
    const size_t end = v.payload_pos + v.payload_bits;
    if (v.header.has_rep_layout) {
        if (!repl::read_rep_block(*owner_class, d.content.data(), end, p)) {
            ++unreadable;
            return;
        }
    }
    if (p >= end) return;
    const auto fields = repl::read_fast_array_fields(*owner_class, d.content.data(), end, p);
    if (!fields) {
        ++unreadable;
        return;
    }
    for (const repl::FastArrayField& f : *fields) {
        const auto* fld = owner_class->field(f.field);
        if (!fld || std::string(fld->name) != "Currencies") continue;
        for (const int32_t id : f.delta.deleted) owner_currency_items.erase(id);
        for (const auto& c : f.delta.changed) {
            const auto amount_it = c.values.values.find(1);
            const auto guid_it = c.values.values.find(2);
            const uint64_t amount = amount_it != c.values.values.end() && amount_it->second.get_if<uint64_t>()
                                        ? *amount_it->second.get_if<uint64_t>()
                                        : 0;
            const int64_t guid = guid_it != c.values.values.end() && guid_it->second.get_if<int64_t>()
                                     ? *guid_it->second.get_if<int64_t>()
                                     : 0;
            if (guid != 0) owner_currency_items[c.id] = {guid, static_cast<int64_t>(amount)};
        }
        currencies.clear();
        for (const auto& [id, kv] : owner_currency_items) currencies[kv.first] = kv.second;
        ++currencies_updates;
    }
}

void Mirror::appearance_block(const fake::Delivered& d, const repl::BlockView& v) {
    if (!v.header.has_rep_layout) return;
    size_t p = v.payload_pos;
    const size_t end = v.payload_pos + v.payload_bits;
    const auto st = repl::read_rep_block(*appearance_class, d.content.data(), end, p);
    if (!st) {
        ++unreadable;
        return;
    }
    const repl::Value* v2 = st->get(*appearance_class, "AppearanceIDs");
    const repl::ArrayValue* a = v2 ? v2->get_if<repl::ArrayValue>() : nullptr;
    if (!a) return;
    ++appearance_updates;
    appearance.resize(a->elements.size());
    for (size_t i = 0; i < a->elements.size(); ++i) {
        const auto it = a->elements[i].values.find(1);
        if (it != a->elements[i].values.end() && it->second.get_if<repl::AppearanceId>()) appearance[i] = *it->second.get_if<repl::AppearanceId>();
    }
}

std::map<int, int64_t> Mirror::held_by_key() const {
    std::map<int, int64_t> out;
    for (const auto& [id, kv] : held) out[kv.first] = kv.second;
    return out;
}

BunchWriter actor_rpc(const schema::ClassSchema& cls, const char* name, const repl::RpcParams& params) {
    BunchWriter out;
    const schema::RpcSchema* rpc = cls.rpc(name);
    if (!rpc) return out;
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(cls, *rpc, params, field, {}, &failed) == 0 || failed) {
        std::printf("  [FAIL] %s does not write\n", name);
        return out;
    }
    repl::BlockHeader header;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

BunchWriter item_use(const char* rpc_name, int storage, int slot, const std::string& guid_hex, uint32_t requested) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc(rpc_name);
    repl::RpcParams p;
    const auto g = items::guid_of(guid_hex);
    const repl::GuidValue gv = g ? *g : repl::GuidValue{};
    repl::set_rpc_param(*rpc, p, "Storage", repl::Value::u64(static_cast<uint64_t>(storage)));
    repl::set_rpc_param(*rpc, p, "Slot", repl::Value::i64(slot));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.A", repl::Value::i64(static_cast<int32_t>(gv.a)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.B", repl::Value::i64(static_cast<int32_t>(gv.b)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.C", repl::Value::i64(static_cast<int32_t>(gv.c)));
    repl::set_rpc_param(*rpc, p, "ExpectedItem.D", repl::Value::i64(static_cast<int32_t>(gv.d)));
    repl::set_rpc_param(*rpc, p, "RequestedEquipSlot", repl::Value::i64(static_cast<int32_t>(requested)));
    return actor_rpc(pawn, rpc_name, p);
}

BunchWriter item_used(int storage, int slot, const std::string& guid_hex, uint32_t requested) { return item_use("ServerItemUsed", storage, slot, guid_hex, requested); }
BunchWriter item_activate(int storage, int slot, const std::string& guid_hex) { return item_use("ServerActivateItem", storage, slot, guid_hex); }

BunchWriter storage_request(const repl::ItemStorageEvent& ev) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerRequestStorageEvent");
    const auto params = repl::storage_event_params(*rpc, ev);
    return params ? actor_rpc(pc, "ServerRequestStorageEvent", *params) : BunchWriter();
}

BunchWriter bag_move(Harness& h, repl::StorageEventType type, int from, int count, const std::string& guid, int to, const std::string& to_guid, int to_count) {
    const bs::SessionGuids& g = h.s->bootstrap().setup().guids;
    repl::ItemStorageEvent ev;
    ev.type = static_cast<uint8_t>(type);
    const auto gv = items::guid_of(guid);
    ev.item.has_item = true;
    ev.item.record_id = fi::kPotion;
    ev.item.quantity = static_cast<uint32_t>(count);
    ev.item.quality = 1;
    if (gv) ev.item.guid = *gv;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    ev.move_source.object = g.backpack;
    ev.move_source.slots.push_back({from, count, gv ? *gv : repl::GuidValue{}});
    repl::StorageEventContainer target;
    target.object = g.backpack;
    const auto tg = items::guid_of(to_guid);
    target.slots.push_back({to, to_count, tg ? *tg : repl::GuidValue{}});
    ev.targets.push_back(target);
    ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
    return storage_request(ev);
}

std::vector<std::string> pc_calls_since(const Harness& h, size_t from_chain) {
    std::vector<std::string> out;
    for (size_t i = from_chain; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch) continue;
        const auto blocks = repl::read_content_blocks(h.got[i].content.data(), h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            size_t p = b.payload_pos;
            const auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), h.got[i].content.data(), b.payload_pos + b.payload_bits, p);
            if (calls) for (const auto& c : *calls) out.push_back(c.rpc->name);
        }
    }
    return out;
}

BunchWriter storage_move(const MoveSpec& m) {
    repl::ItemStorageEvent ev;
    ev.type = m.type;
    const auto eg = items::guid_of(m.event_guid);
    ev.item.has_item = true;
    ev.item.record_id = static_cast<uint64_t>(fi::kPotion);
    ev.item.quantity = static_cast<uint32_t>(std::max(1, m.from_count));
    ev.item.quality = 1;
    if (eg) ev.item.guid = *eg;
    ev.item.creation_time = items::ticks_of_ms(1'771'299'474'000ll);
    ev.move_source.object = m.from_object;
    const auto s_guid = items::guid_of(m.source_guid);
    if (m.has_source) ev.move_source.slots.push_back({m.from_slot, m.from_count, s_guid ? *s_guid : repl::GuidValue{}});
    const auto tg = items::guid_of(m.target_guid);
    for (size_t i = 0; i < m.targets; ++i) {
        repl::StorageEventContainer t;
        t.object = m.to_object;
        t.slots.push_back({m.to_slot + static_cast<int>(i), m.to_count, tg ? *tg : repl::GuidValue{}});
        ev.targets.push_back(std::move(t));
    }
    ev.instigator = repl::GuidValue{0xbbec5c86u, 0xeb101fe5u, 0xf38c87f0u, 0xfa22e7d0u};
    return storage_request(ev);
}

BunchWriter trigger_with_item(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t id, int slot, const repl::ItemInstance& item, uint8_t location) {
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    const schema::RpcSchema* rpc = cls.rpc("ServerTriggerAbility");
    BunchWriter out;
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(guid));
    if (ok && id != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(id));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{1, 0}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(slot));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(item));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(location));
    BunchWriter field;
    bool failed = false;
    if (!ok || repl::write_rpc_field(cls, *rpc, p, field, client_options(), &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = ability;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

bool drop_owner_stat_item(const Harness& h, int64_t record) {
    repl::Subobject* stats = const_cast<repl::Subobject*>(h.s->bootstrap().pawn().find(h.mirror.guids.stats));
    repl::FastArrayState* owner = stats ? stats->obj.arrays.get(*stats->obj.schema, "StatRepInt32Owner") : nullptr;
    int32_t id = 0;
    if (owner) {
        for (const repl::FastArrayItem& it : owner->items()) {
            const auto found = it.values.values.find(1);
            const auto* t = found != it.values.values.end() ? found->second.get_if<repl::StatInt32Inst>() : nullptr;
            if (t && t->record == record) id = it.id;
        }
    }
    return owner && id != 0 && owner->remove(id);
}

BunchWriter purchase_rpc(const repl::SkillBuild& b) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerPurchaseSkillBuild");
    const auto params = repl::purchase_skill_build_params(*rpc, b);
    return params ? actor_rpc(pawn, "ServerPurchaseSkillBuild", *params) : BunchWriter();
}

BunchWriter set_slot_rpc(const repl::ActionbarSlot& slot) {
    const schema::ClassSchema& pc = class_named("AoCPlayerControllerBP_C");
    const schema::RpcSchema* rpc = pc.rpc("ServerSetActionbarSlotUseData");
    const auto params = repl::set_actionbar_slot_params(*rpc, slot);
    return params ? actor_rpc(pc, "ServerSetActionbarSlotUseData", *params) : BunchWriter();
}

BunchWriter ranged_rpc(bool ranged) {
    const schema::ClassSchema& pawn = class_named("PlayerPawn_C");
    const schema::RpcSchema* rpc = pawn.rpc("ServerSetUseRangedWeapon");
    const auto params = repl::set_use_ranged_weapon_params(*rpc, ranged);
    return params ? actor_rpc(pawn, "ServerSetUseRangedWeapon", *params) : BunchWriter();
}

BunchWriter ability_trigger(const emit::FIntrepidNetworkGUID& ability, int64_t guid, int32_t id, int32_t anim) {
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    const schema::RpcSchema* rpc = cls.rpc("ServerTriggerAbility");
    repl::RpcParams p;
    bool ok = rpc && repl::set_rpc_param(*rpc, p, "AbilityGuid", repl::Value::i64(guid));
    if (ok && id != 0) ok = repl::set_rpc_param(*rpc, p, "ClientInstanceId", repl::Value::i64(id));
    if (ok && anim != 0) ok = repl::set_rpc_param(*rpc, p, "AnimationIndex", repl::Value::i64(anim));
    ok = ok && repl::set_rpc_param(*rpc, p, "InputVector", repl::Value(repl::Vec2d{1, 0}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Slot", repl::Value::i64(-1));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.ItemInstance", repl::Value(repl::ItemInstance{}));
    ok = ok && repl::set_rpc_param(*rpc, p, "ItemData.Location", repl::Value::u64(24));
    if (!ok) {
        std::printf("  [FAIL] the trigger's parameters do not fit\n");
        return BunchWriter();
    }
    BunchWriter field;
    bool failed = false;
    if (repl::write_rpc_field(cls, *rpc, p, field, client_options(), &failed) == 0 || failed) {
        std::printf("  [FAIL] ServerTriggerAbility does not write\n");
        return BunchWriter();
    }
    BunchWriter out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = ability;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}

BunchWriter client_load_rpc() { return actor_rpc(class_named("AoCPlayerControllerBP_C"), "ServerRequestClientLoad", repl::RpcParams{}); }

std::optional<repl::ActionbarPayload> captured_default_payload() {
    const auto bytes = bs::captured::bytes_of(bs::captured::kActionBarBlock);
    const auto views = repl::read_content_blocks(bytes.data(), bs::captured::kActionBarBlock.bits, 0);
    if (!views || views->empty()) return std::nullopt;
    const repl::BlockView& v = (*views)[0];
    size_t p = v.payload_pos;
    const auto calls = repl::read_rpc_fields(class_named("AoCPlayerControllerBP_C"), bytes.data(), v.payload_pos + v.payload_bits, p);
    if (!calls || calls->empty()) return std::nullopt;
    return repl::parse_actionbar_payload((*calls)[0]);
}

BunchWriter hit_request_for(const bs::PlayerSetup& setup, int64_t ability, int64_t targeting, int64_t hit) {
    const schema::ClassSchema& cls = class_named("UAoCAbilityComponent");
    const schema::RpcSchema* rpc = cls.rpc("RequestHitVerification_Server");
    BunchWriter out;
    repl::HitRequest req;
    repl::HitComponentRef c;
    c.object = setup.guids.collision_cylinder;
    c.server_timestamp = 1.0f;
    req.components.push_back(c);
    req.ability_guid = ability;
    req.targeting_guid = targeting;
    req.hit_guid = hit;
    const auto params = rpc ? repl::hit_request_params(*rpc, req) : std::nullopt;
    BunchWriter field;
    bool failed = false;
    if (!params || repl::write_rpc_field(cls, *rpc, *params, field, client_options(), &failed) == 0 || failed) return out;
    repl::BlockHeader header;
    header.is_actor = false;
    header.has_rep_layout = false;
    header.object = setup.guids.ability;
    repl::write_content_block(out, header, field, /*server_form=*/false);
    return out;
}
