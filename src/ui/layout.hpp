#pragma once

#include <cstddef>
#include <vector>

namespace brightness::ui {

struct RectF {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    [[nodiscard]] constexpr bool Contains(float x, float y) const noexcept {
        return x >= left && x <= right && y >= top && y <= bottom;
    }

    [[nodiscard]] constexpr float Width() const noexcept {
        return right - left;
    }

    [[nodiscard]] constexpr float Height() const noexcept {
        return bottom - top;
    }
};

enum class HitTargetKind {
    None,
    RefreshButton,
    LinkButton,
    Slider,
    MonitorRow,
};

struct HitTestResult {
    HitTargetKind kind = HitTargetKind::None;
    std::size_t monitorIndex = 0;

    [[nodiscard]] constexpr bool operator==(const HitTestResult&) const noexcept = default;
};

struct MonitorRowLayout {
    RectF rowRect;
    RectF iconRect;
    RectF nameRect;
    RectF percentRect;
    RectF sliderHitRect;
    RectF trackRect;
};

struct FlyoutLayout {
    static constexpr float kFlyoutWidth = 360.0f;
    static constexpr float kOuterPad = 16.0f;
    static constexpr float kHeaderHeight = 36.0f;
    static constexpr float kRowHeight = 68.0f;
    static constexpr float kEmptyStateHeight = 96.0f;
    static constexpr float kThumbRadius = 10.0f;
    static constexpr float kTrackHeight = 4.0f;
    static constexpr float kButtonSize = 32.0f;

    float width = kFlyoutWidth;
    float height = 0.0f;

    RectF headerTitleRect;
    RectF linkButtonRect;
    RectF refreshButtonRect;
    RectF dividerRect;
    RectF emptyStateRect;

    bool showLinkButton = false;
    std::vector<MonitorRowLayout> rows;
};

[[nodiscard]] FlyoutLayout ComputeFlyoutLayout(
    std::size_t monitorCount,
    std::size_t controllableCount,
    bool isLoading);

[[nodiscard]] HitTestResult HitTestLayout(
    const FlyoutLayout& layout,
    float dipX,
    float dipY) noexcept;

[[nodiscard]] int SliderXToPercent(const RectF& trackRect, float dipX) noexcept;
[[nodiscard]] float PercentToSliderX(const RectF& trackRect, int percent) noexcept;

} // namespace brightness::ui
