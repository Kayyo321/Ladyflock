/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/kmalloc.h>

#include <QWidget>

class QTimer;
class QVariantAnimation;

namespace Ladybird {

// A small readout that floats over a page, such as the viewport size while a window resizes, or a picture-in-picture
// video's size and frame rate (NerdMode.md §5.7). The page is presented above whatever Qt paints in its window, so the
// pill is a window of its own, as the hovered link's label is where the view cannot stack it. It never takes the pointer
// or the focus, and it is not announced: what it says is in the window's own accessible text when that matters.
class NerdOverlayPill final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit NerdOverlayPill(QWidget& owner);

    // Shows the text with the pill's top left corner at the given point of the screen, at full strength.
    void show_text(QString const&, QPoint global_top_left);
    // Fades the pill out once the delay has passed without another show_text(), or hides it at once where the system
    // asks for less motion.
    void fade_out_after(int delay_ms);
    void hide_now();

    QString const& text() const { return m_text; }
    virtual QSize sizeHint() const override;

private:
    virtual void paintEvent(QPaintEvent*) override;

    QString m_text;
    QTimer* m_fade_timer { nullptr };
    QVariantAnimation* m_fade { nullptr };
};

}
