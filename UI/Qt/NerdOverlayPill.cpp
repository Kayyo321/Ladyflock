/*
 * Copyright (c) 2026-present, the Ladybird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Motion.h>
#include <UI/Qt/NerdOverlayPill.h>
#include <UI/Qt/SystemAppearance.h>
#include <UI/Qt/Theme.h>

#include <QPainter>
#include <QTimer>
#include <QVariantAnimation>

namespace Ladybird {

static constexpr int PILL_HORIZONTAL_PADDING = 8;
static constexpr int PILL_HEIGHT = 22;
static constexpr int PILL_RADIUS = 6;
static constexpr qreal PILL_SURFACE_OPACITY = 0.92;

NerdOverlayPill::NerdOverlayPill(QWidget& owner)
    : QWidget(&owner, Qt::ToolTip | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint | Qt::WindowTransparentForInput)
{
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setFocusPolicy(Qt::NoFocus);
    // NB: The figures change while the window resizes, which a screen reader should not read out each time.
    setAccessibleName({});

    auto pill_font = ChromeStyle::chrome_title_font(font());
    pill_font.setPixelSize(11);
    pill_font.setWeight(QFont::Medium);
    pill_font.setFeature("tnum", 1);
    setFont(pill_font);

    m_fade_timer = new QTimer(this);
    m_fade_timer->setSingleShot(true);
    connect(m_fade_timer, &QTimer::timeout, this, [this] {
        if (SystemAppearance::prefers_reduced_motion()) {
            hide();
            return;
        }
        m_fade->start();
    });

    m_fade = new QVariantAnimation(this);
    m_fade->setDuration(Motion::BASE);
    m_fade->setEasingCurve(Motion::exit_easing());
    m_fade->setStartValue(1.0);
    m_fade->setEndValue(0.0);
    connect(m_fade, &QVariantAnimation::valueChanged, this, [this](QVariant const& value) {
        setWindowOpacity(value.toReal());
    });
    connect(m_fade, &QVariantAnimation::finished, this, [this] { hide(); });
}

QSize NerdOverlayPill::sizeHint() const
{
    return { fontMetrics().horizontalAdvance(m_text) + (2 * PILL_HORIZONTAL_PADDING), PILL_HEIGHT };
}

void NerdOverlayPill::show_text(QString const& text, QPoint global_top_left)
{
    m_fade_timer->stop();
    m_fade->stop();
    setWindowOpacity(1);
    if (m_text != text) {
        m_text = text;
        update();
    }
    auto size = sizeHint();
    if (this->size() != size)
        resize(size);
    if (pos() != global_top_left)
        move(global_top_left);
    if (!isVisible())
        show();
    raise();
}

void NerdOverlayPill::fade_out_after(int delay_ms)
{
    m_fade->stop();
    m_fade_timer->start(delay_ms);
}

void NerdOverlayPill::hide_now()
{
    m_fade_timer->stop();
    m_fade->stop();
    hide();
}

void NerdOverlayPill::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    auto const& panel = Theme::panel();
    auto surface = panel.surface;
    surface.setAlphaF(PILL_SURFACE_OPACITY);
    painter.setPen(QPen(panel.edge, 1));
    painter.setBrush(surface);
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), PILL_RADIUS, PILL_RADIUS);
    // NB: The surface is nearly opaque, so text that is legible on the panel stays legible over any page.
    painter.setPen(Theme::with_minimum_contrast(panel.text, panel.surface, 4.5f));
    painter.setFont(font());
    painter.drawText(rect().adjusted(PILL_HORIZONTAL_PADDING, 0, -PILL_HORIZONTAL_PADDING, 0), Qt::AlignVCenter | Qt::AlignLeft, m_text);
}

}
