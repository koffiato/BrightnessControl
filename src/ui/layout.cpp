#include "ui/layout.hpp"

#include "core/brightness_math.hpp"

#include <algorithm>
#include <cmath>

namespace brightness::ui {

FlyoutLayout ComputeFlyoutLayout(
    std::size_t monitorCount,
    std::size_t controllableCount,
    bool isLoading) {
    (void)isLoading;

    FlyoutLayout layout;
    layout.width = FlyoutLayout::kFlyoutWidth;
    layout.showLinkButton = (controllableCount >= 2);

    const float pad = FlyoutLayout::kOuterPad;
    const float btnSize = FlyoutLayout::kButtonSize;
    const float headerTop = 12.0f;
    const float headerBottom = headerTop + FlyoutLayout::kHeaderHeight;
    const float btnTop = headerTop + (FlyoutLayout::kHeaderHeight - btnSize) * 0.5f;

    layout.refreshButtonRect = RectF{
        layout.width - pad - btnSize,
        btnTop,
        layout.width - pad,
        btnTop + btnSize,
    };

    float titleRight = layout.refreshButtonRect.left - 8.0f;
    if (layout.showLinkButton) {
        layout.linkButtonRect = RectF{
            layout.refreshButtonRect.left - 6.0f - btnSize,
            btnTop,
            layout.refreshButtonRect.left - 6.0f,
            btnTop + btnSize,
        };
        titleRight = layout.linkButtonRect.left - 8.0f;
    }

    layout.headerTitleRect = RectF{
        pad,
        headerTop,
        titleRight,
        headerBottom,
    };

    const float dividerTop = headerBottom + 8.0f;
    layout.dividerRect = RectF{
        pad,
        dividerTop,
        layout.width - pad,
        dividerTop + 1.0f,
    };

    float y = layout.dividerRect.bottom + 8.0f;

    if (monitorCount == 0) {
        layout.emptyStateRect = RectF{
            pad,
            y,
            layout.width - pad,
            y + FlyoutLayout::kEmptyStateHeight,
        };
        y = layout.emptyStateRect.bottom + 12.0f;
    } else {
        layout.rows.reserve(monitorCount);
        const float rowGap = 4.0f;
        for (std::size_t i = 0; i < monitorCount; ++i) {
            MonitorRowLayout row;
            row.rowRect = RectF{
                pad - 4.0f,
                y,
                layout.width - pad + 4.0f,
                y + FlyoutLayout::kRowHeight,
            };

            const float contentLeft = pad;
            const float contentRight = layout.width - pad;
            const float labelTop = y + 6.0f;
            const float labelBottom = y + 30.0f;

            row.iconRect = RectF{
                contentLeft,
                labelTop,
                contentLeft + 22.0f,
                labelBottom,
            };
            row.percentRect = RectF{
                contentRight - 56.0f,
                labelTop,
                contentRight,
                labelBottom,
            };
            row.nameRect = RectF{
                row.iconRect.right + 6.0f,
                labelTop,
                row.percentRect.left - 8.0f,
                labelBottom,
            };

            const float sliderTop = y + 34.0f;
            const float sliderBottom = y + FlyoutLayout::kRowHeight - 2.0f;
            const float sliderCenterY = (sliderTop + sliderBottom) * 0.5f;
            const float trackHalfH = FlyoutLayout::kTrackHeight * 0.5f;

            row.sliderHitRect = RectF{
                contentLeft,
                sliderTop,
                contentRight,
                sliderBottom,
            };
            row.trackRect = RectF{
                contentLeft + FlyoutLayout::kThumbRadius,
                sliderCenterY - trackHalfH,
                contentRight - FlyoutLayout::kThumbRadius,
                sliderCenterY + trackHalfH,
            };

            layout.rows.push_back(row);
            y += FlyoutLayout::kRowHeight + (i + 1 < monitorCount ? rowGap : 0.0f);
        }
        y += 12.0f;
    }

    layout.height = y;
    return layout;
}

HitTestResult HitTestLayout(
    const FlyoutLayout& layout,
    float dipX,
    float dipY) noexcept {
    if (layout.refreshButtonRect.Contains(dipX, dipY)) {
        return {HitTargetKind::RefreshButton, 0};
    }
    if (layout.showLinkButton && layout.linkButtonRect.Contains(dipX, dipY)) {
        return {HitTargetKind::LinkButton, 0};
    }

    for (std::size_t i = 0; i < layout.rows.size(); ++i) {
        const auto& row = layout.rows[i];
        if (row.sliderHitRect.Contains(dipX, dipY)) {
            return {HitTargetKind::Slider, i};
        }
        if (row.rowRect.Contains(dipX, dipY)) {
            return {HitTargetKind::MonitorRow, i};
        }
    }

    return {HitTargetKind::None, 0};
}

int SliderXToPercent(const RectF& trackRect, float dipX) noexcept {
    const float width = trackRect.Width();
    if (width <= 0.0f) {
        return 0;
    }
    const float normalized = std::clamp((dipX - trackRect.left) / width, 0.0f, 1.0f);
    return math::ClampPercent(static_cast<int>(std::lround(normalized * 100.0f)));
}

float PercentToSliderX(const RectF& trackRect, int percent) noexcept {
    const float width = trackRect.Width();
    if (width <= 0.0f) {
        return trackRect.left;
    }
    const float normalized = static_cast<float>(math::ClampPercent(percent)) / 100.0f;
    return trackRect.left + normalized * width;
}

} // namespace brightness::ui
