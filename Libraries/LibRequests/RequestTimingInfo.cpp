/*
 * Copyright (c) 2025, Tim Flynn <trflynn89@ladybird.org>
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibRequests/RequestTimingInfo.h>

namespace Requests {

// NB: The offsets come from libcurl, which reports a phase it skipped as 0 rather than as the offset before it (see
//     RequestServer::Request::acquire_timing_info()). So an offset of 0 is "not measured", and a phase is the span
//     between two measured offsets that are in order.
RequestTimingPhases derive_request_timing_phases(RequestTimingInfo const& timing)
{
    auto span = [](i64 start, i64 end) -> Optional<i64> {
        if (end <= 0 || start < 0 || end < start)
            return {};
        return end - start;
    };

    RequestTimingPhases phases;

    // A response nothing measured, as one read from the disk cache, has no phases.
    if (timing.request_start_microseconds <= 0 && timing.response_start_microseconds <= 0 && timing.response_end_microseconds <= 0)
        return phases;

    // A reused connection looked nothing up and made no connection, so it reports neither offset.
    if (timing.domain_lookup_end_microseconds > 0)
        phases.dns_microseconds = span(timing.domain_lookup_start_microseconds, timing.domain_lookup_end_microseconds);

    // The connection's end includes the TLS handshake, so the TCP handshake of a TLS connection ends where it starts.
    bool used_tls = timing.secure_connect_start_microseconds > 0;
    auto tcp_end = used_tls ? timing.secure_connect_start_microseconds : timing.connect_end_microseconds;
    auto tcp_start = timing.connect_start_microseconds > 0 ? timing.connect_start_microseconds : timing.domain_lookup_start_microseconds;
    if (tcp_end > 0)
        phases.tcp_microseconds = span(tcp_start, tcp_end);

    if (used_tls)
        phases.tls_microseconds = span(timing.secure_connect_start_microseconds, timing.connect_end_microseconds);

    if (timing.request_start_microseconds > 0)
        phases.waiting_microseconds = span(timing.request_start_microseconds, timing.response_start_microseconds);

    if (timing.response_start_microseconds > 0)
        phases.receiving_microseconds = span(timing.response_start_microseconds, timing.response_end_microseconds);

    return phases;
}

}

namespace IPC {

template<>
ErrorOr<void> encode(Encoder& encoder, Requests::RequestTimingInfo const& timing_info)
{
    TRY(encoder.encode(timing_info.domain_lookup_start_microseconds));
    TRY(encoder.encode(timing_info.domain_lookup_end_microseconds));
    TRY(encoder.encode(timing_info.connect_start_microseconds));
    TRY(encoder.encode(timing_info.connect_end_microseconds));
    TRY(encoder.encode(timing_info.secure_connect_start_microseconds));
    TRY(encoder.encode(timing_info.request_start_microseconds));
    TRY(encoder.encode(timing_info.response_start_microseconds));
    TRY(encoder.encode(timing_info.response_end_microseconds));
    TRY(encoder.encode(timing_info.encoded_body_size));
    TRY(encoder.encode(timing_info.http_version_alpn_identifier));
    return {};
}

template<>
ErrorOr<Requests::RequestTimingInfo> decode(Decoder& decoder)
{
    auto domain_lookup_start_microseconds = TRY(decoder.decode<i64>());
    auto domain_lookup_end_microseconds = TRY(decoder.decode<i64>());
    auto connect_start_microseconds = TRY(decoder.decode<i64>());
    auto connect_end_microseconds = TRY(decoder.decode<i64>());
    auto secure_connect_start_microseconds = TRY(decoder.decode<i64>());
    auto request_start_microseconds = TRY(decoder.decode<i64>());
    auto response_start_microseconds = TRY(decoder.decode<i64>());
    auto response_end_microseconds = TRY(decoder.decode<i64>());
    auto encoded_body_size = TRY(decoder.decode<i64>());
    auto http_version_alpn_identifier = TRY(decoder.decode<Requests::ALPNHttpVersion>());
    if (!first_is_one_of(http_version_alpn_identifier,
            Requests::ALPNHttpVersion::None,
            Requests::ALPNHttpVersion::Http1_0,
            Requests::ALPNHttpVersion::Http1_1,
            Requests::ALPNHttpVersion::Http2_TLS,
            Requests::ALPNHttpVersion::Http2_TCP,
            Requests::ALPNHttpVersion::Http3))
        return Error::from_string_literal("Invalid ALPN HTTP version");

    return Requests::RequestTimingInfo {
        .domain_lookup_start_microseconds = domain_lookup_start_microseconds,
        .domain_lookup_end_microseconds = domain_lookup_end_microseconds,
        .connect_start_microseconds = connect_start_microseconds,
        .connect_end_microseconds = connect_end_microseconds,
        .secure_connect_start_microseconds = secure_connect_start_microseconds,
        .request_start_microseconds = request_start_microseconds,
        .response_start_microseconds = response_start_microseconds,
        .response_end_microseconds = response_end_microseconds,
        .encoded_body_size = encoded_body_size,
        .http_version_alpn_identifier = http_version_alpn_identifier,
    };
}

}
