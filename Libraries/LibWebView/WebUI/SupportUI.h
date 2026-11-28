/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibWebView/WebUI.h>

namespace WebView {

// about:support, which shows what the system probe found and what each platform feature was decided to be.
class SupportUI final : public WebUI {
    WEB_UI(SupportUI);

public:
    virtual ~SupportUI() override;

    // Tells every open page to show the decisions anew.
    static void platform_features_changed();

private:
    virtual void register_interfaces() override;

    // Nerd Mode reaches the page the same way a change of the decisions does: the report is sent again, with whether
    // Nerd Mode is on in it.
    virtual void nerd_mode_changed() override;

    void load_platform_features();
};

}
