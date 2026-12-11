// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  src/tools/test_tether_udp_bind.cpp
//
//  Separate translation unit for UdpTetherServer bind checks.
// ============================================================================

#include "services/tether/udp_tether_server.h"

#include <cstdio>
#include <string>

void test_udp_tether_server_bind(int& pass, int& fail) {
    auto check = [&](bool cond, const char* msg) {
        if (cond) {
            std::printf("  [ok ] %s\n", msg);
            ++pass;
        } else {
            std::printf("  [FAIL] %s\n", msg);
            ++fail;
        }
    };

    std::printf("UdpTetherServer: default bind is 127.0.0.1, override works, invalid addresses refused\n");
    {
        UdpTetherServer srv;
        check(!srv.is_running() && srv.port() == 0 && srv.bound_ip().empty(), "unstarted UdpTetherServer reports stopped state");
        const bool started = srv.start(0);
        check(started && srv.is_running() && srv.port() != 0 && srv.bound_ip() == "127.0.0.1",
              "UdpTetherServer default start(0) binds 127.0.0.1");
        srv.stop();
        check(!srv.is_running() && srv.port() == 0 && srv.bound_ip().empty(), "UdpTetherServer stops cleanly after loopback bind");
    }
    {
        UdpTetherServer srv;
        const bool started = srv.start(0, "");
        check(started && srv.bound_ip() == "127.0.0.1", "UdpTetherServer empty bind address falls back to 127.0.0.1");
        srv.stop();
    }
    {
        UdpTetherServer srv;
        const bool started = srv.start(0, "0.0.0.0");
        check(started && srv.bound_ip() == "0.0.0.0", "UdpTetherServer honors explicit 0.0.0.0 override");
        srv.stop();
        check(!srv.is_running(), "UdpTetherServer stops cleanly after 0.0.0.0 bind");
    }
    {
        UdpTetherServer srv;
        check(!srv.start(0, "bad-host") && !srv.is_running() && srv.port() == 0 && srv.bound_ip().empty(),
              "UdpTetherServer fails closed on invalid bind address");
    }
}
