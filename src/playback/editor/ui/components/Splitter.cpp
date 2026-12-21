#include "playback/editor/ui/components/Splitter.h"

#include "playback/editor/ui/EditorLayout.h"
#include "playback/editor/ui/EditorTheme.h"
#include "playback/editor/ui/components/Widgets.h"

#include "imgui.h"

#include <algorithm>
#include <array>

namespace playback::editor::ui {

namespace {

constexpr std::size_t kMaxSnapTargets = 8;
// How close, in pixels at 1x scale, the band must come to a target to pull onto it.
constexpr float kSnapDistance = 10.0f;

} // namespace

// Dragging follows the mouse delta, so grabbing the band off-centre does not jump the split.
std::optional<float> Splitter::draw(char const* id, bool vertical, float ratio, Drag const& drag) {
    ImVec2 const min  = ImGui::GetWindowPos();
    ImVec2 const size = ImGui::GetWindowSize();
    ImVec2 const max{min.x + size.x, min.y + size.y};
    ImGui::SetCursorScreenPos(min);
    ImGui::InvisibleButton(id, size);
    bool const hovered = ImGui::IsItemHovered();
    bool const active  = ImGui::IsItemActive();
    if (ImGui::IsItemActivated()) mDragStartRatio = ratio;
    if (hovered || active) ImGui::SetMouseCursor(active ? theme::kCursorGrabbing : theme::kCursorGrab);

    char const* snappedLabel = nullptr;
    if (active && drag.extent > 0.0f) {
        ImVec2 const delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left, 0.0f);
        float const  moved = (vertical ? delta.x : delta.y) * drag.growth / drag.extent;
        ratio              = std::clamp(mDragStartRatio + moved, drag.min, drag.max);
        if (drag.snap && !ImGui::GetIO().KeyAlt) {
            // Only targets the band can reach compete, so one past the limit never hides a reachable one.
            std::array<float, kMaxSnapTargets>       ratios{};
            std::array<char const*, kMaxSnapTargets> labels{};
            std::size_t                              count = 0;
            for (auto const& target : drag.targets) {
                if (count == ratios.size() || target.ratio < drag.min || target.ratio > drag.max) continue;
                ratios[count]   = target.ratio;
                labels[count++] = target.label;
            }
            float const threshold = kSnapDistance * metrics::scale() / drag.extent;
            if (auto const hit = layout::nearestTarget(ratio, std::span(ratios.data(), count), threshold)) {
                ratio        = ratios[*hit];
                snappedLabel = labels[*hit];
            }
        }
    }

    // Its own window already sits above the panels; the foreground list would cover tooltips instead.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(min, max, false);
    if (snappedLabel) {
        dl->AddRectFilled(min, max, theme::kIconHighlight);
    } else if (hovered || active) {
        dl->AddRectFilled(min, max, active ? theme::kAccent : theme::withAlpha(theme::kAccent, 0xa0));
    } else if (vertical) {
        float const x = (min.x + max.x) * 0.5f;
        dl->AddRectFilled({x - 1, min.y}, {x + 1, max.y}, theme::kBorder);
    } else {
        float const y = (min.y + max.y) * 0.5f;
        dl->AddRectFilled({min.x, y - 1}, {max.x, y + 1}, theme::kBorder);
    }
    dl->PopClipRect();
    if (snappedLabel) widgets::hoverTooltip(snappedLabel);
    return active ? std::optional{ratio} : std::nullopt;
}

} // namespace playback::editor::ui
