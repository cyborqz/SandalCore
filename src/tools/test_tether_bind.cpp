// SPDX-License-Identifier: AGPL-3.0-only
// Copyright (C) 2026 Cyb and contributors. Developed by Cyb; thanks to Hatemost and CoA (Creation of Ashes).
// GNU AGPL v3 with additional terms under section 7: see LICENSE and NOTICE.
// ============================================================================
//  src/tools/test_tether_bind.cpp
//
//  Verifies that TetherServiceImpl and UdpTetherServer bind 127.0.0.1 by
//  default (never 0.0.0.0 unless explicitly requested), accept loopback UDP
//  traffic, honor an explicit bind override, and fail closed on invalid IPv4
//  bind strings.
// ============================================================================

#include "services/tether/tether_service.h"

#include <spdlog/spdlog.h>

#include <cstdio>
#include <string>

void test_udp_tether_server_bind(int& pass, int& fail);

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg)                                        \
    do {                                                        \
        if (cond) {                                             \
            std::printf("  [ok ] %s\n", msg);                   \
            ++g_pass;                                           \
        } else {                                                \
            std::printf("  [FAIL] %s\n", msg);                  \
            ++g_fail;                                           \
        }                                                       \
    } while (0)

static void test_tether_service_defaults_to_loopback() {
    std::printf("TetherServiceImpl: default bind is 127.0.0.1\n");
    TetherServiceImpl svc;
    CHECK(!svc.is_running() && svc.port() == 0 && svc.bound_ip().empty(), "unstarted TetherServiceImpl reports stopped state");
    const bool started = svc.start(0);
    CHECK(started && svc.is_running() && svc.port() != 0, "default start(0) binds an ephemeral UDP port");
    CHECK(svc.bound_ip() == "127.0.0.1", "default bound address is 127.0.0.1 (not 0.0.0.0)");

    if (started) {
        // Send a UDP datagram over loopback to verify the bound socket receives cleanly.
        SOCKET probe = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in dst{};
        dst.sin_family      = AF_INET;
        dst.sin_port        = htons(svc.port());
        dst.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        const char ping[4]  = {'p', 'i', 'n', 'g'};
        const int sent      = (probe != INVALID_SOCKET)
                                  ? ::sendto(probe, ping, sizeof(ping), 0, reinterpret_cast<const sockaddr*>(&dst), sizeof(dst))
                                  : SOCKET_ERROR;
        if (probe != INVALID_SOCKET) ::closesocket(probe);
        CHECK(sent == static_cast<int>(sizeof(ping)), "loopback UDP datagram sends cleanly to bound tether port");
    }

    svc.stop();
    CHECK(!svc.is_running() && svc.port() == 0 && svc.bound_ip().empty(), "TetherServiceImpl stops cleanly after loopback bind");
}

static void test_tether_service_empty_and_override_and_refusals() {
    std::printf("TetherServiceImpl: empty defaults to loopback, explicit 0.0.0.0 override, invalid addresses refused\n");
    {
        TetherServiceImpl svc;
        const bool started = svc.start(0, "");
        CHECK(started && svc.bound_ip() == "127.0.0.1", "empty bind address falls back to 127.0.0.1");
        svc.stop();
    }
    {
        TetherServiceImpl svc;
        const bool started = svc.start(0, "0.0.0.0");
        CHECK(started && svc.bound_ip() == "0.0.0.0", "explicit 0.0.0.0 override binds INADDR_ANY");
        svc.stop();
        CHECK(!svc.is_running(), "TetherServiceImpl stops cleanly after 0.0.0.0 bind");
    }
    for (const char* bad : {"not-an-ip", "999.0.0.1", "127.0.0.1:19021", "::1", "localhost"}) {
        TetherServiceImpl svc;
        const bool started = svc.start(0, bad);
        const std::string msg = std::string("TetherServiceImpl refuses invalid bind address '") + bad + "'";
        CHECK(!started && !svc.is_running() && svc.port() == 0 && svc.bound_ip().empty(), msg.c_str());
    }
}

int main() {
    spdlog::set_level(spdlog::level::off);
    test_tether_service_defaults_to_loopback();
    test_tether_service_empty_and_override_and_refusals();
    test_udp_tether_server_bind(g_pass, g_fail);
    std::printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
