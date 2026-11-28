/*
 * Copyright (c) 2025, Luke Wilde <luke@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <LibIPC/Forward.h>
#include <LibRequests/ALPNHttpVersion.h>

namespace Requests {

struct RequestTimingInfo {
    i64 domain_lookup_start_microseconds { 0 };
    i64 domain_lookup_end_microseconds { 0 };
    i64 connect_start_microseconds { 0 };
    i64 connect_end_microseconds { 0 };
    i64 secure_connect_start_microseconds { 0 };
    i64 request_start_microseconds { 0 };
    i64 response_start_microseconds { 0 };
    i64 response_end_microseconds { 0 };
    i64 encoded_body_size { 0 };
    ALPNHttpVersion http_version_alpn_identifier { ALPNHttpVersion::None };
};

// The phases of one request, each the time between two adjacent offsets of its RequestTimingInfo. A phase is absent
// when the request did not go through it, or when its offsets were not measured: a reused connection has no DNS, TCP
// or TLS phase, and a response from the disk cache has no measured phase at all. An absent phase is never 0.
struct RequestTimingPhases {
    Optional<i64> dns_microseconds;
    // The TCP handshake alone. For a TLS connection it ends where the TLS handshake starts, as the connection's end
    // includes the handshake.
    Optional<i64> tcp_microseconds;
    Optional<i64> tls_microseconds;
    // From sending the request until the first byte of the response.
    Optional<i64> waiting_microseconds;
    // From the first byte of the response until its last.
    Optional<i64> receiving_microseconds;

    bool operator==(RequestTimingPhases const&) const = default;
};

RequestTimingPhases derive_request_timing_phases(RequestTimingInfo const&);

}

namespace IPC {

template<>
ErrorOr<void> encode(Encoder&, Requests::RequestTimingInfo const&);

template<>
ErrorOr<Requests::RequestTimingInfo> decode(Decoder&);

}
