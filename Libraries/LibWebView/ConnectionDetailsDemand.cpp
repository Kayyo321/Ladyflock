/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibRequests/RequestControlClient.h>
#include <LibWebView/Application.h>
#include <LibWebView/ConnectionDetailsDemand.h>
#include <LibWebView/RequestServerManager.h>
#include <LibWebView/ViewImplementation.h>

namespace WebView {

static bool s_connection_details_wanted { false };

static bool any_view_wants_navigation_stats()
{
    bool wanted = false;
    ViewImplementation::for_each_view([&](ViewImplementation& view) {
        if (!view.wants_nerd_stats(NerdStatsDemand::Navigation))
            return IterationDecision::Continue;
        wanted = true;
        return IterationDecision::Break;
    });
    return wanted;
}

void update_connection_details_demand()
{
    auto wanted = any_view_wants_navigation_stats();
    if (wanted == s_connection_details_wanted)
        return;
    s_connection_details_wanted = wanted;
    Application::request_server_manager().for_each_instance([&](RequestServerInstance& instance) {
        instance.control_client().async_set_connection_details_enabled(wanted);
        return IterationDecision::Continue;
    });
}

void configure_connection_details(Requests::RequestControlClient& requests)
{
    // NB: A RequestServer starts with connection details off, so one only needs telling while they are wanted.
    if (s_connection_details_wanted)
        requests.async_set_connection_details_enabled(true);
}

}
