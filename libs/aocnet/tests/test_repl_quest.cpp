// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  libs/aocnet/tests/test_repl_quest.cpp
//
//  Quests, slice 1: the quest component's wire against what the retail client received and sent.
//
//    * The codecs (protocol/repl/quest_codec.h): an empty reward is six zero words, a reward with an item and a variable list round trip, a currency map that is not empty is refused, an
//      experience map (a Destiny task's reward lists the Adventuring amount there) is read and written with its entries (32-bit count, then 128-bit key and 32-bit amount for each).
//    * The component's schema (UQuestConsumerComponent): its seven fast arrays, and the item layout the quest cache has (the quest instance's own members first, its guid and record last).
//    * Against the recordings (AOC_RECORDINGS_DIR, quest_blocks.txt: skipped without): the block a quest accept put on the wire (the cache item, the objective marker and the variables
//      of the new quest) read to its last bit, every field written again from what was read: the recorded bits; the queue of the offer panel (QueuedSubDialogues, with its
//      QuestPreview) read and written again; the emptied queue; the accept and abandon calls; the abandon's two deletions; and a commission's larger block.
//
//  The recorded blocks are one line each, "label dir rep bits hex", in the folder AOC_RECORDINGS_DIR names; without them the recorded part prints SKIP.
// ============================================================================
#include "recordings.h"
#include "test_support.h"

#include "protocol/repl/codecs/commission_board_codec.h"
#include "protocol/repl/dialogue_rpc.h"
#include "protocol/repl/fast_array.h"
#include "protocol/repl/quest_codec.h"
#include "protocol/repl/rep_block.h"
#include "protocol/repl/rpc.h"
#include "protocol/repl/struct_codec_registry.h"

#include <bit>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace aoc::protocol;
using namespace aoc::protocol::repl;
using namespace tsupport;
using emit::BunchWriter;

namespace {

struct Recorded {
    std::string dir;
    bool        rep = false;
    size_t      bits = 0;
    Bits        payload;
};

std::map<std::string, Recorded> load(const std::string& path) {
    std::map<std::string, Recorded> out;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::string label, dir, hex;
        int rep = 0;
        size_t bits = 0;
        if (!(ss >> label >> dir >> rep >> bits >> hex)) continue;
        Recorded r;
        r.dir = dir;
        r.rep = rep != 0;
        r.bits = bits;
        r.payload = bits_of_hex(hex.c_str(), bits);
        out[label] = std::move(r);
    }
    return out;
}

const schema::ClassSchema& quest_schema() {
    const schema::ClassSchema* s = schema::gen::find_component_schema("QuestConsumerComponent");
    if (!s) { std::printf("  [FAIL] no schema for the quest component\n"); std::exit(2); }
    return *s;
}

// ---- the codecs -------------------------------------------------------------------------------------------------------------------

void test_codecs() {
    std::printf("-- the reward and variable codecs\n");
    {   // an empty reward: six zero words
        RewardInstance empty;
        BunchWriter w;
        CHECK(write_reward_instance(w, empty) && w.bit_pos() == 192, "an empty reward is 192 bits");
        const Bits bits(w);
        bool all_zero = true;
        for (size_t i = 0; i < bits.size(); ++i) all_zero = all_zero && !bits.b[i];
        CHECK(all_zero, "... all of them zero");
        const auto back = with_exact(bits, [&](const uint8_t* d, size_t bytes, size_t n) {
            wire::PacketReader r(d, bytes, n);
            return read_reward_instance(r);
        });
        CHECK(back && *back == empty, "it reads back");
    }
    {   // a reward with an item and experience
        RewardInstance rw;
        ItemInstance item;
        item.has_item = true;
        item.record_id = 6064632204386435184LL;
        item.quantity = 3;
        item.quality = 1;
        item.guid = {1, 2, 3, 4};
        item.creation_time = 639049760260000000LL;
        rw.items.push_back(item);
        rw.node_activity_experience = 250;
        rw.guild_activity_experience = 7;
        BunchWriter w;
        CHECK(write_reward_instance(w, rw), "a reward with an item and two experience numbers writes");
        const Bits bits(w);
        const auto back = with_exact(bits, [&](const uint8_t* d, size_t bytes, size_t n) {
            wire::PacketReader r(d, bytes, n);
            return read_reward_instance(r);
        });
        CHECK(back && *back == rw, "it reads back, the item and both numbers");
        // a map that is not empty is refused (no capture has one)
        Bits tampered = bits;
        const size_t maps_at = 32 + 1096 + 64;   // the item count, the item, the two experience words
        tampered.set(maps_at, 1, 32);
        const auto refused = with_exact(tampered, [&](const uint8_t* d, size_t bytes, size_t n) {
            wire::PacketReader r(d, bytes, n);
            return read_reward_instance(r);
        });
        CHECK(!refused, "a reward whose experience map claims an entry the data does not hold is refused");
    }
    {   // the experience map: the Adventuring amount of a Destiny task's reward (the key: the leveling type's record id, then its record type id; then the amount)
        RewardInstance rw;
        rw.experience.push_back({108651085518458ULL, 5949882024684912047ULL, 200});
        rw.source_reward_tables.emplace_back(6064634614255452161ULL, 2615607320058196115ULL);
        BunchWriter w;
        CHECK(write_reward_instance(w, rw) && w.bit_pos() == 32 + 32 + 32 + (32 + 160) + 32 + (32 + 128), "a reward with one experience entry and one table id is the item count, two numbers, the map (a count and 160 bits), the currency count and the id list (a count and 128 bits)");
        const Bits bits(w);
        const size_t map_at = 32 + 32 + 32;   // after the item count and the two experience numbers
        CHECK(bits.get(map_at, 32) == 1 && bits.get(map_at + 32, 64) == 108651085518458ULL && bits.get(map_at + 96, 64) == 5949882024684912047ULL && bits.get(map_at + 160, 32) == 200,
              "... the entry is its count (1), the leveling type's record id, its record type id and the amount, in that order");
        CHECK(bits.get(map_at + 192, 32) == 0 && bits.get(map_at + 224, 32) == 1 && bits.get(map_at + 256, 64) == 6064634614255452161ULL, "... the currency count is 0 and the id list follows the map");
        const auto back = with_exact(bits, [&](const uint8_t* d, size_t bytes, size_t n) {
            wire::PacketReader r(d, bytes, n);
            return read_reward_instance(r);
        });
        CHECK(back && *back == rw && back->experience.size() == 1 && back->experience[0].amount == 200, "it reads back, the entry and the id list");
        // a map of two entries, and a negative amount, round trip
        RewardInstance two;
        two.experience.push_back({108651085518458ULL, 5949882024684912047ULL, 2500});
        two.experience.push_back({108651085518459ULL, 5949882024684912047ULL, -7});
        BunchWriter w2;
        CHECK(write_reward_instance(w2, two), "a map of two entries writes");
        const Bits bits2(w2);
        const auto back2 = with_exact(bits2, [&](const uint8_t* d, size_t bytes, size_t n) {
            wire::PacketReader r(d, bytes, n);
            return read_reward_instance(r);
        });
        CHECK(back2 && *back2 == two, "... and reads back in its order, a negative amount too");
        // a reward with items AND a map: the item comes first, then the numbers, then the map
        RewardInstance both;
        ItemInstance item;
        item.has_item = true;
        item.record_id = 6064629147780775936LL;
        item.quantity = 5;
        item.quality = 21;
        item.guid = {5, 6, 7, 8};
        item.creation_time = 639049760260000000LL;
        both.items.push_back(item);
        both.experience.push_back({108651085518458ULL, 5949882024684912047ULL, 1000});
        both.source_reward_tables.emplace_back(6064634676947910657ULL, 2615607320058196115ULL);
        BunchWriter w3;
        CHECK(write_reward_instance(w3, both), "a reward with an item, an experience entry and a table id writes");
        const Bits bits3(w3);
        const auto back3 = with_exact(bits3, [&](const uint8_t* d, size_t bytes, size_t n) {
            wire::PacketReader r(d, bytes, n);
            return read_reward_instance(r);
        });
        CHECK(back3 && *back3 == both, "... and reads back whole");
        // what the reader refuses: a map that claims more entries than the bits hold, a count past the limit, a currency map that is not empty
        Bits cut = bits;
        cut.set(map_at, 3, 32);   // three entries claimed, one present
        CHECK(!with_exact(cut, [&](const uint8_t* d, size_t bytes, size_t n) { wire::PacketReader r(d, bytes, n); return read_reward_instance(r); }), "a map that claims three entries when one is there is refused");
        Bits huge = bits;
        huge.set(map_at, 0xffffffffULL, 32);
        CHECK(!with_exact(huge, [&](const uint8_t* d, size_t bytes, size_t n) { wire::PacketReader r(d, bytes, n); return read_reward_instance(r); }), "a count of a billion entries is refused");
        Bits money = bits;
        money.set(map_at + 192, 1, 32);   // a currency map of one entry
        CHECK(!with_exact(money, [&](const uint8_t* d, size_t bytes, size_t n) { wire::PacketReader r(d, bytes, n); return read_reward_instance(r); }), "a currency map that is not empty is still refused (no capture has one)");
        // the writer refuses a map past the limit
        RewardInstance many;
        for (size_t i = 0; i <= kMaxRewardItems; ++i) many.experience.push_back({1, 2, 3});
        BunchWriter w4;
        CHECK(!write_reward_instance(w4, many), "a map of more than the limit's entries is not written");
    }
    {   // variables
        HashedVariable v;
        v.variables = {{0xc4b93bb9a94a4f66ULL, 0}, {0xc9f1f94610622220ULL, 1}, {0x2aabe7742bf32defULL, -2}};
        BunchWriter w;
        CHECK(write_hashed_variable(w, v) && w.bit_pos() == 32 + 3 * 96, "three variables are 32 + 3 x 96 bits");
        const Bits bits(w);
        const auto back = with_exact(bits, [&](const uint8_t* d, size_t bytes, size_t n) {
            wire::PacketReader r(d, bytes, n);
            return read_hashed_variable(r);
        });
        CHECK(back && *back == v, "they read back, a negative value too");
    }
}

// ---- the schema -------------------------------------------------------------------------------------------------------------------

void test_schema() {
    std::printf("-- the component's schema\n");
    const schema::ClassSchema& cls = quest_schema();
    for (const char* f : {"ReplicatedQuestCache", "ObjectiveMarkerCache", "RepQuestVariables", "QuestGiverInfos", "NPCCalloutAmbientInfos", "ActorGuidToActorAuthStats",
                          "QuestInstanceGuidToParticipationGroups"}) {
        const auto layout = fast_array_layout(cls, f);
        CHECK(layout.has_value(), (std::string("the fast array ") + f + " has a layout").c_str());
    }
    const auto cache = fast_array_layout(cls, "ReplicatedQuestCache");
    if (!cache) return;
    CHECK(!cache->element.empty() && std::string(cache->element.front().path) == "Quests.InstigatorItemInstance.ItemId.Guid", "a quest item starts with the instigator item");
    CHECK(std::string(cache->element[cache->element.size() - 2].path) == "Quests.InstanceGuid.D" && std::string(cache->element.back().path) == "Quests.RecordId",
          "... and ends with the quest instance's guid and record");
}

// ---- the recordings ---------------------------------------------------------------------------------------------------------------

/// Writes one array of a recorded block again from what was read of it (the state it came from, written against the shadow the delta was made against); true when its bits are the recorded ones.
void check_field_again(const Recorded& rec, const std::string& what, const schema::ClassSchema& cls, uint32_t field, const FastArrayDelta& delta) {
    const auto layout = fast_array_layout(cls, field);
    CHECK(layout.has_value(), (what + ": the array has a layout").c_str());
    if (!layout) return;
    FastArrayState st(*layout);
    for (const auto& c : delta.changed) st.insert(c.id, c.values);
    st.set_array_key(delta.array_key);
    FastArrayShadow shadow;
    shadow.array_key = delta.base_key;
    for (const int32_t id : delta.deleted) shadow.items.push_back({id, 0});
    BunchWriter w;
    bool failed = false;
    const size_t n = write_fast_array_delta(st, shadow, w, {}, &failed);
    CHECK(!failed && n > 0, (what + ": field " + std::to_string(field) + " writes again").c_str());
    // the recorded field: its header (field index, bit count) and then the payload; compare the payloads
    const Bits mine(w);
    bool found = false;
    for (size_t start = 0; start + mine.size() <= rec.payload.size() && !found; ++start) {
        if (rec.payload.get(start, 8) != mine.get(0, 8)) continue;
        found = rec.payload.slice(start, mine.size()) == mine;
    }
    CHECK(found, (what + ": field " + std::to_string(field) + " written again (" + std::to_string(mine.size()) + " bits) is in the recorded block bit for bit").c_str());
}

/// Reads the recorded block's fast array fields and writes every one again from what was read.
void check_component_block(const Recorded& rec, const std::string& what, size_t expect_fields) {
    const schema::ClassSchema& cls = quest_schema();
    const auto fields = with_exact(rec.payload, [&](const uint8_t* d, size_t, size_t n) -> std::optional<std::vector<FastArrayField>> {
        size_t pos = 0;
        return read_fast_array_fields(cls, d, n, pos, {});
    });
    CHECK(fields.has_value(), (what + ": the block reads to its last bit as fast arrays").c_str());
    if (!fields) return;
    CHECK(fields->size() == expect_fields, (what + ": " + std::to_string(expect_fields) + " arrays").c_str());
    for (const FastArrayField& f : *fields) check_field_again(rec, what, cls, f.field, f.delta);
}

// The structure of a quest cache item that has a reward the codec does not read: where the item starts and ends comes from the field header and the delta header alone.  Its front is the
// instigator item (the item id's type id is the 64 bits after the first 64) and its back is the quest's InstanceGuid (128 bits) and RecordId (64 bits), as the layout says.
struct ItemProbe {
    bool     found = false;
    size_t   item_bits = 0;
    uint64_t type_id = 0, record = 0;
    uint32_t guid_or = 0;
};
ItemProbe probe_cache_item(const Bits& payload) {
    const schema::ClassSchema& cls = quest_schema();
    const auto layout = fast_array_layout(cls, "ReplicatedQuestCache");
    if (!layout) return ItemProbe{};
    return with_exact(payload, [&](const uint8_t* d, size_t bytes, size_t n) {
        ItemProbe pr;
        size_t pos = 0;
        while (pos < n) {
            const auto h = read_field_header(cls, d, n, pos);
            if (!h) return pr;
            const size_t end = pos + h->payload_bits;
            if (h->field == layout->field) {
                wire::PacketReader r(d, bytes, end);
                r.set_pos(pos);
                r.read_bits(1);                       // bSupportsFastArrayDelta
                r.read_bits(32);                      // ArrayReplicationKey
                r.read_bits(32);                      // BaseReplicationKey
                const uint32_t deleted = static_cast<uint32_t>(r.read_bits(32));
                const uint32_t changed = static_cast<uint32_t>(r.read_bits(32));
                for (uint32_t i = 0; i < deleted; ++i) r.read_bits(32);
                if (changed != 1) return pr;
                r.read_bits(32);                      // ElementID
                const size_t item_at = r.pos();
                pr.item_bits = end - item_at;
                if (pr.item_bits < 64 + 64 + 192) return pr;
                r.read_bits(64);                      // InstigatorItemInstance.ItemId.Guid
                pr.type_id = r.read_bits(64);         // ... .TypeId
                r.set_pos(end - 192);
                for (int i = 0; i < 4; ++i) pr.guid_or |= static_cast<uint32_t>(r.read_bits(32));
                pr.record = r.read_bits(64);
                pr.found = true;
                return pr;
            }
            pos = end;
        }
        return pr;
    });
}

// How far does a recorded cache item read?  Reads the item command by command (as read_element does), which says where it stops: a quest with a reward the codec does not read (a currency
// map that is not empty) would stop at the reward.  `rewards` holds the reward of each item that read.
struct CachePrefix {
    bool        found = false;
    size_t      items = 0, objectives = 0, bits_before_reward = 0, bits_after_reward = 0;
    std::string stopped_at;   // the member that did not read ("" : the whole item read)
    std::vector<RewardInstance> rewards;
};
CachePrefix read_cache_prefix(const Bits& payload) {
    CachePrefix out;
    const schema::ClassSchema& cls = quest_schema();
    const auto layout = fast_array_layout(cls, "ReplicatedQuestCache");
    if (!layout) return out;
    with_exact(payload, [&](const uint8_t* d, size_t bytes, size_t n) {
        size_t pos = 0;
        while (pos < n) {
            const auto h = read_field_header(cls, d, n, pos);
            if (!h) return 0;
            const size_t end = pos + h->payload_bits;
            if (h->field == layout->field) {
                wire::PacketReader r(d, bytes, end);
                r.set_pos(pos);
                r.read_bits(1);
                r.read_bits(32);
                r.read_bits(32);
                const uint32_t deleted = static_cast<uint32_t>(r.read_bits(32)), changed = static_cast<uint32_t>(r.read_bits(32));
                for (uint32_t i = 0; i < deleted; ++i) r.read_bits(32);
                out.found = true;
                for (uint32_t it = 0; it < changed; ++it) {
                    r.read_bits(32);   // ElementID
                    const size_t item_at = r.pos();
                    for (const schema::RepCommand& c : layout->element) {
                        const size_t at = r.pos();
                        bool ok = true;
                        if (c.type == schema::PropType::DynamicArray) {
                            const size_t count = static_cast<size_t>(r.read_bits(16));
                            const auto sub = layout->table.subspan(c.elem_begin, c.elem_end - c.elem_begin);
                            for (size_t k = 0; k < count && ok; ++k) ok = read_element(sub, layout->table, r, {}).has_value();
                            if (ok && std::string(c.path) == "Quests.Objectives") out.objectives = count;
                        } else {
                            const auto value = read_value(c, layout->table, r, {});
                            ok = value.has_value();
                            if (ok && std::string(c.path) == "Quests.RewardInstance") {
                                if (const auto* reward = value->get_if<RewardInstance>()) out.rewards.push_back(*reward);
                            }
                        }
                        if (!ok) {
                            out.stopped_at = c.path;
                            out.bits_before_reward = at - item_at;
                            out.bits_after_reward = end - at;
                            return 0;
                        }
                    }
                    ++out.items;
                }
            }
            pos = end;
        }
        return 0;
    });
    return out;
}

/// A recorded block whose quest cache holds a reward with an experience map (a quest that pays experience): each array on its own.  The marker and variable arrays are read and written
/// again to the recorded bits; the cache item is read to its last member, the reward's experience map included, and its front and back are where the layout puts them.
void check_block_by_array(const Recorded& rec, const std::string& what, size_t expect_fields, size_t objectives) {
    const schema::ClassSchema& cls = quest_schema();
    const auto cache = fast_array_layout(cls, "ReplicatedQuestCache");
    size_t seen = 0;
    with_exact(rec.payload, [&](const uint8_t* d, size_t, size_t n) {
        size_t pos = 0;
        while (pos < n) {
            const auto h = read_field_header(cls, d, n, pos);
            CHECK(h.has_value(), (what + ": a field header reads").c_str());
            if (!h) break;
            const size_t end = pos + h->payload_bits;
            ++seen;
            const auto layout = fast_array_layout(cls, h->field);
            CHECK(layout.has_value(), (what + ": the array has a layout").c_str());
            if (layout && cache && layout->field != cache->field) {
                size_t p = pos;
                const auto delta = read_fast_array_delta(*layout, d, end, p, {});
                CHECK(delta.has_value() && p == end, (what + ": field " + std::to_string(h->field) + " reads to its last bit").c_str());
                if (delta && p == end) check_field_again(rec, what, cls, h->field, *delta);
            }
            pos = end;
        }
        return 0;
    });
    CHECK(seen == expect_fields, (what + ": " + std::to_string(expect_fields) + " arrays").c_str());
    const CachePrefix prefix = read_cache_prefix(rec.payload);
    CHECK(prefix.found && prefix.stopped_at.empty() && prefix.objectives == objectives,
          (what + ": the quest cache item reads through its " + std::to_string(objectives) + " objectives and their lists AND its reward, to its last member (it stopped at '" + prefix.stopped_at + "', " +
           std::to_string(prefix.bits_before_reward) + " bits in, " + std::to_string(prefix.bits_after_reward) + " left)").c_str());
    // the reward the recorded quest pays: the experience map has entries (the old reader stopped there), each keyed by the leveling type's record type id and with an amount above 0
    size_t map_entries = 0, keyed = 0;
    for (const RewardInstance& reward : prefix.rewards) {
        for (const RewardExperience& e : reward.experience) {
            ++map_entries;
            keyed += e.type_id == 5949882024684912047ULL && e.amount > 0 ? 1 : 0;
            std::printf("  [info] %s: a recorded reward's experience entry: type %llu, type id %llu, amount %d (%zu item(s), %zu table id(s))\n", what.c_str(), static_cast<unsigned long long>(e.type),
                        static_cast<unsigned long long>(e.type_id), e.amount, reward.items.size(), reward.source_reward_tables.size());
        }
    }
    CHECK(!prefix.rewards.empty() && map_entries > 0 && keyed == map_entries,
          (what + ": the recorded reward holds an experience map, each entry keyed by the leveling type's record type id (" + std::to_string(keyed) + " of " + std::to_string(map_entries) + ")").c_str());
    const ItemProbe probe = probe_cache_item(rec.payload);
    std::printf("  [info] %s: the item is %zu bits, its instigator item's type id is %llu and it ends with the record %llu\n", what.c_str(), probe.item_bits, static_cast<unsigned long long>(probe.type_id),
                static_cast<unsigned long long>(probe.record));
    CHECK(probe.found && probe.type_id == 2616523457551378613ULL && probe.guid_or != 0 && (probe.record >> 48) == 0x5429u,
          (what + ": the item's front is the instigator item's type id, its back an instance guid and a record id of the design data").c_str());
}

void test_recorded() {
    std::printf("-- the quest blocks as recorded\n");
    const std::string path = recordings::find("quest_blocks.txt");
    if (path.empty()) { recordings::print_skip("quest_blocks.txt"); return; }
    const auto rec = load(path);
    const auto get = [&](const char* label) -> const Recorded* {
        const auto it = rec.find(label);
        if (it == rec.end()) { CHECK(false, (std::string("the recording has ") + label).c_str()); return nullptr; }
        return &it->second;
    };
    if (const Recorded* r = get("accept_component")) check_component_block(*r, "an accept's component block", 3);
    if (const Recorded* r = get("abandon_component")) check_component_block(*r, "an abandon's component block", 2);
    if (const Recorded* r = get("abandon_component_2")) check_component_block(*r, "a second abandon's component block", 2);
    if (const Recorded* r = get("login_component")) check_block_by_array(*r, "a new character's login block (24,361 bits: Welcome to Verra, its 32 objective markers, its 67 variables)", 3, 9);

    // the offer panel: QueuedSubDialogues as one RepLayout command
    const schema::ClassSchema& pc = schema_named("AoCPlayerControllerBP_C");
    const auto read_pc = [&](const Recorded& r) {
        return with_exact(r.payload, [&](const uint8_t* d, size_t, size_t n) -> std::optional<RepState> {
            size_t pos = 0;
            return read_rep_block(pc, d, n, pos);
        });
    };
    const schema::RepCommand* queued = pc.command("CurrentDialogueInstance.QueuedSubDialogues");
    CHECK(queued != nullptr, "the controller has the queue of offers");
    if (const Recorded* r = get("offer_item_quest")) {
        const auto st = read_pc(*r);
        CHECK(st.has_value(), "the offer panel's block reads to its last bit");
        if (st && queued) {
            const Value* v = st->get(queued->handle);
            const ArrayValue* a = v ? v->get_if<ArrayValue>() : nullptr;
            CHECK(a && a->elements.size() == 1, "one offer is queued");
            BunchWriter w;
            CHECK(v && write_value(*queued, pc.element_commands, *v, w, {}), "the queue writes again");
            // the recorded block: bDoChecksum, the handle, then the value
            const Bits mine(w);
            bool found = false;
            for (size_t start = 0; start + mine.size() <= r->payload.size() && !found; ++start) found = r->payload.slice(start, mine.size()) == mine;
            CHECK(found, ("the queue written again (" + std::to_string(mine.size()) + " bits) is in the recorded block bit for bit").c_str());
            if (a && !a->elements.empty()) {
                const auto& e = a->elements[0].values;
                const auto num = [&](uint16_t h) -> int64_t { const auto it = e.find(h); const auto* i = it == e.end() ? nullptr : it->second.get_if<int64_t>(); return i ? *i : -1; };
                const auto kind = e.find(1);
                CHECK(kind != e.end() && kind->second.get_if<uint64_t>() && *kind->second.get_if<uint64_t>() == 2, "its type is QuestAccept (2)");
                CHECK(num(15) > 0 && num(26) == num(15), "the preview names the quest the offer names");
            }
        }
    }
    if (const Recorded* r = get("accept_cleared")) {
        const auto st = read_pc(*r);
        CHECK(st.has_value(), "the emptied queue's block reads");
        const schema::RepCommand* exhaust = pc.command("CurrentDialogueInstance.ExhaustBehavior");
        if (st && queued && exhaust) {
            const Value* q = st->get(queued->handle);
            const ArrayValue* a = q ? q->get_if<ArrayValue>() : nullptr;
            CHECK(a && a->elements.empty(), "the queue is empty");
            BunchWriter w;
            CHECK(q && write_value(*queued, pc.element_commands, *q, w, {}) && w.bit_pos() == 24, "an empty queue is 24 bits");
            const Value* x = st->get(exhaust->handle);
            CHECK(x != nullptr, "ExhaustBehavior is written with it");
        }
    }

    // the client's calls
    const auto call_of = [&](const Recorded& r, const char* rpc_name) -> std::optional<RpcCall> {
        const auto calls = with_exact(r.payload, [&](const uint8_t* d, size_t, size_t n) -> std::optional<std::vector<RpcCall>> {
            size_t pos = 0;
            return read_rpc_fields(pc, d, n, pos, {});
        });
        if (!calls || calls->empty()) return std::nullopt;
        for (const RpcCall& c : *calls) {
            if (c.rpc && std::string(c.rpc->name) == rpc_name && c.decoded) return c;
        }
        return std::nullopt;
    };
    if (const Recorded* r = get("accept_response")) {
        const auto c = call_of(*r, "ServerSelectDialogueChoice");
        CHECK(c.has_value(), "the accept is a ServerSelectDialogueChoice that reads to its last bit");
        const auto parsed = c ? parse_dialogue_response(*c) : std::nullopt;
        CHECK(parsed && parsed->response_type == 2 && parsed->quest_response == 1 && c->param_bits == 184, "it is the quest panel's Accept: 184 bits");
    }
    for (const char* label : {"abandon_request", "abandon_request_2"}) {
        if (const Recorded* r = get(label)) {
            const auto c = call_of(*r, "ServerAbandonQuests");
            CHECK(c.has_value(), (std::string(label) + " is a ServerAbandonQuests that reads to its last bit").c_str());
            if (!c) continue;
            const auto* guids = c->params.values.count(1) ? c->params.values.at(1).get_if<ArrayValue>() : nullptr;
            const auto state = c->params.values.count(2) ? c->params.values.at(2).get_if<uint64_t>() : nullptr;
            CHECK(guids && guids->elements.size() == 1 && state && *state == 7, "it names one quest instance and the state Abandoned (7)");
        }
    }
    if (const Recorded* r = get("commission_component")) {
        const schema::ClassSchema& cls = quest_schema();
        const auto fields = with_exact(r->payload, [&](const uint8_t* d, size_t, size_t n) -> std::optional<std::vector<FastArrayField>> {
            size_t pos = 0;
            return read_fast_array_fields(cls, d, n, pos, {});
        });
        // (a commission pays: its reward lists items and experience maps the codec does not model, so this block is refused as a whole; its item's structure is checked around the reward)
        std::printf("  [info] a commission's block (7,670 bits): %s\n", fields ? "reads to its last bit" : "is refused (its reward has a map or an id list)");
        const ItemProbe commission = probe_cache_item(r->payload);
        CHECK(commission.found, "a commission's cache item is found by its headers alone");
        // the item's front and back are where the layout puts them: the instigator item's type id, then (at the end) the instance guid and a record id of the game's design data
        CHECK(commission.found && commission.type_id == 2616523457551378613ULL, "its front: the instigator item's type id is the item table's, as in an accept's");
        CHECK(commission.found && commission.guid_or != 0 && (commission.record >> 48) == 0x5429u, "its back: a guid and a record id of the design data, last");
        std::printf("  [info] the commission's item is %zu bits and ends with the record %llu\n", commission.item_bits, static_cast<unsigned long long>(commission.record));
        if (const Recorded* a = get("accept_component")) {
            const ItemProbe accept = probe_cache_item(a->payload);
            CHECK(accept.found && accept.item_bits == 2236 - 161 && accept.type_id == commission.type_id, "the same probe on the accept (read to its last bit): the 2,236-bit field less its 161-bit header, the same front");
            CHECK(accept.found && (accept.record >> 48) == (commission.record >> 48), "... and the same kind of record id at the back");
        }
    }
}

}  // namespace

// ---- the commission board's list ---------------------------------------------------------------------------------------------------

/// FCommissionBoardList through the registered codec, bit for bit (codecs/commission_board_codec.h has the layout; no recording holds a list, so these are the serializer's own sizes).
void test_commission_board_list() {
    std::printf("-- FCommissionBoardList: the board window's list\n");
    const StructCodecOps* ops = find_registered_struct_codec("FCommissionBoardList");
    CHECK(ops != nullptr, "the codec is registered under the client's struct name");
    if (!ops) return;
    const auto round = [&](const CommissionBoardList& list, Bits& bits_out) -> std::optional<CommissionBoardList> {
        BunchWriter w;
        if (!ops->write(Value(list), w, CodecOptions{})) return std::nullopt;
        bits_out = Bits(w);
        return with_exact(bits_out, [&](const uint8_t* d, size_t bytes, size_t n) -> std::optional<CommissionBoardList> {
            wire::PacketReader r(d, bytes, n);
            const std::optional<Value> v = ops->read(r, CodecOptions{});
            if (!v || r.pos() != n) return std::nullopt;
            const auto* back = v->get_if<CommissionBoardList>();
            return back ? std::optional<CommissionBoardList>(*back) : std::nullopt;
        });
    };
    {   // an empty list: NodeGuid 64, Guid 128, TimeOfLastRefresh 64, CommissionBoardRecordId 64, the count 32 = 352 bits
        CommissionBoardList empty;
        empty.node = 108646121231993LL;
        empty.guid = {0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u};
        empty.refreshed_at = 13471234.5;
        empty.record = 6064631047146700800LL;
        Bits bits;
        const auto back = round(empty, bits);
        CHECK(bits.size() == 352, "an empty list is 352 bits (64 + 128 + 64 + 64 + 32)");
        CHECK(bits.get(0, 64) == 108646121231993ULL && bits.get(64, 32) == 0x11111111u && bits.get(160, 32) == 0x44444444u && bits.get(192, 64) == std::bit_cast<uint64_t>(13471234.5) &&
                  bits.get(256, 64) == 6064631047146700800ULL && bits.get(320, 32) == 0,
              "... the node, the four words of the guid, the double, the record id and the count 0, in that order");
        CHECK(back && *back == empty, "it reads back");
    }
    {   // a list of 8 cards: the first with two objectives and a reward, the rest plain
        CommissionBoardList list;
        list.node = 108646121231993LL;
        list.guid = {1, 2, 3, 4};
        list.refreshed_at = 99.25;
        list.record = 6064633023379275776LL;
        for (uint32_t i = 0; i < 8; ++i) {
            CommissionCard c;
            c.instance = {100 + i, 200 + i, 300 + i, 400 + i};
            c.node = list.node;
            c.quest = 6064634349883364296LL + i;
            c.quest_type = 5949882024684912047LL;
            c.completed_already = i == 3;
            if (i == 0) {
                c.initial_objectives = {{6064632150017507328LL, 1120337494274161717LL}, {6064632228957520191LL, 1120337494274161717LL}};
                c.rewards.node_activity_experience = 250;
            }
            list.commissions.push_back(std::move(c));
        }
        Bits bits;
        const auto back = round(list, bits);
        CHECK(bits.size() == 352 + 8 * 576 + 2 * 128, "8 cards are 352 + 8 x 576 bits and each objective adds 128 (a card: 128 + 32 + 192 + 64 + 128 + 32)");
        CHECK(back && *back == list, "it reads back, every card, objective, reward word and flag");
        // the first card, field by field, in the client's order: QuestId (guid, type) at 352, the objective count, the objectives, the six reward words, NodeId, the instance guid, the flag word
        const size_t at = 352;
        CHECK(bits.get(at, 64) == 6064634349883364296ULL && bits.get(at + 64, 64) == 5949882024684912047ULL && bits.get(at + 128, 32) == 2 && bits.get(at + 160, 64) == 6064632150017507328ULL &&
                  bits.get(at + 224, 64) == 1120337494274161717ULL,
              "the first card: its QuestId (Guid, then TypeId), the objective count 2 and the first objective (its Guid, then its TypeId)");
        const size_t reward_at = at + 128 + 32 + 2 * 128;
        CHECK(bits.get(reward_at, 32) == 0 && bits.get(reward_at + 32, 32) == 250,
              "... then the reward: no items, 250 node activity experience");
        const size_t node_at = reward_at + 192;
        CHECK(bits.get(node_at, 64) == static_cast<uint64_t>(list.node) && bits.get(node_at + 64, 32) == 100 && bits.get(node_at + 96, 32) == 200 && bits.get(node_at + 128, 32) == 300 &&
                  bits.get(node_at + 160, 32) == 400 && bits.get(node_at + 192, 32) == 0,
              "... NodeId, the instance guid (its four words) and bCompletedAlready (0), in that order");
        const size_t fourth = at + (576 + 256) + 2 * 576;   // the fourth card follows the first (with its objectives) and two plain ones
        CHECK(bits.get(fourth + 576 - 32, 32) == 1, "the fourth card's bCompletedAlready is 1");
        // a list the reader must refuse: a count the bits cannot hold, an overlong objective list, a truncated list
        Bits big = bits;
        big.set(320, 0x7fffffffu, 32);
        const auto refused = with_exact(big, [&](const uint8_t* d, size_t bytes, size_t n) { wire::PacketReader r(d, bytes, n); return ops->read(r, CodecOptions{}); });
        CHECK(!refused, "a count the bits cannot hold is refused");
        Bits cut = bits.slice(0, bits.size() - 40);
        const auto truncated = with_exact(cut, [&](const uint8_t* d, size_t bytes, size_t n) { wire::PacketReader r(d, bytes, n); return ops->read(r, CodecOptions{}); });
        CHECK(!truncated, "a list that stops inside its last card is refused");
        CommissionBoardList many = list;
        many.commissions.resize(kMaxCommissionCards + 1, list.commissions[1]);
        BunchWriter w;
        CHECK(!ops->write(Value(many), w, CodecOptions{}), "a list of more cards than the limit is not written");
    }
}

/// The order of one card's fields on the wire.  The client's own element serializer reads an FQuestPreview as QuestId (its Guid, then its TypeId), InitialObjectives, BaseQuestRewards, NodeId, InstanceGuid (the
/// FGuid) and bCompletedAlready (a 32-bit word): the QuestId comes FIRST and the InstanceGuid after the NodeId, not the struct's order.  Every field here has a value of its own, so a swap cannot hide.
void test_commission_card_order() {
    std::printf("-- FCommissionBoardList: the order of a card's fields is the client's\n");
    const StructCodecOps* ops = find_registered_struct_codec("FCommissionBoardList");
    CHECK(ops != nullptr, "the codec is registered under the client's struct name");
    if (!ops) return;
    CommissionBoardList list;
    list.node = 108646121231993LL;
    list.guid = {0x11111111u, 0x22222222u, 0x33333333u, 0x44444444u};
    list.refreshed_at = 77.5;
    list.record = 6064633023379275776LL;
    CommissionCard c;
    c.instance = {0xA0A0A0A1u, 0xB0B0B0B2u, 0xC0C0C0C3u, 0xD0D0D0D4u};
    c.initial_objectives = {{6064632150017507328LL, 1120337494274161717LL}};
    c.rewards.node_activity_experience = 250;
    c.node = 108646121231993LL + 7;
    c.quest = 6064634349883364296LL;
    c.quest_type = 6732126019658962568LL;
    c.completed_already = true;
    list.commissions.push_back(c);
    BunchWriter w;
    CHECK(ops->write(Value(list), w, CodecOptions{}), "a list of one card is written");
    const Bits bits(w);
    // the header is 352 bits, ending with the count; then the card: QuestId 128, the count 32 and one objective 128, the reward 192, NodeId 64, InstanceGuid 128, the flag 32 = 704 bits
    CHECK(bits.size() == 352 + 704, "one card with one objective is 704 bits (the same fields as before, in the client's order)");
    CHECK(bits.get(320, 32) == 1, "the count of cards is 1");
    const size_t quest_at = 352;
    CHECK(bits.get(quest_at, 64) == static_cast<uint64_t>(c.quest) && bits.get(quest_at + 64, 64) == static_cast<uint64_t>(c.quest_type),
          "the first 128 bits of a card are its QuestId: the quest's Guid, then its TypeId");
    const size_t objectives_at = quest_at + 128;
    CHECK(bits.get(objectives_at, 32) == 1 && bits.get(objectives_at + 32, 64) == 6064632150017507328ULL && bits.get(objectives_at + 96, 64) == 1120337494274161717ULL,
          "... then InitialObjectives: the count 1 and the objective's Guid and TypeId");
    const size_t reward_at = objectives_at + 32 + 128;
    CHECK(bits.get(reward_at, 32) == 0 && bits.get(reward_at + 32, 32) == 250, "... then BaseQuestRewards (no items, 250 node activity experience)");
    const size_t node_at = reward_at + 192;
    CHECK(bits.get(node_at, 64) == static_cast<uint64_t>(c.node), "... then NodeId");
    const size_t instance_at = node_at + 64;
    CHECK(bits.get(instance_at, 32) == 0xA0A0A0A1u && bits.get(instance_at + 32, 32) == 0xB0B0B0B2u && bits.get(instance_at + 64, 32) == 0xC0C0C0C3u && bits.get(instance_at + 96, 32) == 0xD0D0D0D4u,
          "... then the 128 bits of InstanceGuid, the words A, B, C, D (what the client sends back to take the commission)");
    CHECK(bits.get(instance_at + 128, 32) == 1 && bits.size() == instance_at + 160, "... then bCompletedAlready, the last word");
    // read back, the same card, field by field
    const auto back = with_exact(bits, [&](const uint8_t* d, size_t bytes, size_t n) -> std::optional<CommissionBoardList> {
        wire::PacketReader r(d, bytes, n);
        const std::optional<Value> v = ops->read(r, CodecOptions{});
        if (!v || r.pos() != n) return std::nullopt;
        const auto* got = v->get_if<CommissionBoardList>();
        return got ? std::optional<CommissionBoardList>(*got) : std::nullopt;
    });
    CHECK(back && back->commissions.size() == 1 && back->commissions[0] == c && back->commissions[0].instance == c.instance && back->commissions[0].quest == c.quest &&
              back->commissions[0].quest_type == c.quest_type,
          "the reader takes the same order: the instance guid and the quest come back each in its own field");
}

int main() {
    test_codecs();
    test_commission_board_list();
    test_commission_card_order();
    test_schema();
    test_recorded();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
