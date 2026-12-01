// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  combat_rally_helpers.h: LogCapture and lines_with from combat_rally_group_tests.inc
// ============================================================================
#pragma once

#include "combat_fixture.h"

namespace combat_tests {
namespace rally_group {

struct LogCapture {
    std::ostringstream              stream;
    std::shared_ptr<spdlog::logger> previous;
    LogCapture() {
        previous = spdlog::default_logger();
        auto logger = std::make_shared<spdlog::logger>("rally_group_test", std::make_shared<spdlog::sinks::ostream_sink_mt>(stream));
        logger->set_level(spdlog::level::info);
        spdlog::set_default_logger(logger);
    }
    ~LogCapture() {
        spdlog::default_logger()->flush();
        spdlog::set_default_logger(previous);
    }
    std::string text() {
        spdlog::default_logger()->flush();
        return stream.str();
    }
};

size_t lines_with(const std::string& text, const std::vector<std::string>& parts);

}  // namespace rally_group
}  // namespace combat_tests
