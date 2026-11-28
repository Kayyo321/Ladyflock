/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibRequests/RequestTimingInfo.h>
#include <LibTest/TestCase.h>

// The offsets RequestServer reports for a new TLS connection: DNS until 1000, TCP until 3000, the TLS handshake until
// 7000, the request sent at 7100, its first byte at 9100 and its last at 12100. The connection's end includes the
// handshake, so TCP ends where TLS starts.
TEST_CASE(tls_connection_splits_tcp_at_the_handshake)
{
    Requests::RequestTimingInfo timing {
        .domain_lookup_start_microseconds = 100,
        .domain_lookup_end_microseconds = 1000,
        .connect_start_microseconds = 1000,
        .connect_end_microseconds = 7000,
        .secure_connect_start_microseconds = 3000,
        .request_start_microseconds = 7100,
        .response_start_microseconds = 9100,
        .response_end_microseconds = 12100,
        .encoded_body_size = 512,
        .http_version_alpn_identifier = Requests::ALPNHttpVersion::Http2_TLS,
    };

    auto phases = Requests::derive_request_timing_phases(timing);
    EXPECT_EQ(phases.dns_microseconds, 900);
    EXPECT_EQ(phases.tcp_microseconds, 2000);
    EXPECT_EQ(phases.tls_microseconds, 4000);
    EXPECT_EQ(phases.waiting_microseconds, 2000);
    EXPECT_EQ(phases.receiving_microseconds, 3000);
}

TEST_CASE(plain_connection_has_no_tls_phase)
{
    Requests::RequestTimingInfo timing {
        .domain_lookup_start_microseconds = 0,
        .domain_lookup_end_microseconds = 500,
        .connect_start_microseconds = 500,
        .connect_end_microseconds = 1500,
        .secure_connect_start_microseconds = 0,
        .request_start_microseconds = 1600,
        .response_start_microseconds = 2600,
        .response_end_microseconds = 2700,
        .encoded_body_size = 5,
        .http_version_alpn_identifier = Requests::ALPNHttpVersion::Http1_1,
    };

    auto phases = Requests::derive_request_timing_phases(timing);
    EXPECT_EQ(phases.dns_microseconds, 500);
    EXPECT_EQ(phases.tcp_microseconds, 1000);
    EXPECT(!phases.tls_microseconds.has_value());
    EXPECT_EQ(phases.waiting_microseconds, 1000);
    EXPECT_EQ(phases.receiving_microseconds, 100);
}

// A reused connection looked nothing up and connected nowhere, which libcurl reports as offsets of 0. Those phases are
// absent, not 0 ms, and the queue time in the lookup start is not taken for a lookup.
TEST_CASE(reused_connection_omits_connection_phases)
{
    Requests::RequestTimingInfo timing {
        .domain_lookup_start_microseconds = 40,
        .domain_lookup_end_microseconds = 0,
        .connect_start_microseconds = 0,
        .connect_end_microseconds = 0,
        .secure_connect_start_microseconds = 0,
        .request_start_microseconds = 60,
        .response_start_microseconds = 4060,
        .response_end_microseconds = 4560,
        .encoded_body_size = 2048,
        .http_version_alpn_identifier = Requests::ALPNHttpVersion::Http2_TLS,
    };

    auto phases = Requests::derive_request_timing_phases(timing);
    EXPECT(!phases.dns_microseconds.has_value());
    EXPECT(!phases.tcp_microseconds.has_value());
    EXPECT(!phases.tls_microseconds.has_value());
    EXPECT_EQ(phases.waiting_microseconds, 4000);
    EXPECT_EQ(phases.receiving_microseconds, 500);
}

// RequestServer measures nothing for a response it read from its disk cache.
TEST_CASE(cached_response_has_no_phases)
{
    auto phases = Requests::derive_request_timing_phases({});
    EXPECT(phases == Requests::RequestTimingPhases {});
}

// Offsets out of order give no phase rather than a negative one.
TEST_CASE(out_of_order_offsets_give_no_phase)
{
    Requests::RequestTimingInfo timing {
        .domain_lookup_start_microseconds = 900,
        .domain_lookup_end_microseconds = 100,
        .connect_start_microseconds = 100,
        .connect_end_microseconds = 50,
        .secure_connect_start_microseconds = 0,
        .request_start_microseconds = 3000,
        .response_start_microseconds = 2000,
        .response_end_microseconds = 1000,
        .encoded_body_size = 0,
        .http_version_alpn_identifier = Requests::ALPNHttpVersion::Http1_1,
    };

    auto phases = Requests::derive_request_timing_phases(timing);
    EXPECT(!phases.dns_microseconds.has_value());
    EXPECT(!phases.tcp_microseconds.has_value());
    EXPECT(!phases.waiting_microseconds.has_value());
    EXPECT(!phases.receiving_microseconds.has_value());
}
