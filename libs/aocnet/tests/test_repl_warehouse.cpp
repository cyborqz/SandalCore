// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  libs/aocnet/tests/test_repl_warehouse.cpp
//
//  Storage clerks, step 0: the warehouse window's RPCs (protocol/repl/warehouse_rpc.h, warehouse_codec.h) against what the retail server and client sent.
//
//    * ClientOpenWarehouseWindow and ClientReceiveWarehouseSummary as recorded: each read to its last bit with the schema entry of its RPC, parsed field for field, built again
//      from the typed form and written: the same bits.  The summaries are a town of the fourth level (9 item chunks, 10 material tabs, 1 cargo tab) and a village's.
//    * The client's three requests (the summary, the fetch, the visit).
//    * The storage payloads of an empty material tab (128 slots, an 8 x 16 grid), an empty item chunk (8 slots, a list) and an empty cargo tab (48 slots, 6 x 8): header and slots.
//    * The generated schemas of the two container classes and the owner's lists that name them.
//
//  The recorded blocks are read from the folder AOC_RECORDINGS_DIR names (warehouse_blocks.txt: one line per recorded content block, "label dir rep bits hex"); without them the
//  recorded part prints SKIP.
// ============================================================================
#include "recordings.h"
#include "test_support.h"

#include "protocol/repl/rpc.h"
#include "protocol/repl/storage_rpc.h"
#include "protocol/repl/warehouse_rpc.h"
#include "protocol/schema/generated/index.h"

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

const schema::RpcSchema& rpc_of(const char* cls, const char* name) {
    const schema::RpcSchema* r = schema_named(cls).rpc(name);
    if (!r) { std::printf("  [FAIL] no %s on %s\n", name, cls); std::exit(2); }
    return *r;
}

/// The recorded block as the calls it holds.
std::optional<std::vector<RpcCall>> calls_of(const Recorded& r, const char* cls) {
    return with_exact(r.payload, [&](const uint8_t* d, size_t, size_t n) -> std::optional<std::vector<RpcCall>> {
        size_t pos = 0;
        return read_rpc_fields(schema_named(cls), d, n, pos, {});
    });
}

/// The first call of the recorded block, which must be `name` with its parameters read to the last bit.
const RpcCall* first_call(const std::vector<RpcCall>& calls, const char* name, const std::string& what) {
    CHECK(!calls.empty(), (what + ": the block reads as RPC fields").c_str());
    if (calls.empty()) return nullptr;
    const RpcCall& c = calls.front();
    CHECK(c.rpc && std::string(c.rpc->name) == name && c.decoded, (what + ": it is " + name + " and its parameters read to the last bit").c_str());
    return c.rpc && std::string(c.rpc->name) == name && c.decoded ? &c : nullptr;
}

/// The field written again from `params`, compared with the recorded block's first bits.
void check_bits(const Recorded& rec, const char* cls, const schema::RpcSchema& rpc, const RpcParams& params, const std::string& what) {
    BunchWriter w;
    bool failed = false;
    write_rpc_field(schema_named(cls), rpc, params, w, {}, &failed);
    CHECK(!failed, (what + ": the writer takes the parameters").c_str());
    const Bits mine(w);
    const Bits theirs = rec.payload.slice(0, mine.size() <= rec.payload.size() ? mine.size() : rec.payload.size());
    CHECK(mine == theirs, (what + ": written again it is the recorded bits (" + std::to_string(mine.size()) + ")").c_str());
}

constexpr int64_t kGold = 6064628901272551424LL;          // the currency the costs are in
constexpr int64_t kCurrencyType = 223879564105432988LL;   // its record type id

void check_summary(const std::map<std::string, Recorded>& rec, const char* label, int64_t node, const std::vector<bool>& chunks_available, const std::vector<bool>& tabs_available) {
    const std::string what = label;
    const auto it = rec.find(label);
    if (it == rec.end()) { CHECK(false, (what + ": the recording has the block").c_str()); return; }
    const auto calls = calls_of(it->second, "AoCPlayerControllerBP_C");
    if (!calls) { CHECK(false, (what + ": the block reads").c_str()); return; }
    const RpcCall* c = first_call(*calls, "ClientReceiveWarehouseSummary", what);
    if (!c) return;
    CHECK(c->param_bits == 6068, (what + ": the parameters are 6,068 bits").c_str());
    const auto s = parse_warehouse_summary(*c);
    CHECK(s.has_value(), (what + ": the typed form reads").c_str());
    if (!s) return;
    CHECK(s->id.area == kWarehouseAreaNode && s->id.record == node, (what + ": the warehouse is the node's").c_str());
    CHECK(s->resource_def == 6064631794324733952LL && s->crate_def == 6064632025620086784LL, (what + ": the two defs are the default material tabs' and the default cargo tab's").c_str());
    CHECK(s->chunks.size() == 9 && s->tabs.size() == 10 && s->crates.size() == 1, (what + ": 9 item chunks, 10 material tabs and 1 cargo tab").c_str());
    if (s->chunks.size() == 9 && s->tabs.size() == 10 && s->crates.size() == 1) {
        // the free ones list no cost; every other one lists one cost, in gold, of the amount the data names
        CHECK(s->chunks[0].record == 6064631806178426880LL && s->chunks[0].available && s->chunks[0].costs.empty(), (what + ": the base item chunk is free and available").c_str());
        CHECK(s->tabs[0].record == 6064631957531525120LL && s->tabs[0].available && s->tabs[0].costs.empty(), (what + ": the base material tab is free and available").c_str());
        CHECK(s->crates[0].record == 6064631963946647553LL && s->crates[0].available && s->crates[0].costs.empty(), (what + ": the cargo tab is free and available").c_str());
        const double chunk_gold[9] = {0, 1, 5, 5, 10, 10, 15, 15, 20};
        const double tab_gold[10] = {0, 0, 1, 5, 5, 10, 10, 15, 15, 20};
        bool costs_ok = true;
        for (size_t i = 1; i < 9; ++i) {
            costs_ok = costs_ok && s->chunks[i].costs.size() == 1 && s->chunks[i].costs[0].currency == kGold && s->chunks[i].costs[0].type_id == kCurrencyType &&
                       s->chunks[i].costs[0].value == chunk_gold[i];
        }
        for (size_t i = 1; i < 10; ++i) {
            costs_ok = costs_ok && s->tabs[i].costs.size() == 1 && s->tabs[i].costs[0].currency == kGold && s->tabs[i].costs[0].type_id == kCurrencyType &&
                       s->tabs[i].costs[0].value == tab_gold[i];
        }
        CHECK(costs_ok, (what + ": the costs are the data's (chunks 1 5 5 10 10 15 15 20 gold, tabs 0 1 5 5 10 10 15 15 20)").c_str());
        bool avail_ok = true;
        for (size_t i = 0; i < 9; ++i) avail_ok = avail_ok && s->chunks[i].available == chunks_available[i];
        for (size_t i = 0; i < 10; ++i) avail_ok = avail_ok && s->tabs[i].available == tabs_available[i];
        CHECK(avail_ok, (what + ": availability is what the character's standing gives").c_str());
    }
    // built again from the typed form: the recorded bits
    const auto params = warehouse_summary_params(rpc_of("AoCPlayerControllerBP_C", "ClientReceiveWarehouseSummary"), *s);
    CHECK(params.has_value(), (what + ": the typed form builds parameters again").c_str());
    if (params) check_bits(it->second, "AoCPlayerControllerBP_C", rpc_of("AoCPlayerControllerBP_C", "ClientReceiveWarehouseSummary"), *params, what);
}

void check_payload(const std::map<std::string, Recorded>& rec, const char* label, int slots, double columns, double rows) {
    const std::string what = label;
    const auto it = rec.find(label);
    if (it == rec.end()) { CHECK(false, (what + ": the recording has the block").c_str()); return; }
    const auto calls = calls_of(it->second, "PlayerPawn_C");
    if (!calls) { CHECK(false, (what + ": the block reads").c_str()); return; }
    const RpcCall* c = first_call(*calls, "ClientReceiveStoragePayload", what);
    if (!c) return;
    const auto p = parse_storage_payload(*c);
    CHECK(p.has_value(), (what + ": the typed form reads").c_str());
    if (!p) return;
    CHECK(p->maximum_items == slots && static_cast<int>(p->storage.size()) == slots, (what + ": " + std::to_string(slots) + " slots").c_str());
    CHECK(p->dimension.x == columns && p->dimension.y == rows, (what + ": the grid is " + std::to_string(static_cast<int>(columns)) + " x " + std::to_string(static_cast<int>(rows))).c_str());
    CHECK(filled_slots(*p) == 0 && p->override_matrix.empty() && p->container_name.empty() && !p->client_retrieve_only, (what + ": nothing lies in it, no matrix, no name, not read-only").c_str());
    CHECK(p->maximum_weight == 0 && !p->loot_fountain_on_death && !p->randomize_angular, (what + ": the weights, impulses and loot flags are zero").c_str());
    const auto params = storage_payload_params(rpc_of("PlayerPawn_C", "ClientReceiveStoragePayload"), *p);
    CHECK(params.has_value(), (what + ": the typed form builds parameters again").c_str());
    if (params) check_bits(it->second, "PlayerPawn_C", rpc_of("PlayerPawn_C", "ClientReceiveStoragePayload"), *params, what);
}

void test_recorded() {
    std::printf("-- the window's calls as recorded\n");
    const std::string path = recordings::find("warehouse_blocks.txt");
    if (path.empty()) { recordings::print_skip("warehouse_blocks.txt"); return; }
    const auto rec = load(path);

    // ClientOpenWarehouseWindow(WarehouseId{Node, Joeva}, 7): 75 bits
    if (const auto it = rec.find("open_window"); it != rec.end()) {
        const auto calls = calls_of(it->second, "AoCPlayerControllerBP_C");
        const RpcCall* c = calls ? first_call(*calls, "ClientOpenWarehouseWindow", "the window") : nullptr;
        if (c) {
            CHECK(c->param_bits == 75, "the window: the parameters are 75 bits");
            const auto o = parse_open_warehouse_window(*c);
            CHECK(o && o->id.area == kWarehouseAreaNode && o->id.record == 108646121231993LL && o->access_config == kAccessClerk, "the window: the node's warehouse, the clerk's access config 7");
            if (o) {
                const auto params = open_warehouse_window_params(rpc_of("AoCPlayerControllerBP_C", "ClientOpenWarehouseWindow"), o->id, o->access_config);
                CHECK(params.has_value(), "the window: the typed form builds parameters again");
                if (params) check_bits(it->second, "AoCPlayerControllerBP_C", rpc_of("AoCPlayerControllerBP_C", "ClientOpenWarehouseWindow"), *params, "the window");
            }
        }
    } else {
        CHECK(false, "the recording has the window block");
    }

    // the summaries: Joeva (a town of the fourth level, the character no citizen: General rows of levels 3 and 4 may be bought), Kal Torhum's village
    check_summary(rec, "summary_town", 108646121231993LL, {true, false, true, false, true, false, false, false, false}, {true, false, false, true, false, true, false, false, false, false});
    // (Kal Torhum's character holds a rank there that opens the citizen rows of levels 3 and 4 too)
    check_summary(rec, "summary_kal_torhum", 6064633652044300331LL, {true, true, true, true, true, false, false, false, false}, {true, true, true, true, true, true, false, false, false, false});

    // the client's requests
    if (const auto it = rec.find("request_summary"); it != rec.end()) {
        const auto calls = calls_of(it->second, "AoCPlayerControllerBP_C");
        const RpcCall* c = calls ? first_call(*calls, "ServerRequestWarehouseSummary", "the summary request") : nullptr;
        if (c) {
            CHECK(c->param_bits == 68, "the summary request: 68 bits");
            const auto q = parse_warehouse_request(*c);
            CHECK(q && q->id.area == kWarehouseAreaNode && q->id.record == 108646121231993LL, "the summary request names the node");
        }
    }
    if (const auto it = rec.find("request_fetch_general"); it != rec.end()) {
        const auto calls = calls_of(it->second, "PlayerPawn_C");
        const RpcCall* c = calls ? first_call(*calls, "ServerFetchWarehouse", "the fetch") : nullptr;
        if (c) {
            CHECK(c->param_bits == 76, "the fetch: 76 bits (the storage type left at its default)");
            const auto q = parse_warehouse_request(*c);
            CHECK(q && q->id.record == 108646121231993LL && q->access_config == kAccessClerk && q->storage_type == kStorageGeneral, "the fetch names the node, the config 7 and the general storage");
        }
    }
    if (const auto it = rec.find("request_visit"); it != rec.end()) {
        const auto calls = calls_of(it->second, "AoCPlayerControllerBP_C");
        const RpcCall* c = calls ? first_call(*calls, "ServerVisitWarehouse", "the visit") : nullptr;
        if (c) {
            CHECK(c->param_bits == 75, "the visit: 75 bits");
            const auto q = parse_warehouse_request(*c);
            CHECK(q && q->id.record == 6064633652044300331LL && q->access_config == kAccessClerk, "the visit names the node and the config 7");
        }
    }

    // the containers' empty payloads: an 8 x 16 tab, an 8-slot chunk (a list), a 6 x 8 cargo tab
    std::printf("-- the containers' payloads as recorded\n");
    check_payload(rec, "payload_tab_empty", 128, 8, 16);
    check_payload(rec, "payload_chunk_empty", 8, 0, 0);
    check_payload(rec, "payload_cargo_empty", 48, 6, 8);
}

void test_schema() {
    std::printf("-- the field set\n");
    const schema::RpcSchema& open = rpc_of("AoCPlayerControllerBP_C", "ClientOpenWarehouseWindow");
    for (const char* p : {"WarehouseId.Area", "WarehouseId.AreaRecordGuid", "StorageAccessConfig"}) CHECK(rpc_command(open, p) != nullptr, (std::string("the window RPC has ") + p).c_str());
    const schema::RpcSchema& sum = rpc_of("AoCPlayerControllerBP_C", "ClientReceiveWarehouseSummary");
    for (const char* p : {"Summary.Id.Area", "Summary.Id.AreaRecordGuid", "Summary.ResourceWarehouseStorageDefRecordGuid", "Summary.CrateWarehouseStorageDefRecordGuid", "Summary.ItemChunkSummaries",
                          "Summary.MaterialTabSummaries", "Summary.CrateTabSummaries"}) {
        CHECK(rpc_command(sum, p) != nullptr, (std::string("the summary RPC has ") + p).c_str());
    }

    // a summary built here reads back the same
    WarehouseSummary s;
    s.id = WarehouseId{kWarehouseAreaNode, 108646121231993LL};
    s.resource_def = 6064631794324733952LL;
    s.crate_def = 6064632025620086784LL;
    s.chunks.push_back({6064631806178426880LL, true, {}});
    s.chunks.push_back({6064631901618372609LL, false, {{kGold, kCurrencyType, 5.0}}});
    s.tabs.push_back({6064631957531525120LL, true, {}});
    s.crates.push_back({6064631963946647553LL, true, {}});
    const auto params = warehouse_summary_params(sum, s);
    CHECK(params.has_value(), "a summary builds parameters");
    if (params) {
        RpcCall call;
        call.rpc = &sum; call.params = *params; call.decoded = true;
        const auto back = parse_warehouse_summary(call);
        CHECK(back && *back == s, "built parameters parse back to the same summary");
    }
    // an entry that lists more costs than the codec writes is refused, and a bool above 1 does not read
    WarehouseSummaryEntry crowded;
    crowded.costs.resize(kMaxWarehouseCosts + 1);
    CHECK(!warehouse_entry_fits(crowded), "an entry of too many costs does not fit");

    // buying an item chunk: the call carries the record and nothing else; a refusal is the pawn's ClientReportWarehouseError with an EWarehouseError number
    std::printf("-- the purchase call and the error\n");
    const schema::RpcSchema& buy = rpc_of("AoCPlayerControllerBP_C", "ServerPurchaseWarehouseStorageItemChunk");
    CHECK(rpc_command(buy, "WarehouseStorageItemChunkGuid") != nullptr, "the purchase call has the chunk's record");
    {
        RpcParams p;
        CHECK(set_rpc_param(buy, p, "WarehouseStorageItemChunkGuid", Value::i64(6064631901618372609LL)), "the record is set");
        RpcCall call;
        call.rpc = &buy; call.params = p; call.decoded = true;
        const auto record = parse_purchase_item_chunk(call);
        CHECK(record && *record == 6064631901618372609LL, "the purchase call reads back its record");
        call.decoded = false;
        CHECK(!parse_purchase_item_chunk(call), "an undecoded call is not read");
        RpcParams none;
        RpcCall empty;
        empty.rpc = &buy; empty.params = none; empty.decoded = true;
        CHECK(!parse_purchase_item_chunk(empty), "a call with no record (0) is not a purchase");
        RpcCall other;
        other.rpc = &rpc_of("AoCPlayerControllerBP_C", "ServerRequestWarehouseSummary"); other.params = p; other.decoded = true;
        CHECK(!parse_purchase_item_chunk(other), "another call is not read as a purchase");
    }
    const schema::RpcSchema& report = rpc_of("PlayerPawn_C", "ClientReportWarehouseError");
    CHECK(rpc_command(report, "WarehouseError") != nullptr, "the pawn's error call has the error");
    for (const uint8_t error : {0, 1, 2, 5, 6, 7, 8, 9, 10}) {
        const auto params = warehouse_error_params(report, error);
        BunchWriter w;
        bool failed = false;
        const size_t bits = params ? write_rpc_params(report, *params, w, {}, &failed) : 0;
        CHECK(params && bits > 0 && !failed, (std::string("the error ") + std::to_string(error) + " writes").c_str());
    }
    CHECK(!warehouse_error_params(buy, 5), "the error's parameters are only for its own RPC");

    // buying a material tab: the call carries the tab's record and nothing else
    const schema::RpcSchema& buy_tab = rpc_of("AoCPlayerControllerBP_C", "ServerPurchaseWarehouseStorageMaterialTab");
    CHECK(rpc_command(buy_tab, "WarehouseStorageMaterialTabRecordId") != nullptr, "the tab purchase call has the tab's record");
    {
        RpcParams p;
        CHECK(set_rpc_param(buy_tab, p, "WarehouseStorageMaterialTabRecordId", Value::i64(6064631901460365316LL)), "the tab's record is set");
        RpcCall call;
        call.rpc = &buy_tab; call.params = p; call.decoded = true;
        const auto record = parse_purchase_material_tab(call);
        CHECK(record && *record == 6064631901460365316LL, "the tab purchase call reads back its record");
        CHECK(!parse_purchase_item_chunk(call), "and is not read as a chunk's purchase");
        call.decoded = false;
        CHECK(!parse_purchase_material_tab(call), "an undecoded call is not read");
        RpcParams none;
        RpcCall empty;
        empty.rpc = &buy_tab; empty.params = none; empty.decoded = true;
        CHECK(!parse_purchase_material_tab(empty), "a call with no record (0) is not a purchase");
        RpcCall chunk;
        chunk.rpc = &buy; chunk.params = p; chunk.decoded = true;
        CHECK(!parse_purchase_material_tab(chunk), "the chunk's purchase call is not read as a tab's");
        RpcCall other;
        other.rpc = &rpc_of("AoCPlayerControllerBP_C", "ServerRequestWarehouseSummary"); other.params = p; other.decoded = true;
        CHECK(!parse_purchase_material_tab(other), "another call is not read as a purchase");
    }

    // giving a material tab a job (or the empty choice, which resets it): the job's record, the tab's index in its town and the kind of storage; the call names no town
    std::printf("-- the tab job call\n");
    const schema::RpcSchema& job = rpc_of("AoCPlayerControllerBP_C", "ServerSpecializeWarehouseContainer");
    for (const char* p : {"SpecializedWarehouseTabDetailsRecordId", "WarehouseIndex", "StorageType"}) {
        CHECK(rpc_command(job, p) != nullptr, (std::string("the tab job call has ") + p).c_str());
    }
    CHECK(rpc_command(job, "WarehouseId.AreaRecordGuid") == nullptr && rpc_command(job, "WarehouseId.Area") == nullptr, "and it names no town");
    {
        const auto call_of = [&](int64_t record, int64_t index, uint64_t type, bool decoded = true) {
            RpcParams p;
            if (record != 0) CHECK(set_rpc_param(job, p, "SpecializedWarehouseTabDetailsRecordId", Value::i64(record)), "the job's record is set");
            if (index != 0) CHECK(set_rpc_param(job, p, "WarehouseIndex", Value::i64(index)), "the tab's index is set");
            if (type != 0) CHECK(set_rpc_param(job, p, "StorageType", Value::u64(type)), "the storage type is set");
            RpcCall call;
            call.rpc = &job; call.params = p; call.decoded = decoded;
            return call;
        };
        const auto read = parse_specialize_tab(call_of(6064632287122489388LL, 3, 0));
        CHECK(read && read->record == 6064632287122489388LL && read->index == 3 && read->storage_type == 0, "the three fields read back (a type left at 0 is not on the wire)");
        const auto first = parse_specialize_tab(call_of(6064632287053611020LL, 0, 0));
        CHECK(first && first->index == 0 && first->storage_type == 0, "an index left at 0 (the free base tab's) reads as 0");
        const auto crates = parse_specialize_tab(call_of(6064632287053611020LL, 1, 1));
        CHECK(crates && crates->storage_type == 1 && crates->index == 1, "a storage type of 1 reads");
        const auto largest = parse_specialize_tab(call_of(6064632287053611020LL, 2147483647LL, 2));
        CHECK(largest && largest->index == 2147483647 && largest->storage_type == 2, "the largest index and a type of 2 read");
        CHECK(!parse_specialize_tab(call_of(6064632287122489388LL, 3, 0, false)), "an undecoded call is not read");
        const auto empty_choice = parse_specialize_tab(call_of(0, 3, 0));
        CHECK(empty_choice && empty_choice->record == 0 && empty_choice->index == 3 && empty_choice->storage_type == 0,
              "a call that leaves the record out (the empty choice of the list) reads as record 0, with its index");
        const auto bare = parse_specialize_tab(call_of(0, 0, 0));
        CHECK(bare && bare->record == 0 && bare->index == 0 && bare->storage_type == 0, "a call that leaves all three out reads as record 0 of the tab 0, General");
        CHECK(!parse_specialize_tab(call_of(-5, 3, 0)), "a negative record is not read");
        CHECK(!parse_specialize_tab(call_of(-1, 0, 0)), "a negative record is not read for the tab 0 either");
        CHECK(!parse_specialize_tab(call_of(0, -1, 0)) && !parse_specialize_tab(call_of(0, 3, 3)), "the empty choice with a negative index or a type above 2 is not read either");
        {   // the empty choice as it goes over the wire: the record is a default parameter and is left out, so only the index is written; the bits read back to the same call
            RpcParams wire_params;
            CHECK(set_rpc_param(job, wire_params, "WarehouseIndex", Value::i64(2)), "(the index is set, the record left out)");
            BunchWriter w;
            bool failed = false;
            const size_t bits = write_rpc_params(job, wire_params, w, {}, &failed);
            size_t pos = 0;
            const auto back = read_rpc_params(job, w.data(), w.bit_pos(), pos);
            CHECK(!failed && bits > 0 && bits == w.bit_pos() && back && pos == w.bit_pos(), "a call with the record left out is written and read back to the last bit");
            if (back) {
                RpcCall wire;
                wire.rpc = &job; wire.params = *back; wire.decoded = true; wire.param_pos = 0; wire.param_bits = bits;
                const auto read_wire = parse_specialize_tab(wire);
                CHECK(read_wire && read_wire->record == 0 && read_wire->index == 2 && read_wire->storage_type == 0, "and it reads as record 0 of the tab 2");
            }
        }
        CHECK(!parse_specialize_tab(call_of(6064632287122489388LL, -1, 0)), "a negative index is not read");
        CHECK(!parse_specialize_tab(call_of(6064632287122489388LL, 3, 3)), "a storage type above 2 is not read");
        RpcCall other;
        other.rpc = &buy_tab; other.params = call_of(6064632287122489388LL, 3, 0).params; other.decoded = true;
        CHECK(!parse_specialize_tab(other), "another call is not read as a tab job");
        RpcCall wrong = call_of(6064632287122489388LL, 3, 0);
        RpcParams odd;
        odd.values[rpc_command(job, "SpecializedWarehouseTabDetailsRecordId")->handle] = Value::u64(7);
        wrong.params = odd;
        CHECK(!parse_specialize_tab(wrong), "a record of the wrong kind of value is not read");
        CHECK(!parse_purchase_material_tab(call_of(6064632287122489388LL, 3, 0)), "and a tab job is not read as a tab's purchase");
    }

    // the two container classes (generated from the client's class layout) and the owner's lists that name them
    std::printf("-- the generated schemas\n");
    const schema::ClassSchema* tab = schema::gen::find_class_schema("UWarehouseResourceStorageComponent");
    const schema::ClassSchema* chunk = schema::gen::find_class_schema("UNodeItemStorageComponent");
    CHECK(tab && chunk, "both container classes have a schema");
    if (tab) {
        for (const char* p : {"ItemLocationType", "WarehouseId.Area", "WarehouseId.AreaRecordGuid", "PlayerGuid.A", "PlayerGuid.D", "ResourceStorageComponentIndex", "WarehouseStorageMaterialTabRecordGuid",
                              "SpecializedWarehouseTabDetailsRecordGuid", "StorageType", "bWithdrawOnly", "bReadOnly", "bIsMemberStorage"}) {
            CHECK(tab->command(p) != nullptr, (std::string("the tab class has ") + p).c_str());
        }
        CHECK(tab->command("bReadOnly") && tab->command("bReadOnly")->handle == 16, "bReadOnly is handle 16");
    }
    if (chunk) {
        for (const char* p : {"ItemLocationType", "NodeGuid", "PlayerGuid.A", "PlayerGuid.D", "WarehouseStorageItemChunkRecordId", "bWithdrawOnly"}) {
            CHECK(chunk->command(p) != nullptr, (std::string("the chunk class has ") + p).c_str());
        }
    }
    const schema::ClassSchema& owner = schema_named("UOwnerInfoComponent");
    for (const char* p : {"NodeItemContainers", "NodeResourceWarehouse.ActiveComponents", "NodeCrateWarehouse.ActiveComponents", "WarehouseMaterialTabsByIds"}) {
        CHECK(owner.command(p) != nullptr, (std::string("OwnerInfo has ") + p).c_str());
    }
}

}  // namespace

int main() {
    test_schema();
    test_recorded();
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
