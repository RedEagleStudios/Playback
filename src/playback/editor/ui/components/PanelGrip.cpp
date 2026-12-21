#include "playback/editor/ui/components/PanelGrip.h"

#include "playback/editor/ui/EditorTheme.h"
#include "playback/editor/ui/components/Widgets.h"
#include "playback/editor/ui/iconfont.h"

#include "ll/api/i18n/I18n.h"

#include "imgui.h"

using namespace ll::i18n_literals;

namespace playback::editor::ui {

void panelGrip(PanelContext const& ctx, layout::MovablePanel panel, char const* tooltip) {
    bool const  moving = ctx.commands.isPanelMoving(panel);
    char const* id     = panel == layout::MovablePanel::Inspector ? "##inspector-grip" : "##timeline-grip";
    bool const  click  = widgets::iconToggle(id, ICON_DRAG, moving ? nullptr : tooltip, moving);
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
        ImGui::SetMouseCursor(ImGui::IsItemActive() ? theme::kCursorGrabbing : theme::kCursorGrab);
    }
    if (!moving && ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        ctx.commands.beginPanelMove(panel);
    }
    // A drag let go back over the grip still counts as a click to ImGui; only a mouse that stayed put opens the menu.
    ImGuiIO const& io = ImGui::GetIO();
    bool const     stayedPut =
        io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < io.MouseDragThreshold * io.MouseDragThreshold;
    if (click && stayedPut) ImGui::OpenPopup(id);
    if (ImGui::BeginPopup(id)) {
        layoutMenuItems(ctx);
        ImGui::EndPopup();
    }
}

void layoutMenuItems(PanelContext const& ctx, bool enabled) {
    layout::Settings layout = ctx.commands.layoutSettings();
    bool const       left   = layout.inspectorSide == layout::InspectorSide::Left;
    bool const       top    = layout.timelineEdge == layout::TimelineEdge::Top;
    if (ImGui::MenuItem("playback.refactorEditor.layout.inspectorLeft"_tr().c_str(), nullptr, left, enabled)) {
        layout.inspectorSide = layout::InspectorSide::Left;
    }
    if (ImGui::MenuItem("playback.refactorEditor.layout.inspectorRight"_tr().c_str(), nullptr, !left, enabled)) {
        layout.inspectorSide = layout::InspectorSide::Right;
    }
    ImGui::Separator();
    if (ImGui::MenuItem("playback.refactorEditor.layout.timelineTop"_tr().c_str(), nullptr, top, enabled)) {
        layout.timelineEdge = layout::TimelineEdge::Top;
    }
    if (ImGui::MenuItem("playback.refactorEditor.layout.timelineBottom"_tr().c_str(), nullptr, !top, enabled)) {
        layout.timelineEdge = layout::TimelineEdge::Bottom;
    }
    if (ImGui::MenuItem(
            "playback.refactorEditor.layout.timelineFullWidth"_tr().c_str(),
            nullptr,
            layout.timelineFullWidth,
            enabled
        )) {
        layout.timelineFullWidth = !layout.timelineFullWidth;
    }
    ctx.commands.setLayoutSettings(layout);
    ImGui::Separator();
    if (ImGui::MenuItem(
            "playback.refactorEditor.layout.snap"_tr().c_str(),
            nullptr,
            ctx.commands.isLayoutSnapEnabled(),
            enabled
        )) {
        ctx.commands.setLayoutSnapEnabled(!ctx.commands.isLayoutSnapEnabled());
    }
    if (ImGui::MenuItem("playback.refactorEditor.layout.reset"_tr().c_str(), nullptr, false, enabled)) {
        ctx.commands.resetLayout();
    }
}

} // namespace playback::editor::ui
