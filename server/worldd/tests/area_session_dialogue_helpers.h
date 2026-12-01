// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  tests/area_session_dialogue_helpers.h: shared dialogue test helpers for
//  quest, certification, destiny and storage area-session TUs
// ============================================================================
#pragma once

#include "area_session_fixture.h"
#include "world/city_nodes.h"

namespace dl = aoc::worldd::dialogue;

namespace dlg_shared {

struct DlgBits {
    std::vector<bool> b;
    DlgBits();
    ~DlgBits();
    DlgBits(const DlgBits&);
    DlgBits(DlgBits&&) noexcept;
    DlgBits& operator=(const DlgBits&);
    DlgBits& operator=(DlgBits&&) noexcept;
    size_t size() const { return b.size(); }
    bool operator==(const DlgBits& o) const;
    DlgBits slice(size_t at, size_t n) const;
    void erase(size_t at, size_t n);
    std::vector<uint8_t> bytes() const;
    static DlgBits of_hex(const std::string& hex, size_t n);
    static DlgBits of_writer(const BunchWriter& w);
};

struct PcBlock {
    DlgBits               bits;
    repl::RepState        state;
    std::vector<uint16_t> handles;
    PcBlock();
    ~PcBlock();
    PcBlock(const PcBlock&);
    PcBlock(PcBlock&&) noexcept;
    PcBlock& operator=(const PcBlock&);
    PcBlock& operator=(PcBlock&&) noexcept;
};

struct ClientDialogue {
    int64_t                    previous_node = 0, previous_choice_node = 0, current_node = 0, shown_node = 0;
    int64_t                    previous_choice_index = 0;
    bool                       greeting = false;
    emit::FIntrepidNetworkGUID source;
    struct Line { int64_t node = 0, type_id = 0, index = 0, kind = 0; };
    std::vector<Line>          lines;
    ClientDialogue();
    ~ClientDialogue();
    void apply(const repl::RepState& s);
};

}  // namespace dlg_shared

using dlg_shared::DlgBits;
using dlg_shared::PcBlock;
using dlg_shared::ClientDialogue;

std::string dialogue_db_path();
std::optional<dl::Book> dialogue_book(std::string& why);
repl::DialogueResponse choice_of(int64_t node, int32_t index);
std::vector<PcBlock> pc_blocks_since(const Harness& h, size_t from);
