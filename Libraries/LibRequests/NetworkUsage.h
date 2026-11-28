/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Types.h>
#include <LibIPC/Forward.h>

namespace Requests {

struct NetworkUsage {
    int client_id { 0 };
    u64 page_id { 0 };
    u64 download_bytes { 0 };
    u64 upload_bytes { 0 };
    // The attribution epoch that RequestServer was in when the request or WebSocket started. The browser opens a new
    // epoch when a top-level load starts, so bytes of requests that an earlier document started can be told apart from
    // those of its successor, even when one batch carries both.
    u64 attribution_epoch { 0 };
};

}

namespace IPC {

template<>
ErrorOr<void> encode(Encoder&, Requests::NetworkUsage const&);
template<>
ErrorOr<Requests::NetworkUsage> decode(Decoder&);

}
