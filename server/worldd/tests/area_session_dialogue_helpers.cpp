// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_dialogue_helpers.cpp: compiled dialogue helpers for
//  split test_worldd_area_session TUs
// ============================================================================
#include "area_session_dialogue_helpers.h"

namespace dlg_shared {

DlgBits::DlgBits() = default;
DlgBits::~DlgBits() = default;
DlgBits::DlgBits(const DlgBits&) = default;
DlgBits::DlgBits(DlgBits&&) noexcept = default;
DlgBits& DlgBits::operator=(const DlgBits&) = default;
DlgBits& DlgBits::operator=(DlgBits&&) noexcept = default;

bool DlgBits::operator==(const DlgBits& o) const { return b == o.b; }

DlgBits DlgBits::slice(size_t at, size_t n) const {
    DlgBits r;
    r.b.assign(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
    return r;
}

void DlgBits::erase(size_t at, size_t n) {
    b.erase(b.begin() + static_cast<std::ptrdiff_t>(at), b.begin() + static_cast<std::ptrdiff_t>(at + n));
}

std::vector<uint8_t> DlgBits::bytes() const {
    std::vector<uint8_t> out((b.size() + 7) / 8 + 1, 0);
    for (size_t i = 0; i < b.size(); ++i) out[i >> 3] |= static_cast<uint8_t>(b[i] ? 1 : 0) << (i & 7);
    return out;
}

DlgBits DlgBits::of_hex(const std::string& hex, size_t n) {
    DlgBits r;
    for (size_t i = 0; i < n; ++i) {
        const size_t at = (i >> 3) * 2;
        if (at + 1 >= hex.size() + 1) break;
        const auto nib = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        const int byte = nib(hex[at]) << 4 | nib(hex[at + 1]);
        r.b.push_back(((byte >> (i & 7)) & 1) != 0);
    }
    return r;
}

DlgBits DlgBits::of_writer(const BunchWriter& w) {
    DlgBits r;
    const auto& bytes = w.bytes();
    for (size_t i = 0; i < w.bit_pos(); ++i) r.b.push_back(((bytes[i >> 3] >> (i & 7)) & 1) != 0);
    return r;
}

PcBlock::PcBlock() = default;
PcBlock::~PcBlock() = default;
PcBlock::PcBlock(const PcBlock&) = default;
PcBlock::PcBlock(PcBlock&&) noexcept = default;
PcBlock& PcBlock::operator=(const PcBlock&) = default;
PcBlock& PcBlock::operator=(PcBlock&&) noexcept = default;

ClientDialogue::ClientDialogue() = default;
ClientDialogue::~ClientDialogue() = default;

void ClientDialogue::apply(const repl::RepState& s) {
    const auto num = [&](uint16_t h, int64_t& into) { if (const repl::Value* v = s.get(h)) if (const int64_t* i = v->get_if<int64_t>()) into = *i; };
    num(143, previous_node); num(146, previous_choice_node); num(149, previous_choice_index); num(151, current_node); num(166, shown_node);
    if (const repl::Value* v = s.get(156)) if (const auto* g = v->get_if<emit::FIntrepidNetworkGUID>()) source = *g;
    if (const repl::Value* v = s.get(170)) if (const bool* b = v->get_if<bool>()) greeting = *b;
    if (const repl::Value* v = s.get(154)) {
        if (const auto* a = v->get_if<repl::ArrayValue>()) {
            lines.resize(a->elements.size());
            for (size_t i = 0; i < a->elements.size(); ++i) {
                const auto& e = a->elements[i].values;
                const auto at = [&](uint16_t k) -> int64_t {
                    const auto it = e.find(k);
                    if (it == e.end()) return INT64_MIN;
                    if (const int64_t* x = it->second.get_if<int64_t>()) return *x;
                    if (const uint64_t* u = it->second.get_if<uint64_t>()) return static_cast<int64_t>(*u);
                    return INT64_MIN;
                };
                if (at(1) != INT64_MIN) lines[i].node = at(1);
                if (at(2) != INT64_MIN) lines[i].type_id = at(2);
                if (at(4) != INT64_MIN) lines[i].index = at(4);
                if (at(5) != INT64_MIN) lines[i].kind = at(5);
            }
        }
    }
}

}  // namespace dlg_shared

std::string dialogue_db_path() {
    const char* env = std::getenv("AOC_CONTENT_DB");
    if (env && *env) return env;
    for (const char* p : {"dist/content/content.db", "../content/content.db", "../../dist/content/content.db"}) {
        if (fs::exists(p)) return p;
    }
    return {};
}

std::optional<dl::Book> dialogue_book(std::string& why) {
    const std::string path = dialogue_db_path();
    if (path.empty()) { why = "no content.db (dist/content/content.db or AOC_CONTENT_DB)"; return std::nullopt; }
    auto db = content::ContentDb::open(path, why);
    if (!db) return std::nullopt;
    auto data = db->dialogue_data(why);
    if (!data) return std::nullopt;
    return dl::Book(std::move(*data));
}

repl::DialogueResponse choice_of(int64_t node, int32_t index) {
    repl::DialogueResponse r;
    r.response_type = static_cast<uint8_t>(repl::DialogueResponseType::Choice);
    r.node = node;
    r.node_type_id = repl::kDialogueNodeTypeId;
    r.choice_index = index;
    return r;
}

std::vector<PcBlock> pc_blocks_since(const Harness& h, size_t from) {
    std::vector<PcBlock> out;
    for (size_t i = from; i < h.got.size(); ++i) {
        if (h.got[i].channel != h.pc_ch || h.got[i].open || h.got[i].close) continue;
        const uint8_t* data = h.got[i].content.data();
        const auto blocks = repl::read_content_blocks(data, h.got[i].content.bit_pos(), 0);
        if (!blocks) continue;
        for (const auto& b : *blocks) {
            if (!b.header.is_actor || !b.header.has_rep_layout) continue;
            size_t pos = b.payload_pos;
            const auto st = repl::read_rep_block(class_named("AoCPlayerControllerBP_C"), data, b.payload_pos + b.payload_bits, pos);
            if (!st) continue;
            PcBlock p;
            for (size_t k = 0; k < b.payload_bits; ++k) {
                const size_t at = b.payload_pos + k;
                p.bits.b.push_back(((data[at >> 3] >> (at & 7)) & 1) != 0);
            }
            p.state = *st;
            for (const auto& [handle, v] : st->values()) {
                if (handle >= 141 && handle <= 170) p.handles.push_back(handle);
            }
            if (!p.handles.empty()) out.push_back(std::move(p));
        }
    }
    return out;
}
