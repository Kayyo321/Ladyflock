/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibRequests/Forward.h>

namespace WebView {

// RequestServer reads the HTTP version and TLS session of each response's connection only while some view collects
// Nerd Mode navigation statistics, so that it does no such work while Nerd Mode is off (NerdMode.md §4.2, §8).

// Re-reads which views want navigation statistics, and tells every RequestServer when that changes.
void update_connection_details_demand();

// Tells a RequestServer that was just launched what the views want.
void configure_connection_details(Requests::RequestControlClient&);

}
