// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  protocol/repl/crate_rpc.h  (personal storage crates; header only)
//
//  Typed builders & parsers for the AAoCPlayerController personal crate RPCs:
//    client -> server:
//      ServerFetchCrateData (#506)   (CrateGuid: FGuid, Node: Int64)
//      ServerPackCrate      (#729)   (Description: FCratePackDescription)
//      ServerUnpackCrate    (#1001)  (CrateItemId: FGuid, bInCaravan: Bool)
//    server -> client:
//      ClientReceiveCrateData           (#220) (CrateData: FAoCClientCrateContent)
//      ClientNotifyCratePackingResult   (#184) (InResult: ECratePackResult 2b)
//      ClientNotifyCrateUnpackingResult (#185) (InResult: ECrateUnpackResult 2b)
// ============================================================================
#pragma once

#include "protocol/emit/intrepid_netguid.h"
#include "protocol/repl/item_codec.h"
#include "protocol/repl/rpc.h"
#include "protocol/repl/rpc_fields.h"
#include "protocol/repl/value.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aoc { namespace protocol { namespace repl {

/// ECratePackResult (2-bit enum).
enum class CratePackResult : uint8_t {
    Success = 0,
    GenericAlert = 1,
    Failure = 2,
};

/// ECrateUnpackResult (2-bit enum).
enum class CrateUnpackResult : uint8_t {
    Success = 0,
    GenericAlert = 1,
    Failure = 2,
};

/// ServerFetchCrateData(CrateGuid, Node).
struct FetchCrateDataRequest {
    GuidValue crate_guid;
    int64_t   node = 0;
    bool operator==(const FetchCrateDataRequest&) const = default;
};

/// One entry in FAoCClientCrateContent::Contents.
struct CrateContentEntry {
    ItemInstance item;
    uint32_t     index_x = 0;
    uint32_t     index_y = 0;
    bool operator==(const CrateContentEntry&) const = default;
};

/// ClientReceiveCrateData(CrateData: FAoCClientCrateContent).
struct ClientCrateContent {
    GuidValue                      crate_id;
    int64_t                        crate_type = 0;
    int64_t                        item = 0;
    std::vector<CrateContentEntry> contents;
    bool operator==(const ClientCrateContent&) const = default;
};

/// One entry in FCratePackDescription::Items.
struct CratePackItem {
    GuidValue                  stack;
    emit::FIntrepidNetworkGUID source;
    int32_t                    quantity = 0;
    int32_t                    dest_x = 0;
    int32_t                    dest_y = 0;
    bool operator==(const CratePackItem&) const = default;
};

/// ServerPackCrate(Description: FCratePackDescription).
struct PackCrateRequest {
    GuidValue                  crate_item;
    emit::FIntrepidNetworkGUID crate_item_storage;
    std::vector<CratePackItem> items;
    emit::FIntrepidNetworkGUID cargo_storage_dest;
    int32_t                    cargo_storage_dest_slot = 0;
    bool operator==(const PackCrateRequest&) const = default;
};

/// ServerUnpackCrate(CrateItemId, bInCaravan).
struct UnpackCrateRequest {
    GuidValue crate_item_id;
    bool      in_caravan = false;
    bool operator==(const UnpackCrateRequest&) const = default;
};

namespace crate_detail {

inline bool call_is(const RpcCall& call, std::string_view name) {
    return call.rpc && call.decoded && call.rpc->name && std::string_view(call.rpc->name) == name;
}

inline Value i32_val(int32_t v) { return Value::i64(static_cast<int64_t>(v)); }

inline bool set_guid(const schema::RpcSchema& rpc, RpcParams& params, std::string_view prefix, const GuidValue& g) {
    const std::string p(prefix);
    return set_rpc_param(rpc, params, p + ".A", i32_val(static_cast<int32_t>(g.a))) &&
           set_rpc_param(rpc, params, p + ".B", i32_val(static_cast<int32_t>(g.b))) &&
           set_rpc_param(rpc, params, p + ".C", i32_val(static_cast<int32_t>(g.c))) &&
           set_rpc_param(rpc, params, p + ".D", i32_val(static_cast<int32_t>(g.d)));
}

inline bool read_guid(const RpcCall& call, std::string_view prefix, GuidValue& out) {
    const std::string p(prefix);
    const auto a = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, p + ".A"), 0);
    const auto b = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, p + ".B"), 0);
    const auto c = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, p + ".C"), 0);
    const auto d = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, p + ".D"), 0);
    if (!a || !b || !c || !d) return false;
    out.a = static_cast<uint32_t>(static_cast<int32_t>(*a));
    out.b = static_cast<uint32_t>(static_cast<int32_t>(*b));
    out.c = static_cast<uint32_t>(static_cast<int32_t>(*c));
    out.d = static_cast<uint32_t>(static_cast<int32_t>(*d));
    return true;
}

inline bool read_elem_guid(const ElementState& e, uint16_t ha, uint16_t hb, uint16_t hc, uint16_t hd, GuidValue& out) {
    const auto a = rpcf::int_or(rpcf::element_value(e, ha), 0);
    const auto b = rpcf::int_or(rpcf::element_value(e, hb), 0);
    const auto c = rpcf::int_or(rpcf::element_value(e, hc), 0);
    const auto d = rpcf::int_or(rpcf::element_value(e, hd), 0);
    if (!a || !b || !c || !d) return false;
    out.a = static_cast<uint32_t>(static_cast<int32_t>(*a));
    out.b = static_cast<uint32_t>(static_cast<int32_t>(*b));
    out.c = static_cast<uint32_t>(static_cast<int32_t>(*c));
    out.d = static_cast<uint32_t>(static_cast<int32_t>(*d));
    return true;
}

inline bool read_obj(const Value* v, emit::FIntrepidNetworkGUID& out) {
    out = {};
    if (!v) return true;
    const auto* g = v->get_if<emit::FIntrepidNetworkGUID>();
    if (!g) return false;
    out = *g;
    return true;
}

}  // namespace crate_detail

// ---- ServerFetchCrateData (#506) -------------------------------------------------------------------

inline std::optional<RpcParams> fetch_crate_data_params(const schema::RpcSchema& rpc, const FetchCrateDataRequest& r) {
    if (!rpc.name || std::string_view(rpc.name) != "ServerFetchCrateData") return std::nullopt;
    RpcParams params;
    if (!crate_detail::set_guid(rpc, params, "CrateGuid", r.crate_guid)) return std::nullopt;
    if (r.node != 0 && !set_rpc_param(rpc, params, "Node", Value::i64(r.node))) return std::nullopt;
    return params;
}

inline std::optional<FetchCrateDataRequest> parse_fetch_crate_data(const RpcCall& call) {
    if (!crate_detail::call_is(call, "ServerFetchCrateData")) return std::nullopt;
    FetchCrateDataRequest r;
    if (!crate_detail::read_guid(call, "CrateGuid", r.crate_guid)) return std::nullopt;
    const auto node = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "Node"), 0);
    if (!node) return std::nullopt;
    r.node = *node;
    return r;
}

// ---- ClientReceiveCrateData (#220) -----------------------------------------------------------------

inline std::optional<RpcParams> receive_crate_data_params(const schema::RpcSchema& rpc, const ClientCrateContent& c) {
    if (!rpc.name || std::string_view(rpc.name) != "ClientReceiveCrateData") return std::nullopt;
    const schema::RepCommand* arr_cmd = rpc_command(rpc, "CrateData.Contents");
    if (!arr_cmd) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *arr_cmd);
    const uint16_t h_item = rpcf::local(elems, "Contents.Item");
    const uint16_t h_x = rpcf::local(elems, "Contents.IndexX");
    const uint16_t h_y = rpcf::local(elems, "Contents.IndexY");
    if (!h_item || !h_x || !h_y) return std::nullopt;

    RpcParams params;
    if (!crate_detail::set_guid(rpc, params, "CrateData.CrateId", c.crate_id) ||
        !set_rpc_param(rpc, params, "CrateData.CrateType", Value::i64(c.crate_type)) ||
        !set_rpc_param(rpc, params, "CrateData.Item", Value::i64(c.item))) {
        return std::nullopt;
    }
    ArrayValue arr;
    arr.elements.reserve(c.contents.size());
    for (const CrateContentEntry& entry : c.contents) {
        ElementState e;
        e.values[h_item] = Value(entry.item);
        e.values[h_x] = Value::u64(entry.index_x);
        e.values[h_y] = Value::u64(entry.index_y);
        arr.elements.push_back(std::move(e));
    }
    if (!set_rpc_param(rpc, params, "CrateData.Contents", Value(std::move(arr)))) return std::nullopt;
    return params;
}

inline std::optional<ClientCrateContent> parse_receive_crate_data(const RpcCall& call) {
    if (!crate_detail::call_is(call, "ClientReceiveCrateData")) return std::nullopt;
    ClientCrateContent c;
    if (!crate_detail::read_guid(call, "CrateData.CrateId", c.crate_id)) return std::nullopt;
    const auto ct = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "CrateData.CrateType"), 0);
    const auto item = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "CrateData.Item"), 0);
    if (!ct || !item) return std::nullopt;
    c.crate_type = *ct;
    c.item = *item;
    if (const Value* v = rpcf::value_of(*call.rpc, call.params, "CrateData.Contents")) {
        const ArrayValue* arr = v->get_if<ArrayValue>();
        const schema::RepCommand* arr_cmd = rpc_command(*call.rpc, "CrateData.Contents");
        if (!arr || !arr_cmd) return std::nullopt;
        const auto elems = rpcf::elements_of(*call.rpc, *arr_cmd);
        const uint16_t h_item = rpcf::local(elems, "Contents.Item");
        const uint16_t h_x = rpcf::local(elems, "Contents.IndexX");
        const uint16_t h_y = rpcf::local(elems, "Contents.IndexY");
        if (!h_item || !h_x || !h_y) return std::nullopt;
        c.contents.reserve(arr->elements.size());
        for (const ElementState& e : arr->elements) {
            CrateContentEntry entry;
            if (const Value* iv = rpcf::element_value(e, h_item)) {
                const auto* inst = iv->get_if<ItemInstance>();
                if (!inst) return std::nullopt;
                entry.item = *inst;
            }
            const auto ix = rpcf::uint_or(rpcf::element_value(e, h_x), 0);
            const auto iy = rpcf::uint_or(rpcf::element_value(e, h_y), 0);
            if (!ix || !iy || *ix > 0xFFFFFFFFull || *iy > 0xFFFFFFFFull) return std::nullopt;
            entry.index_x = static_cast<uint32_t>(*ix);
            entry.index_y = static_cast<uint32_t>(*iy);
            c.contents.push_back(std::move(entry));
        }
    }
    return c;
}

// ---- ServerPackCrate (#729) ------------------------------------------------------------------------

inline std::optional<RpcParams> pack_crate_params(const schema::RpcSchema& rpc, const PackCrateRequest& r) {
    if (!rpc.name || std::string_view(rpc.name) != "ServerPackCrate") return std::nullopt;
    const schema::RepCommand* arr_cmd = rpc_command(rpc, "Description.Items");
    if (!arr_cmd) return std::nullopt;
    const auto elems = rpcf::elements_of(rpc, *arr_cmd);
    const uint16_t ha = rpcf::local(elems, "Items.Stack.A");
    const uint16_t hb = rpcf::local(elems, "Items.Stack.B");
    const uint16_t hc = rpcf::local(elems, "Items.Stack.C");
    const uint16_t hd = rpcf::local(elems, "Items.Stack.D");
    const uint16_t h_src = rpcf::local(elems, "Items.Source");
    const uint16_t h_qty = rpcf::local(elems, "Items.Quantity");
    const uint16_t h_dx = rpcf::local(elems, "Items.DestinationX");
    const uint16_t h_dy = rpcf::local(elems, "Items.DestinationY");
    if (!ha || !hb || !hc || !hd || !h_src || !h_qty || !h_dx || !h_dy) return std::nullopt;

    RpcParams params;
    if (!crate_detail::set_guid(rpc, params, "Description.CrateItem", r.crate_item) ||
        !set_rpc_param(rpc, params, "Description.CrateItemStorage", Value(r.crate_item_storage))) {
        return std::nullopt;
    }
    ArrayValue arr;
    arr.elements.reserve(r.items.size());
    for (const CratePackItem& it : r.items) {
        ElementState e;
        e.values[ha] = crate_detail::i32_val(static_cast<int32_t>(it.stack.a));
        e.values[hb] = crate_detail::i32_val(static_cast<int32_t>(it.stack.b));
        e.values[hc] = crate_detail::i32_val(static_cast<int32_t>(it.stack.c));
        e.values[hd] = crate_detail::i32_val(static_cast<int32_t>(it.stack.d));
        e.values[h_src] = Value(it.source);
        e.values[h_qty] = crate_detail::i32_val(it.quantity);
        e.values[h_dx] = crate_detail::i32_val(it.dest_x);
        e.values[h_dy] = crate_detail::i32_val(it.dest_y);
        arr.elements.push_back(std::move(e));
    }
    if (!set_rpc_param(rpc, params, "Description.Items", Value(std::move(arr)))) return std::nullopt;
    if (!set_rpc_param(rpc, params, "Description.CargoStorageDest", Value(r.cargo_storage_dest))) {
        return std::nullopt;
    }
    if (!set_rpc_param(rpc, params, "Description.CargoStorageDestSlot", crate_detail::i32_val(r.cargo_storage_dest_slot))) {
        return std::nullopt;
    }
    return params;
}

inline std::optional<PackCrateRequest> parse_pack_crate(const RpcCall& call) {
    if (!crate_detail::call_is(call, "ServerPackCrate")) return std::nullopt;
    PackCrateRequest r;
    if (!crate_detail::read_guid(call, "Description.CrateItem", r.crate_item)) return std::nullopt;
    if (!crate_detail::read_obj(rpcf::value_of(*call.rpc, call.params, "Description.CrateItemStorage"), r.crate_item_storage)) {
        return std::nullopt;
    }
    if (!crate_detail::read_obj(rpcf::value_of(*call.rpc, call.params, "Description.CargoStorageDest"), r.cargo_storage_dest)) {
        return std::nullopt;
    }
    const auto slot = rpcf::int_or(rpcf::value_of(*call.rpc, call.params, "Description.CargoStorageDestSlot"), 0);
    if (!slot) return std::nullopt;
    r.cargo_storage_dest_slot = static_cast<int32_t>(*slot);

    if (const Value* v = rpcf::value_of(*call.rpc, call.params, "Description.Items")) {
        const ArrayValue* arr = v->get_if<ArrayValue>();
        const schema::RepCommand* arr_cmd = rpc_command(*call.rpc, "Description.Items");
        if (!arr || !arr_cmd) return std::nullopt;
        const auto elems = rpcf::elements_of(*call.rpc, *arr_cmd);
        const uint16_t ha = rpcf::local(elems, "Items.Stack.A");
        const uint16_t hb = rpcf::local(elems, "Items.Stack.B");
        const uint16_t hc = rpcf::local(elems, "Items.Stack.C");
        const uint16_t hd = rpcf::local(elems, "Items.Stack.D");
        const uint16_t h_src = rpcf::local(elems, "Items.Source");
        const uint16_t h_qty = rpcf::local(elems, "Items.Quantity");
        const uint16_t h_dx = rpcf::local(elems, "Items.DestinationX");
        const uint16_t h_dy = rpcf::local(elems, "Items.DestinationY");
        if (!ha || !hb || !hc || !hd || !h_src || !h_qty || !h_dx || !h_dy) return std::nullopt;
        r.items.reserve(arr->elements.size());
        for (const ElementState& e : arr->elements) {
            CratePackItem it;
            if (!crate_detail::read_elem_guid(e, ha, hb, hc, hd, it.stack)) return std::nullopt;
            if (!crate_detail::read_obj(rpcf::element_value(e, h_src), it.source)) return std::nullopt;
            const auto qty = rpcf::int_or(rpcf::element_value(e, h_qty), 0);
            const auto dx = rpcf::int_or(rpcf::element_value(e, h_dx), 0);
            const auto dy = rpcf::int_or(rpcf::element_value(e, h_dy), 0);
            if (!qty || !dx || !dy) return std::nullopt;
            it.quantity = static_cast<int32_t>(*qty);
            it.dest_x = static_cast<int32_t>(*dx);
            it.dest_y = static_cast<int32_t>(*dy);
            r.items.push_back(std::move(it));
        }
    }
    return r;
}

// ---- ClientNotifyCratePackingResult (#184) ---------------------------------------------------------

inline std::optional<RpcParams> crate_packing_result_params(const schema::RpcSchema& rpc, CratePackResult result) {
    if (!rpc.name || std::string_view(rpc.name) != "ClientNotifyCratePackingResult") return std::nullopt;
    RpcParams params;
    if (!set_rpc_param(rpc, params, "InResult", Value::u64(static_cast<uint64_t>(result)))) return std::nullopt;
    return params;
}

inline std::optional<CratePackResult> parse_crate_packing_result(const RpcCall& call) {
    if (!crate_detail::call_is(call, "ClientNotifyCratePackingResult")) return std::nullopt;
    const auto v = rpcf::uint_or(rpcf::value_of(*call.rpc, call.params, "InResult"), 0);
    if (!v || *v > 3) return std::nullopt;
    return static_cast<CratePackResult>(*v);
}

// ---- ServerUnpackCrate (#1001) ---------------------------------------------------------------------

inline std::optional<RpcParams> unpack_crate_params(const schema::RpcSchema& rpc, const UnpackCrateRequest& r) {
    if (!rpc.name || std::string_view(rpc.name) != "ServerUnpackCrate") return std::nullopt;
    RpcParams params;
    if (!crate_detail::set_guid(rpc, params, "CrateItemId", r.crate_item_id)) return std::nullopt;
    if (!set_rpc_param(rpc, params, "bInCaravan", Value::boolean(r.in_caravan))) return std::nullopt;
    return params;
}

inline std::optional<UnpackCrateRequest> parse_unpack_crate(const RpcCall& call) {
    if (!crate_detail::call_is(call, "ServerUnpackCrate")) return std::nullopt;
    UnpackCrateRequest r;
    if (!crate_detail::read_guid(call, "CrateItemId", r.crate_item_id)) return std::nullopt;
    const auto in_caravan = rpcf::bool_or(rpcf::value_of(*call.rpc, call.params, "bInCaravan"), false);
    if (!in_caravan) return std::nullopt;
    r.in_caravan = *in_caravan;
    return r;
}

// ---- ClientNotifyCrateUnpackingResult (#185) -------------------------------------------------------

inline std::optional<RpcParams> crate_unpacking_result_params(const schema::RpcSchema& rpc, CrateUnpackResult result) {
    if (!rpc.name || std::string_view(rpc.name) != "ClientNotifyCrateUnpackingResult") return std::nullopt;
    RpcParams params;
    if (!set_rpc_param(rpc, params, "InResult", Value::u64(static_cast<uint64_t>(result)))) return std::nullopt;
    return params;
}

inline std::optional<CrateUnpackResult> parse_crate_unpacking_result(const RpcCall& call) {
    if (!crate_detail::call_is(call, "ClientNotifyCrateUnpackingResult")) return std::nullopt;
    const auto v = rpcf::uint_or(rpcf::value_of(*call.rpc, call.params, "InResult"), 0);
    if (!v || *v > 3) return std::nullopt;
    return static_cast<CrateUnpackResult>(*v);
}

}}}  // namespace aoc::protocol::repl
