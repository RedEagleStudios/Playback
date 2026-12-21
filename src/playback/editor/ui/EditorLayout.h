#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

// Where the editor's panels sit and how big they are, in plain numbers so it can be tested without ImGui.
namespace playback::editor::ui::layout {

enum class InspectorSide : std::uint8_t { Right, Left };
enum class TimelineEdge : std::uint8_t { Bottom, Top };
// The panels a grip can move; the viewport takes whatever room they leave.
enum class MovablePanel : std::uint8_t { Inspector, Timeline };

constexpr float kDefaultInspectorRatio = 0.28f;
constexpr float kDefaultTimelineRatio  = 0.35f;
constexpr float kMaxInspectorRatio     = 0.50f;
constexpr float kMaxTimelineRatio      = 0.70f;

struct Settings {
    InspectorSide inspectorSide{InspectorSide::Right};
    TimelineEdge  timelineEdge{TimelineEdge::Bottom};
    // The timeline runs the window's whole width, past the inspector, instead of under the viewport alone.
    bool timelineFullWidth{};
    // The inspector's share of the content width and the timeline's share of the content height.
    float inspectorRatio{kDefaultInspectorRatio};
    float timelineRatio{kDefaultTimelineRatio};

    bool operator==(Settings const&) const = default;
};

struct Box {
    float x{};
    float y{};
    float w{};
    float h{};

    [[nodiscard]] float right() const { return x + w; }
    [[nodiscard]] float bottom() const { return y + h; }
    [[nodiscard]] bool  contains(float px, float py) const {
        return px >= x && px < right() && py >= y && py < bottom();
    }
};

struct Limits {
    float inspectorMinWidth{};
    float viewportMinWidth{};
    float viewportMinHeight{};
    float timelineMinHeight{};
    // The bands dragged to resize. The inspector's straddles its edge; the timeline's is a gap of its own.
    float splitter{};
};

struct RatioRange {
    float min{};
    float max{};
};

struct Arrangement {
    // The ratios the boxes use: the settings' own, pulled into the ranges the content leaves room for.
    float      inspectorRatio{};
    float      timelineRatio{};
    RatioRange inspectorRange;
    RatioRange timelineRange;
    Box        viewport;
    Box        timeline;
    Box        inspector;
    Box        inspectorBand;
    Box        timelineBand;
};

[[nodiscard]] inline RatioRange inspectorRange(Box const& content, Limits const& limits) {
    float const width = std::max(1.0f, content.w);
    float const max   = std::min(kMaxInspectorRatio, 1.0f - limits.viewportMinWidth / width);
    return {std::min(limits.inspectorMinWidth / width, max), max};
}

[[nodiscard]] inline RatioRange timelineRange(Box const& content, Limits const& limits) {
    float const height = std::max(1.0f, content.h);
    float const max    = std::min(kMaxTimelineRatio, 1.0f - limits.viewportMinHeight / height);
    return {std::min(limits.timelineMinHeight / height, max), max};
}

[[nodiscard]] inline Arrangement arrange(Settings const& settings, Box const& content, Limits const& limits) {
    Arrangement result;
    result.inspectorRange = inspectorRange(content, limits);
    result.timelineRange  = timelineRange(content, limits);
    result.inspectorRatio = std::clamp(settings.inspectorRatio, result.inspectorRange.min, result.inspectorRange.max);
    result.timelineRatio  = std::clamp(settings.timelineRatio, result.timelineRange.min, result.timelineRange.max);

    float const s          = limits.splitter;
    float const inspectorW = content.w * result.inspectorRatio;
    float const timelineH  = content.h * result.timelineRatio;
    bool const  left       = settings.inspectorSide == InspectorSide::Left;
    bool const  top        = settings.timelineEdge == TimelineEdge::Top;
    float const inspectorX = left ? content.x : content.right() - inspectorW;
    float const workspaceX = left ? content.x + inspectorW : content.x;
    float const workspaceW = content.w - inspectorW;
    float const edgeX      = left ? content.x + inspectorW : content.right() - inspectorW;

    // The timeline takes its edge of `span`; the rest of the span, past the band, is left for the other panels.
    float const timelineY = top ? content.y : content.bottom() - timelineH;
    float const bandY     = top ? content.y + timelineH : content.bottom() - timelineH - s;
    float const restY     = top ? content.y + timelineH + s : content.y;
    float const restH     = std::max(0.0f, content.h - timelineH - s);

    if (settings.timelineFullWidth) {
        result.timeline      = {content.x, timelineY, content.w, timelineH};
        result.timelineBand  = {content.x, bandY, content.w, s};
        result.inspector     = {inspectorX, restY, inspectorW, restH};
        result.viewport      = {workspaceX, restY, workspaceW, restH};
        result.inspectorBand = {edgeX - s * 0.5f, restY, s, restH};
    } else {
        result.timeline      = {workspaceX, timelineY, workspaceW, timelineH};
        result.timelineBand  = {workspaceX, bandY, workspaceW, s};
        result.inspector     = {inspectorX, content.y, inspectorW, content.h};
        result.viewport      = {workspaceX, restY, workspaceW, restH};
        result.inspectorBand = {edgeX - s * 0.5f, content.y, s, content.h};
    }
    return result;
}

// Which way a band's drag grows its panel: +1 when moving right (or down) widens (or heightens) it, -1 when moving left
// (or up) does.
[[nodiscard]] inline float inspectorGrowth(Settings const& settings) {
    return settings.inspectorSide == InspectorSide::Left ? 1.0f : -1.0f;
}

[[nodiscard]] inline float timelineGrowth(Settings const& settings) {
    return settings.timelineEdge == TimelineEdge::Top ? 1.0f : -1.0f;
}

// The inspector ratio at which the viewport's picture, at `aspect`, fills the viewport's width exactly at its current
// height. `chromeHeight` is the viewport's height that is not picture (its toolbar and player bar).
[[nodiscard]] inline float
inspectorRatioFillingPicture(Arrangement const& arrangement, Box const& content, float aspect, float chromeHeight) {
    float const pictureW = aspect * std::max(0.0f, arrangement.viewport.h - chromeHeight);
    return (content.w - pictureW) / std::max(1.0f, content.w);
}

// The timeline ratio at which the viewport's picture fills the viewport's height exactly at its current width.
[[nodiscard]] inline float timelineRatioFillingPicture(
    Arrangement const& arrangement,
    Box const&         content,
    Limits const&      limits,
    float              aspect,
    float              chromeHeight
) {
    float const viewportH = arrangement.viewport.w / std::max(0.01f, aspect) + chromeHeight;
    return (content.h - limits.splitter - viewportH) / std::max(1.0f, content.h);
}

// The index of the target nearest `value` and no further than `threshold` from it.
[[nodiscard]] inline std::optional<std::size_t>
nearestTarget(float value, std::span<float const> targets, float threshold) {
    std::optional<std::size_t> best;
    float                      bestDistance = threshold;
    for (std::size_t i = 0; i < targets.size(); ++i) {
        float const distance = std::abs(targets[i] - value);
        if (distance <= bestDistance) {
            best         = i;
            bestDistance = distance;
        }
    }
    return best;
}

// The settings with `panel` docked where a drag let go at (px, py): the inspector takes the nearer side; the timeline
// takes the nearer edge, across the whole width when let go over the inspector's column.
[[nodiscard]] inline Settings
dockedAt(Settings settings, MovablePanel panel, Box const& content, Limits const& limits, float px, float py) {
    if (panel == MovablePanel::Inspector) {
        settings.inspectorSide = px < content.x + content.w * 0.5f ? InspectorSide::Left : InspectorSide::Right;
        return settings;
    }
    Arrangement const current  = arrange(settings, content, limits);
    settings.timelineEdge      = py < content.y + content.h * 0.5f ? TimelineEdge::Top : TimelineEdge::Bottom;
    settings.timelineFullWidth = px >= current.inspector.x && px < current.inspector.right();
    return settings;
}

} // namespace playback::editor::ui::layout
