#include "playback/editor/ui/EditorLayout.h"

#include <doctest/doctest.h>

#include <array>

namespace layout = playback::editor::ui::layout;

namespace {

constexpr layout::Box    kContent{0.0f, 30.0f, 1000.0f, 600.0f};
constexpr layout::Limits kLimits{
    .inspectorMinWidth = 200.0f,
    .viewportMinWidth  = 300.0f,
    .viewportMinHeight = 150.0f,
    .timelineMinHeight = 100.0f,
    .splitter          = 4.0f,
};

layout::Settings settings(layout::InspectorSide side, layout::TimelineEdge edge, bool fullWidth) {
    layout::Settings result;
    result.inspectorSide     = side;
    result.timelineEdge      = edge;
    result.timelineFullWidth = fullWidth;
    result.inspectorRatio    = 0.3f;
    result.timelineRatio     = 0.25f;
    return result;
}

} // namespace

TEST_CASE("editor layout: inspector right, timeline under the viewport") {
    auto const a =
        layout::arrange(settings(layout::InspectorSide::Right, layout::TimelineEdge::Bottom, false), kContent, kLimits);
    CHECK(a.inspector.x == doctest::Approx(700.0f));
    CHECK(a.inspector.h == doctest::Approx(600.0f));
    CHECK(a.viewport.x == 0.0f);
    CHECK(a.viewport.w == doctest::Approx(700.0f));
    CHECK(a.viewport.y == 30.0f);
    CHECK(a.viewport.h == doctest::Approx(600.0f - 150.0f - 4.0f));
    CHECK(a.timeline.y == doctest::Approx(630.0f - 150.0f));
    CHECK(a.timeline.w == doctest::Approx(700.0f));
    CHECK(a.timelineBand.bottom() == doctest::Approx(a.timeline.y));
    CHECK(a.inspectorBand.x + a.inspectorBand.w * 0.5f == doctest::Approx(700.0f));
}

TEST_CASE("editor layout: inspector left, timeline on top across the full width") {
    auto const a =
        layout::arrange(settings(layout::InspectorSide::Left, layout::TimelineEdge::Top, true), kContent, kLimits);
    CHECK(a.timeline.x == 0.0f);
    CHECK(a.timeline.y == 30.0f);
    CHECK(a.timeline.w == 1000.0f);
    CHECK(a.timelineBand.y == doctest::Approx(30.0f + 150.0f));
    CHECK(a.inspector.x == 0.0f);
    CHECK(a.inspector.y == doctest::Approx(30.0f + 150.0f + 4.0f));
    CHECK(a.inspector.bottom() == doctest::Approx(630.0f));
    CHECK(a.viewport.x == doctest::Approx(300.0f));
    CHECK(a.viewport.right() == doctest::Approx(1000.0f));
    CHECK(a.viewport.y == a.inspector.y);
    CHECK(a.inspectorBand.y == a.inspector.y);
    CHECK(a.inspectorBand.h == a.inspector.h);
}

TEST_CASE("editor layout: ratios the window has no room for are pulled into range for the boxes only") {
    auto s           = settings(layout::InspectorSide::Right, layout::TimelineEdge::Bottom, false);
    s.inspectorRatio = 0.9f;
    s.timelineRatio  = 0.01f;
    auto const a     = layout::arrange(s, kContent, kLimits);
    CHECK(a.inspectorRatio == doctest::Approx(0.5f));
    CHECK(a.timelineRatio == doctest::Approx(100.0f / 600.0f));
    CHECK(a.viewport.w >= kLimits.viewportMinWidth);
}

TEST_CASE("editor layout: the fill targets give a viewport whose picture fills it at the aspect") {
    auto        s      = settings(layout::InspectorSide::Right, layout::TimelineEdge::Bottom, false);
    float const chrome = 60.0f;
    float const aspect = 16.0f / 9.0f;

    s.inspectorRatio =
        layout::inspectorRatioFillingPicture(layout::arrange(s, kContent, kLimits), kContent, aspect, chrome);
    auto const wide = layout::arrange(s, kContent, kLimits);
    CHECK(wide.viewport.w / (wide.viewport.h - chrome) == doctest::Approx(aspect));

    s.inspectorRatio = 0.3f;
    s.timelineRatio =
        layout::timelineRatioFillingPicture(layout::arrange(s, kContent, kLimits), kContent, kLimits, aspect, chrome);
    auto const tall = layout::arrange(s, kContent, kLimits);
    CHECK(tall.viewport.w / (tall.viewport.h - chrome) == doctest::Approx(aspect));
}

TEST_CASE("editor layout: a drag snaps to the nearest target within the threshold only") {
    std::array const targets{0.28f, 0.31f};
    CHECK(layout::nearestTarget(0.30f, targets, 0.02f) == 1u);
    CHECK(layout::nearestTarget(0.285f, targets, 0.02f) == 0u);
    CHECK_FALSE(layout::nearestTarget(0.4f, targets, 0.02f).has_value());
}

TEST_CASE("editor layout: a dragged panel docks at the side or edge the mouse is let go near") {
    auto const start = settings(layout::InspectorSide::Right, layout::TimelineEdge::Bottom, false);

    auto const inspector = layout::dockedAt(start, layout::MovablePanel::Inspector, kContent, kLimits, 100.0f, 400.0f);
    CHECK(inspector.inspectorSide == layout::InspectorSide::Left);
    CHECK(inspector.timelineEdge == layout::TimelineEdge::Bottom);
    CHECK(inspector.inspectorRatio == start.inspectorRatio);

    auto const top = layout::dockedAt(start, layout::MovablePanel::Timeline, kContent, kLimits, 300.0f, 100.0f);
    CHECK(top.timelineEdge == layout::TimelineEdge::Top);
    CHECK_FALSE(top.timelineFullWidth);

    // Over the inspector's column (x 700-1000 on the right) the timeline takes the whole width.
    auto const full = layout::dockedAt(start, layout::MovablePanel::Timeline, kContent, kLimits, 850.0f, 600.0f);
    CHECK(full.timelineEdge == layout::TimelineEdge::Bottom);
    CHECK(full.timelineFullWidth);
}
