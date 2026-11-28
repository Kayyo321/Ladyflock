/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibIPC/Decoder.h>
#include <LibIPC/Encoder.h>
#include <LibRequests/ResponseConnectionInfo.h>

namespace IPC {

template<>
ErrorOr<void> encode(Encoder& encoder, Requests::ResponseConnectionInfo const& info)
{
    TRY(encoder.encode(info.http_version));
    TRY(encoder.encode(info.tls_version));
    TRY(encoder.encode(info.tls_cipher_suite));
    return {};
}

template<>
ErrorOr<Requests::ResponseConnectionInfo> decode(Decoder& decoder)
{
    auto http_version = TRY(decoder.decode<Requests::ALPNHttpVersion>());
    if (!first_is_one_of(http_version,
            Requests::ALPNHttpVersion::None,
            Requests::ALPNHttpVersion::Http1_0,
            Requests::ALPNHttpVersion::Http1_1,
            Requests::ALPNHttpVersion::Http2_TLS,
            Requests::ALPNHttpVersion::Http2_TCP,
            Requests::ALPNHttpVersion::Http3))
        return Error::from_string_literal("Invalid ALPN HTTP version");

    auto tls_version = TRY(decoder.decode<Optional<String>>());
    auto tls_cipher_suite = TRY(decoder.decode<Optional<String>>());
    auto is_too_long = [](Optional<String> const& name) {
        return name.has_value() && (name->is_empty() || name->bytes().size() > Requests::ResponseConnectionInfo::maximum_tls_name_bytes);
    };
    if (is_too_long(tls_version) || is_too_long(tls_cipher_suite))
        return Error::from_string_literal("Invalid TLS connection name");

    return Requests::ResponseConnectionInfo {
        .http_version = http_version,
        .tls_version = move(tls_version),
        .tls_cipher_suite = move(tls_cipher_suite),
    };
}

}
