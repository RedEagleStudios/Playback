#include "EditMode.h"

#include "playback/editor/ui/EditorLayout.h"
#include "playback/editor/ui/EditorTheme.h"
#include "playback/editor/ui/ReplayEditor.h"

#include "ll/api/i18n/I18n.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <string>

using namespace ll::i18n_literals;

namespace playback::editor::ui {

namespace {

ImVec2 boxMin(layout::Box const& box) { return {box.x, box.y}; }
ImVec2 boxMax(layout::Box const& box) { return {box.right(), box.bottom()}; }

// Where the dragged panel would dock: the whole layout as it would be, the moved panel lit.
void drawDockPreview(layout::Box const& content, layout::Arrangement const& preview, layout::MovablePanel moving) {
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(boxMin(content), boxMax(content), theme::kModalDim);

    struct Slot {
        layout::Box const& box;
        std::string        label;
        bool               lit;
    };
    std::array const slots{
        Slot{preview.viewport,  "playback.refactorEditor.layout.viewport"_tr(), false                                   },
        Slot{preview.timeline,  "playback.refactorEditor.timeline.title"_tr(),  moving == layout::MovablePanel::Timeline},
        Slot{
             preview.inspector,
             "playback.refactorEditor.layout.inspector"_tr(),
             moving == layout::MovablePanel::Inspector
        },
    };
    float const inset = 3.0f * metrics::scale();
    for (auto const& slot : slots) {
        ImVec2 const min{slot.box.x + inset, slot.box.y + inset};
        ImVec2 const max{slot.box.right() - inset, slot.box.bottom() - inset};
        if (max.x <= min.x || max.y <= min.y) continue;
        float const rounding = theme::kFrameRounding * 2.0f;
        dl->AddRectFilled(
            min,
            max,
            slot.lit ? theme::withAlpha(theme::kAccent, 0x55) : theme::withAlpha(theme::kBgPanel, 0xd0),
            rounding
        );
        dl->AddRect(
            min,
            max,
            slot.lit ? theme::kAccent : theme::kBorder,
            rounding,
            0,
            slot.lit ? 2.0f * metrics::scale() : 1.0f
        );
        ImVec2 const text = ImGui::CalcTextSize(slot.label.c_str());
        dl->AddText(
            {(min.x + max.x - text.x) * 0.5f, (min.y + max.y - text.y) * 0.5f},
            slot.lit ? theme::kText : theme::kTextDim,
            slot.label.c_str()
        );
    }
}

} // namespace

void EditMode::draw(PanelContext const& ctx) {
    auto& editor = ReplayEditor::getInstance();

    float const fontSize = ImGui::GetFontSize();
    auto const& style    = ImGui::GetStyle();
    // The menu bar is the only always-visible chrome, so it runs a size up from the rest of the editor.
    float const kMenuFontScale = 1.25f;
    float const kMenuHeight   = fontSize * kMenuFontScale + style.FramePadding.y * 2.0f + style.WindowBorderSize * 2.0f;
    float const kStatusHeight = metrics::statusBar();
    layout::Limits const limits{
        .inspectorMinWidth = std::max(240.0f, fontSize * 14.0f + metrics::rail()),
        .viewportMinWidth  = std::max(320.0f, fontSize * 22.0f),
        .viewportMinHeight = std::max(180.0f, fontSize * 12.0f),
        .timelineMinHeight =
            metrics::toolbarRow() + metrics::ruler() + metrics::cameraRow() * 2.0f + metrics::rangeBar(),
        .splitter = metrics::splitter(),
    };

    ImVec2 const displaySize = ImGui::GetIO().DisplaySize;
    layout::Box const
               content{0.0f, kMenuHeight, displaySize.x, std::max(1.0f, displaySize.y - kMenuHeight - kStatusHeight)};
    bool const popupOpen              = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId);
    ImGuiWindowFlags const inputBlock = popupOpen ? ImGuiWindowFlags_NoInputs : ImGuiWindowFlags_None;
    // Splitter bands overlap the panel edges, so a clicked panel must not rise above them.
    ImGuiWindowFlags const panelLayer = ImGuiWindowFlags_NoBringToFrontOnFocus;

    auto drawMenuBar = [&] {
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImVec2(displaySize.x, kMenuHeight));
        ImGui::Begin(
            "##EditorMenuBar",
            nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar
                | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_MenuBar
        );
        // Only the bar itself scales up; the dropdowns it opens inherit the editor's normal size.
        ImGui::SetWindowFontScale(kMenuFontScale);
        editor.mMenuBar.draw(ctx);
        ImGui::SetWindowFontScale(1.0f);
        ImGui::End();
    };

    // Panels paint their own toolbars and rails edge to edge, so their windows carry no padding.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));

    if (editor.isViewportFullscreen()) {
        editor.mPanelMove.reset();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(displaySize);
        ImGui::Begin(
            "##FullscreenViewport",
            nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar
                | ImGuiWindowFlags_NoScrollWithMouse | inputBlock
        );
        editor.mViewportPanel.draw(ctx);
        // The menu bar is hidden, but the export and shortcut dialogs still open from their shortcuts.
        editor.mMenuBar.drawDialogs(ctx);
        ImGui::End();
        ImGui::PopStyleVar();
        return;
    }

    // A panel being moved docks where the mouse is let go; until then the layout stays put under the preview.
    std::optional<layout::Settings> dockPreview;
    if (editor.mPanelMove) {
        ImVec2 const           mouse = ImGui::GetIO().MousePos;
        layout::Settings const docked =
            layout::dockedAt(editor.mLayout, *editor.mPanelMove, content, limits, mouse.x, mouse.y);
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dockPreview = docked;
        } else {
            editor.mPanelMove.reset();
            editor.setLayoutSettings(docked);
        }
    }

    // The saved sizes stay as they are when the window is too small for them; they come back as it grows.
    layout::Arrangement const arrangement = layout::arrange(editor.mLayout, content, limits);

    auto beginPanel = [&](char const* name, layout::Box const& box, ImGuiWindowFlags flags) {
        ImGui::SetNextWindowPos(boxMin(box));
        ImGui::SetNextWindowSize({std::max(1.0f, box.w), std::max(1.0f, box.h)});
        ImGui::Begin(
            name,
            nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar | panelLayer
                | inputBlock | flags
        );
    };

    beginPanel("##DetailsPanel", arrangement.inspector, ImGuiWindowFlags_None);
    editor.mDetailsPanel.draw(ctx);
    ImGui::End();

    beginPanel("##ViewportPanel", arrangement.viewport, ImGuiWindowFlags_NoScrollWithMouse);
    editor.mViewportPanel.draw(ctx);
    ImGui::End();

    beginPanel("##TimelinePanel", arrangement.timeline, ImGuiWindowFlags_NoScrollWithMouse);
    editor.mTimelinePanel.draw(ctx, !popupOpen);
    ImGui::End();

    // Splitter windows must keep their band size; the default minimum would spread them over the panels.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(1.0f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

    auto beginBand = [&](char const* name, layout::Box const& box) {
        ImGui::SetNextWindowPos(boxMin(box));
        ImGui::SetNextWindowSize({std::max(1.0f, box.w), std::max(1.0f, box.h)});
        ImGui::Begin(
            name,
            nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
                | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground
                | inputBlock
        );
    };

    // The bands pull onto the default sizes and onto the size at which the picture fills the viewport edge to edge.
    float const       aspect       = editor.mVideoAspectRatio;
    float const       chrome       = ViewportPanel::chromeHeight();
    std::string const defaultLabel = "playback.refactorEditor.layout.snapDefault"_tr();
    std::string const fillLabel    = "playback.refactorEditor.layout.snapFillPicture"_tr();

    {
        std::array const targets{
            SnapTarget{layout::kDefaultInspectorRatio, defaultLabel.c_str()},
            SnapTarget{layout::inspectorRatioFillingPicture(arrangement, content, aspect, chrome), fillLabel.c_str()},
        };
        beginBand("##DetailsSplitter", arrangement.inspectorBand);
        auto const ratio = editor.mSplitter.draw(
            "##details-splitter",
            true,
            arrangement.inspectorRatio,
            {.extent  = content.w,
             .growth  = layout::inspectorGrowth(editor.mLayout),
             .min     = arrangement.inspectorRange.min,
             .max     = arrangement.inspectorRange.max,
             .targets = targets,
             .snap    = editor.mLayoutSnap}
        );
        if (ratio) editor.mLayout.inspectorRatio = *ratio;
        ImGui::End();
    }

    {
        std::array const targets{
            SnapTarget{layout::kDefaultTimelineRatio, defaultLabel.c_str()},
            SnapTarget{
                       layout::timelineRatioFillingPicture(arrangement, content, limits, aspect, chrome),
                       fillLabel.c_str()
            },
        };
        beginBand("##TimelineSplitter", arrangement.timelineBand);
        auto const ratio = editor.mSplitter.draw(
            "##timeline-splitter",
            false,
            arrangement.timelineRatio,
            {.extent  = content.h,
             .growth  = layout::timelineGrowth(editor.mLayout),
             .min     = arrangement.timelineRange.min,
             .max     = arrangement.timelineRange.max,
             .targets = targets,
             .snap    = editor.mLayoutSnap}
        );
        if (ratio) editor.mLayout.timelineRatio = *ratio;
        ImGui::End();
    }
    ImGui::PopStyleVar(2);

    // Sizes and the timeline's view are saved once a drag ends rather than every frame of it.
    static layout::Settings savedLayout           = editor.mLayout;
    static float            savedTrackListRatio   = editor.mTimelinePanel.trackListWidthRatio();
    static float            savedZoomScale        = editor.mTimelinePanel.zoomScale();
    static float            savedHorizontalScroll = editor.mTimelinePanel.horizontalScroll();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)
        && (savedLayout != editor.mLayout || savedTrackListRatio != editor.mTimelinePanel.trackListWidthRatio()
            || savedZoomScale != editor.mTimelinePanel.zoomScale()
            || savedHorizontalScroll != editor.mTimelinePanel.horizontalScroll())) {
        editor.saveLayoutPreferences();
        savedLayout           = editor.mLayout;
        savedTrackListRatio   = editor.mTimelinePanel.trackListWidthRatio();
        savedZoomScale        = editor.mTimelinePanel.zoomScale();
        savedHorizontalScroll = editor.mTimelinePanel.horizontalScroll();
    }

    {
        ImGui::SetNextWindowPos(ImVec2(0, displaySize.y - kStatusHeight));
        ImGui::SetNextWindowSize(ImVec2(displaySize.x, kStatusHeight));
        ImGui::Begin(
            "##StatusPanel",
            nullptr,
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar
                | ImGuiWindowFlags_NoScrollWithMouse | inputBlock
        );
        editor.mStatusPanel.draw(ctx);
        ImGui::End();
    }

    ImGui::PopStyleVar();
    drawMenuBar();

    if (dockPreview) {
        ImGui::SetMouseCursor(theme::kCursorGrabbing);
        drawDockPreview(content, layout::arrange(*dockPreview, content, limits), *editor.mPanelMove);
    }
}

} // namespace playback::editor::ui
