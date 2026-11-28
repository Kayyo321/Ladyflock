/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/String.h>
#include <LibIPC/Forward.h>
#include <LibRequests/ALPNHttpVersion.h>

namespace Requests {

// What RequestServer read from the connection a response arrived over, while it handled that response's headers. It
// is sent only while the browser asks for connection details, and never for a response that no connection carried,
// such as one read from the disk cache, a resource substitution or an imported response.
struct ResponseConnectionInfo {
    // The HTTP version the connection negotiated, which is None when the backend did not report one.
    ALPNHttpVersion http_version { ALPNHttpVersion::None };

    // The TLS version and cipher suite of the connection, as the TLS library names them, e.g. "TLSv1.3" and
    // "TLS_AES_256_GCM_SHA384". Absent for a connection without TLS, and for a TLS backend RequestServer cannot read.
    Optional<String> tls_version;
    Optional<String> tls_cipher_suite;

    // A TLS library's name for a version or cipher suite is far shorter than this. A longer one is not passed on.
    static constexpr size_t maximum_tls_name_bytes = 128;

    bool operator==(ResponseConnectionInfo const&) const = default;
};

}

namespace IPC {

template<>
ErrorOr<void> encode(Encoder&, Requests::ResponseConnectionInfo const&);

template<>
ErrorOr<Requests::ResponseConnectionInfo> decode(Decoder&);

}
