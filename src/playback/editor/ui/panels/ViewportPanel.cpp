#include "ViewportPanel.h"

#include "playback/editor/graphics/BlurEffects.h"
#include "playback/editor/graphics/PreviewFrameAspect.h"
#include "playback/editor/input/FlySpeed.h"
#include "playback/editor/input/KeyMap.h"
#include "playback/editor/ui/EditorTheme.h"
#include "playback/editor/ui/components/Widgets.h"
#include "playback/editor/ui/iconfont.h"
#include "playback/editor/ui/components/PlayerPicker.h"

#include "imgui.h"
#include "ll/api/i18n/I18n.h"

#include <glm/mat4x4.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <utility>

namespace playback::editor::ui {
using namespace playback::state;

using namespace ll::i18n_literals;

namespace {

struct AspectPreset {
    char const* label;
    float       ratio;
};

constexpr std::array kAspectPresets{
    AspectPreset{"16:9",   16.0f / 9.0f},
    AspectPreset{"21:9",   21.0f / 9.0f},
    AspectPreset{"4:3",    4.0f / 3.0f },
    AspectPreset{"1:1",    1.0f        },
    AspectPreset{"9:16",   9.0f / 16.0f},
    AspectPreset{"2.39:1", 2.39f       },
};

char const* aspectLabel(float ratio) {
    for (auto const& preset : kAspectPresets)
        if (std::abs(preset.ratio - ratio) < 0.01f) return preset.label;
    return nullptr;
}

// Pixels around an entity's projected box that still count as clicking it.
constexpr float kPickSlackPixels = 6.0f;
// Entries in the nearby entities menu.
constexpr size_t kNearbyEntityLimit = 30;

// The viewport's zoom over the fitted picture, and what one notch of Ctrl+wheel multiplies it by.
constexpr float kMinZoom       = 0.25f;
constexpr float kMaxZoom       = 16.0f;
constexpr float kWheelZoomStep = 1.2f;
// The zoom menu's sizes, in percent of the game's own pixels.
constexpr std::array kZoomPresets{50, 100, 150, 200, 300};

void submitFollow(PanelContext const& ctx, std::string choice) {
    EditorAction action{EditorActionType::SetFollowRecordedPlayer};
    action.value = true;
    action.id    = std::move(choice);
    ctx.submitAction(std::move(action));
}

std::string entityMenuLabel(replay::ReplaySession::ReplayEntityInfo const& entity) {
    if (entity.recorder) return "playback.refactorEditor.playerPicker.recorder"_tr() + " (" + entity.label + ")";
    return entity.label;
}

} // namespace

std::optional<replay::ReplaySession::ReplayEntityInfo>
ViewportPanel::pickEntityAt(PanelContext const& ctx, ImVec2 const& mouse) const {
    if (!ctx.cameraProjection) return std::nullopt;
    auto const&  matrix = ctx.cameraProjection->viewProjection;
    double const nearW  = std::max(0.001, static_cast<double>(ctx.cameraProjection->nearClipW));
    auto const   project = [&](double x, double y, double z) -> std::optional<std::pair<ImVec2, double>> {
        ::glm::dvec4 const clip = matrix * ::glm::dvec4{x, y, z, 1.0};
        if (!std::isfinite(clip.w) || clip.w < nearW) return std::nullopt;
        double const ndcX = clip.x / clip.w;
        double const ndcY = clip.y / clip.w;
        if (!std::isfinite(ndcX) || !std::isfinite(ndcY)) return std::nullopt;
        return std::pair{
            ImVec2{
                mImageRect.min.x + static_cast<float>(ndcX * 0.5 + 0.5) * mImageRect.GetWidth(),
                mImageRect.min.y + static_cast<float>(0.5 - ndcY * 0.5) * mImageRect.GetHeight(),
            },
            clip.w,
        };
    };

    std::optional<replay::ReplaySession::ReplayEntityInfo> best;
    double                                                 bestDepth = std::numeric_limits<double>::max();
    for (auto const& entity : replay::ReplaySession::getInstance().replayEntities()) {
        // A screen rectangle from the feet and head points, widened to the box half width at that depth.
        auto const feet = project(entity.x, entity.y, entity.z);
        auto const head = project(entity.x, entity.y + entity.height, entity.z);
        if (!feet || !head) continue;
        float const top    = std::min(feet->first.y, head->first.y);
        float const bottom = std::max(feet->first.y, head->first.y);
        float const halfW  = std::max(4.0f, (bottom - top) * 0.3f) + kPickSlackPixels;
        float const centerX = (feet->first.x + head->first.x) * 0.5f;
        if (mouse.x < centerX - halfW || mouse.x > centerX + halfW) continue;
        if (mouse.y < top - kPickSlackPixels || mouse.y > bottom + kPickSlackPixels) continue;
        double const depth = std::min(feet->second, head->second);
        if (depth >= bestDepth) continue;
        bestDepth = depth;
        best      = entity;
    }
    return best;
}

void ViewportPanel::drawEntityPickMenu(PanelContext const& ctx) {
    float const scale = metrics::scale();
    ImVec4      bg    = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
    bg.w *= 0.86f;
    ImGui::PushStyleColor(ImGuiCol_PopupBg, bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {14.0f * scale, 10.0f * scale});
    bool const open = ImGui::BeginPopup("##viewport-entity-menu");
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (!open) return;
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {10.0f * scale, 8.0f * scale});
    auto&      session   = replay::ReplaySession::getInstance();
    bool const following = ctx.state.followingRecordedPlayer;
    if (mPickedEntity) {
        auto const& entity   = *mPickedEntity;
        bool const  selected = following && session.userReplaySubjectChoice() == entity.choice;
        std::string const label =
            "playback.refactorEditor.viewport.followEntity"_tr(entityMenuLabel(entity)) + "##pick-follow";
        if (ImGui::MenuItem(label.c_str(), nullptr, selected)) submitFollow(ctx, entity.choice);
        // The recorder's row carries no choice to name it by, so it is not offered.
        if (!entity.recorder && !entity.choice.empty()) {
            std::string const pose =
                "playback.refactorEditor.viewport.addPoseKey"_tr(entityMenuLabel(entity)) + "##pick-pose";
            if (ImGui::MenuItem(pose.c_str())) ctx.commands.addPoseKeyAtPlayhead(entity.choice, entity.label);
        }
    } else {
        ImGui::TextDisabled("%s", "playback.refactorEditor.viewport.noEntityHere"_tr().c_str());
    }
    ImGui::Separator();
    if (ImGui::MenuItem("playback.refactorEditor.viewport.freeCamera"_tr().c_str(), nullptr, !following)) {
        ctx.selection.clear();
        ctx.submitAction({EditorActionType::ClearPreviewCamera});
    }
    ImGui::PopStyleVar();
    ImGui::EndPopup();
}

void ViewportPanel::draw(PanelContext const& ctx) {
    // Full screen is the picture and its player bar alone.
    if (!ctx.commands.isViewportFullscreen()) drawToolbar(ctx);

    float const  barHeight = metrics::toolbarRow();
    ImVec2 const avail     = ImGui::GetContentRegionAvail();
    ImDrawList*  drawList  = ImGui::GetWindowDrawList();
    ImVec2 const sceneMin  = ImGui::GetCursorScreenPos();
    // The player bar takes its row under the picture rather than covering it.
    ImVec2 const sceneSize{std::max(1.0f, avail.x), std::max(1.0f, avail.y - barHeight)};
    ImVec2 const sceneMax{sceneMin.x + sceneSize.x, sceneMin.y + sceneSize.y};
    mSceneRect = {sceneMin, sceneMax};
    drawList->AddRectFilled(sceneMin, sceneMax, theme::kViewportBg);

    float const  sceneAspectRatio = sceneSize.x / sceneSize.y;
    ImVec2 const fitSize          = sceneAspectRatio > mVideoAspectRatio
                                      ? ImVec2(sceneSize.y * mVideoAspectRatio, sceneSize.y)
                                      : ImVec2(sceneSize.x, sceneSize.x / mVideoAspectRatio);
    // The zoom scales the frame about its centre, which pans only as far as the frame still covers the viewer.
    ImVec2 const videoSize(fitSize.x * mZoom, fitSize.y * mZoom);
    ImVec2 const panLimit(
        std::max(0.0f, (videoSize.x - sceneSize.x) * 0.5f),
        std::max(0.0f, (videoSize.y - sceneSize.y) * 0.5f)
    );
    mPan = {std::clamp(mPan.x, -panLimit.x, panLimit.x), std::clamp(mPan.y, -panLimit.y, panLimit.y)};
    ImVec2 const videoMin(
        sceneMin.x + (sceneSize.x - videoSize.x) * 0.5f + mPan.x,
        sceneMin.y + (sceneSize.y - videoSize.y) * 0.5f + mPan.y
    );
    ImVec2 const videoMax(videoMin.x + videoSize.x, videoMin.y + videoSize.y);
    ImVec2 const shownMin(std::max(videoMin.x, sceneMin.x), std::max(videoMin.y, sceneMin.y));
    ImVec2 const shownMax(std::min(videoMax.x, sceneMax.x), std::min(videoMax.y, sceneMax.y));
    mVideoRect = {shownMin, shownMax};

    // The game renders the whole window, and an export of any shape keeps the window's vertical view (Bedrock's FOV is
    // vertical). A narrower frame (9:16) is an exact centred crop of the window. A wider one (21:9, 2.39:1) sees past
    // the window's sides, so the game renders it into a centred band of the window at the frame's shape
    // (PreviewFrameAspect.h), and the frame shows that band; until the band is up, the window frame shows at the
    // frame's height with dark sides. The zoom only scales how the texture is shown.
    ImVec2 const displaySize = ImGui::GetIO().DisplaySize;
    float const  gameAspect  = displaySize.x / std::max(1.0f, displaySize.y);
    mFrameAspectRequest      = mVideoAspectRatio > gameAspect ? std::optional{mVideoAspectRatio} : std::nullopt;
    auto const   band        = graphics::previewFrameBand();
    bool const   banded      = band && std::abs(band->aspect - mVideoAspectRatio) < 0.001f;
    ImVec2 const imageSize   = banded ? videoSize : ImVec2(videoSize.y * gameAspect, videoSize.y);
    ImVec2 const imageMin(videoMin.x + (videoSize.x - imageSize.x) * 0.5f, videoMin.y);
    mImageRect = {imageMin, {imageMin.x + imageSize.x, videoMax.y}};
    // The frame's height covers the window's (or the band's) rows of game pixels.
    float const sourceRows = displaySize.y * (banded ? band->bottom - band->top : 1.0f);
    mFitPixelScale         = sourceRows > 0.0f ? fitSize.y / sourceRows : 0.0f;

    drawList->PushClipRect(sceneMin, sceneMax, true);
    if (mGameTexture) {
        float const  shownMinX = std::max(videoMin.x, imageMin.x);
        float const  shownMaxX = std::min(videoMax.x, imageMin.x + imageSize.x);
        ImVec2 const uvMin((shownMinX - imageMin.x) / imageSize.x, banded ? band->top : 0.0f);
        ImVec2 const uvMax((shownMaxX - imageMin.x) / imageSize.x, banded ? band->bottom : 1.0f);
        drawList->AddImage(ImTextureRef(mGameTexture), {shownMinX, videoMin.y}, {shownMaxX, videoMax.y}, uvMin, uvMax);
        // Layers over the picture, framed like the export: the camera's view spans the whole game image.
        if (auto const* project = ctx.project()) {
            std::optional<overlay::OverlayCamera> camera;
            if (ctx.cameraProjection) {
                camera = overlay::OverlayCamera{
                    ctx.cameraProjection->viewProjection,
                    static_cast<double>(ctx.cameraProjection->nearClipW),
                    mImageRect.min.x - videoMin.x,
                    mImageRect.min.y - videoMin.y,
                    mImageRect.max.x - videoMin.x,
                    mImageRect.max.y - videoMin.y,
                };
            }
            drawList->PushClipRect(videoMin, videoMax, true);
            mOverlayPreview.draw(
                drawList,
                project->overlays,
                static_cast<double>(ctx.state.currentTick),
                videoMin,
                videoMax,
                camera
            );
            drawList->PopClipRect();
        }
        if (mThirdsVisible) {
            // Rule of thirds: the frame cut in three each way, where the eye looks for the subject.
            float const thickness = std::max(1.0f, metrics::scale());
            for (int line = 1; line <= 2; ++line) {
                float const x = std::round(videoMin.x + videoSize.x * static_cast<float>(line) / 3.0f);
                float const y = std::round(videoMin.y + videoSize.y * static_cast<float>(line) / 3.0f);
                drawList->AddLine({x, videoMin.y}, {x, videoMax.y}, IM_COL32(0, 0, 0, 0x50), thickness + 2.0f);
                drawList->AddLine({videoMin.x, y}, {videoMax.x, y}, IM_COL32(0, 0, 0, 0x50), thickness + 2.0f);
                drawList->AddLine({x, videoMin.y}, {x, videoMax.y}, theme::kThirdsGuide, thickness);
                drawList->AddLine({videoMin.x, y}, {videoMax.x, y}, theme::kThirdsGuide, thickness);
            }
        }
        mCameraPath.draw(ctx, mImageRect, {videoMin, videoMax}, drawList);
    } else {
        mCameraPath.clear();
    }
    // Neutral 1px frame: the accent blue is reserved for selection state elsewhere in the editor.
    drawList->AddRect(videoMin, videoMax, theme::kBorder);
    drawList->PopClipRect();

    ImGui::SetCursorScreenPos(shownMin);
    ImGui::InvisibleButton(
        "##viewport-video",
        {std::max(1.0f, shownMax.x - shownMin.x), std::max(1.0f, shownMax.y - shownMin.y)},
        ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle
    );
    // Left click hands the mouse to the game; right click picks whatever entity is under the cursor.
    if (ctx.state.replayVisible && mGameTexture && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        mPickedEntity = pickEntityAt(ctx, ImGui::GetMousePos());
        ImGui::OpenPopup("##viewport-entity-menu");
    }
    // Middle-drag pans a zoomed picture; the wheel anywhere over the viewer zooms about the cursor (while flying the
    // wheel never reaches here: it sets the fly speed).
    ImGuiIO const& io = ImGui::GetIO();
    if (ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        mPan.x += io.MouseDelta.x;
        mPan.y += io.MouseDelta.y;
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
    }
    if (io.MouseWheel != 0.0f && ImGui::IsWindowHovered()
        && ImGui::IsMouseHoveringRect(sceneMin, sceneMax)) {
        zoomAt(mZoom * std::pow(kWheelZoomStep, io.MouseWheel), io.MousePos);
    }
    drawEntityPickMenu(ctx);

    if (mInfoOverlayVisible) drawInfoOverlay(ctx, shownMin, drawList);
    input::drawFlySpeedIndicator(drawList, shownMin, shownMax);

    ImGui::SetCursorScreenPos({sceneMin.x, sceneMax.y});
    drawPlayerBar(ctx, {sceneMin.x, sceneMax.y}, sceneSize.x, barHeight);
}

float ViewportPanel::chromeHeight() { return metrics::toolbarRow() * 2.0f; }

void ViewportPanel::resetZoom() {
    mZoom = 1.0f;
    mPan  = {};
}

void ViewportPanel::zoomAt(float zoom, ImVec2 const& anchor) {
    zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    ImVec2 const sceneCentre(
        (mSceneRect.min.x + mSceneRect.max.x) * 0.5f,
        (mSceneRect.min.y + mSceneRect.max.y) * 0.5f
    );
    // The anchor's offset from the frame's centre grows with the zoom; the centre moves to keep the anchor still.
    float const  ratio = zoom / mZoom;
    ImVec2 const centre(sceneCentre.x + mPan.x, sceneCentre.y + mPan.y);
    mPan  = {
        anchor.x - (anchor.x - centre.x) * ratio - sceneCentre.x,
        anchor.y - (anchor.y - centre.y) * ratio - sceneCentre.y,
    };
    mZoom = zoom;
}

int ViewportPanel::zoomPercent() const { return static_cast<int>(std::lround(mZoom * mFitPixelScale * 100.0f)); }

void ViewportPanel::drawPlayerBar(PanelContext const& ctx, ImVec2 const& origin, float width, float height) {
    auto const& state    = ctx.state;
    ImDrawList* drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(origin, {origin.x + width, origin.y + height}, theme::kBgHeader);
    drawList->AddLine(origin, {origin.x + width, origin.y}, theme::kBorder);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::BeginChild("##ViewportPlayerBar", {width, height}, false, ImGuiWindowFlags_NoScrollbar);
    float const  unit   = metrics::iconButton();
    float const  gutter = metrics::gutter();
    float const  rowY   = std::max(0.0f, (height - unit) * 0.5f);
    ImVec2 const barMin = ImGui::GetCursorScreenPos();

    // The time and play button only in full screen: otherwise the timeline's transport right below has them.
    bool const  fullscreen = ctx.commands.isViewportFullscreen();
    float       timeEnd    = 0.0f;
    if (fullscreen) {
        std::string const current      = widgets::formatTick(state.currentTick);
        std::string const total        = " / " + widgets::formatTick(state.totalTicks);
        float const       textY        = widgets::textYForCentre(barMin.y + rowY + unit * 0.5f, current.c_str());
        float const       currentWidth = ImGui::CalcTextSize(current.c_str()).x;
        drawList->AddText({barMin.x + gutter, textY}, theme::kText, current.c_str());
        drawList->AddText({barMin.x + gutter + currentWidth, textY}, theme::kTextDim, total.c_str());
        timeEnd = gutter + currentWidth + ImGui::CalcTextSize(total.c_str()).x;
    }

    // Full, zoom, Ratio and full screen, right-aligned; measured first so play can centre between them and the time.
    char zoomText[16]{};
    std::snprintf(zoomText, sizeof(zoomText), "%d%%", zoomPercent());
    std::string const fitLabel   = "playback.refactorEditor.viewport.fit"_tr();
    std::string const ratioLabel = "playback.refactorEditor.viewport.ratio"_tr();
    float const       fitWidth   = ImGui::CalcTextSize(fitLabel.c_str()).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    float const       groupWidth = fitWidth + gutter + widgets::dropdownChipWidth(zoomText, ICON_SEARCH) + gutter
                           + widgets::dropdownChipWidth(ratioLabel.c_str()) + gutter + unit;
    float const groupX   = std::max(timeEnd + gutter * 2.0f + (fullscreen ? unit : 0.0f), width - gutter - groupWidth);
    float const playMinX = timeEnd + gutter;
    float const playX    = std::clamp((width - unit) * 0.5f, playMinX, std::max(playMinX, groupX - gutter - unit));

    using widgets::VectorIcon;
    if (fullscreen) {
        ImGui::SetCursorPos({playX, rowY});
        if (widgets::vectorIconButton(
                "##player-play",
                state.paused ? VectorIcon::Play : VectorIcon::Pause,
                (state.paused ? "playback.refactorEditor.timeline.play"_tr()
                              : "playback.refactorEditor.timeline.pause"_tr())
                    .c_str()
            )) {
            ctx.submitAction({EditorActionType::TogglePause});
        }
    }

    ImGui::SetCursorPos({groupX, rowY});
    if (ImGui::Button((fitLabel + "##player-fit").c_str(), {fitWidth, unit})) resetZoom();
    widgets::itemTooltip("playback.refactorEditor.viewport.fitTooltip"_tr().c_str());

    ImGui::SameLine(0.0f, gutter);
    if (widgets::dropdownChip(
            "##player-zoom",
            zoomText,
            "playback.refactorEditor.viewport.zoomTooltip"_tr().c_str(),
            true,
            ICON_SEARCH
        )) {
        widgets::openAnchoredPopup("##player-zoom-menu");
    }
    if (widgets::beginAnchoredPopup("##player-zoom-menu", unit * 4.0f)) {
        ImGui::TextDisabled("%s", "playback.refactorEditor.viewport.zoomLevel"_tr(zoomPercent()).c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("playback.refactorEditor.viewport.zoomFit"_tr().c_str(), nullptr, mZoom == 1.0f)) {
            resetZoom();
        }
        ImVec2 const centre(
            (mSceneRect.min.x + mSceneRect.max.x) * 0.5f,
            (mSceneRect.min.y + mSceneRect.max.y) * 0.5f
        );
        for (int const percent : kZoomPresets) {
            char label[16]{};
            std::snprintf(label, sizeof(label), "%d%%", percent);
            bool const enabled = mFitPixelScale > 0.0f;
            if (ImGui::MenuItem(label, nullptr, mZoom != 1.0f && zoomPercent() == percent, enabled)) {
                zoomAt(static_cast<float>(percent) / 100.0f / mFitPixelScale, centre);
            }
        }
        widgets::endAnchoredPopup();
    }

    ImGui::SameLine(0.0f, gutter);
    char aspectText[32]{};
    if (char const* label = aspectLabel(mVideoAspectRatio)) std::snprintf(aspectText, sizeof(aspectText), "%s", label);
    else std::snprintf(aspectText, sizeof(aspectText), "%.2f:1", mVideoAspectRatio);
    std::string const ratioTooltip = "playback.refactorEditor.viewport.aspectTooltip"_tr() + ": " + aspectText;
    if (widgets::dropdownChip("##player-ratio", ratioLabel.c_str(), ratioTooltip.c_str())) {
        widgets::openAnchoredPopup("##player-ratio-menu");
    }
    if (widgets::beginAnchoredPopup("##player-ratio-menu")) {
        for (auto const& preset : kAspectPresets) {
            bool const current = std::abs(preset.ratio - mVideoAspectRatio) < 0.01f;
            // Routed through the editor so the choice reaches the persisted layout preferences.
            if (ImGui::MenuItem(preset.label, nullptr, current)) ctx.commands.setVideoAspectRatio(preset.ratio);
        }
        widgets::endAnchoredPopup();
    }

    ImGui::SameLine(0.0f, gutter);
    std::string const fullscreenTooltip =
        fullscreen ? "playback.refactorEditor.viewport.exitFullscreen"_tr()
                   : "playback.refactorEditor.viewport.fullscreen"_tr() + " ("
                         + input::KeyMap::displayString(input::EditorKeybind::ToggleViewportFullscreen) + ")";
    if (widgets::vectorIconButton(
            "##player-fullscreen",
            fullscreen ? VectorIcon::Restore : VectorIcon::Maximize,
            fullscreenTooltip.c_str(),
            fullscreen
        )) {
        ctx.commands.toggleViewportFullscreen();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void ViewportPanel::drawToolbar(PanelContext const& ctx) {
    auto const&  state    = ctx.state;
    auto const   project  = state.project;
    float const  height   = metrics::toolbarRow();
    ImVec2 const origin   = ImGui::GetCursorScreenPos();
    float const  width    = ImGui::GetContentRegionAvail().x;
    ImDrawList*  drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(origin, {origin.x + width, origin.y + height}, theme::kBgHeader);
    drawList->AddLine({origin.x, origin.y + height}, {origin.x + width, origin.y + height}, theme::kBorder);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::BeginChild("##ViewportToolbar", {width, height}, false, ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPos({metrics::gutter(), (height - metrics::iconButton()) * 0.5f});

    auto const* selectedCamera = ctx.selection.getAs<state::editing::model::SelectedCamera>();
    bool const  following        = state.followingRecordedPlayer;
    bool        openPlayerPicker = false;
    ImVec2      playerAnchorMin{};
    ImVec2      playerAnchorMax{};
    // The track that owns the playhead names the view, as on the timeline; follow and free camera fill the gaps.
    state::editing::model::CameraEntity const* activeCamera = nullptr;
    if (project && !state.activeCameraId.empty()) {
        auto const camera =
            std::ranges::find(project->cameras, state.activeCameraId, &state::editing::model::CameraEntity::id);
        if (camera != project->cameras.end()) activeCamera = &*camera;
    }
    std::string cameraLabel = "playback.refactorEditor.viewport.freeCamera"_tr();
    char const* cameraIcon  = nullptr;
    if (activeCamera) {
        cameraLabel = activeCamera->name;
        cameraIcon  = activeCamera->kind == state::editing::model::CameraTrackKind::Keyframe ? ICON_CAMERA : ICON_USER;
    } else if (following) {
        auto const subject = playerSubjectLabel(state.replayPlayers, state.replaySubjectChoice);
        cameraLabel        = state.followThirdPerson ? "playback.refactorEditor.viewport.followSubjectThird"_tr(subject)
                                                     : "playback.refactorEditor.viewport.followSubject"_tr(subject);
    } else if (project && selectedCamera) {
        auto const camera =
            std::ranges::find(project->cameras, selectedCamera->cameraId, &state::editing::model::CameraEntity::id);
        if (camera != project->cameras.end()) {
            cameraLabel = camera->name;
            cameraIcon  = ICON_CAMERA;
        }
    }
    if (widgets::dropdownChip(
            "viewport-camera",
            cameraLabel.c_str(),
            "playback.refactorEditor.viewport.cameraTooltip"_tr().c_str(),
            project != nullptr,
            cameraIcon
        )) {
        widgets::openAnchoredPopup("##viewport-camera-menu");
    }
    playerAnchorMin = ImGui::GetItemRectMin();
    playerAnchorMax = ImGui::GetItemRectMax();
    if (widgets::beginAnchoredPopup("##viewport-camera-menu")) {
        if (ImGui::MenuItem(
                "playback.refactorEditor.viewport.freeCamera"_tr().c_str(),
                nullptr,
                !selectedCamera && !following
            )) {
            ctx.selection.clear();
            ctx.submitAction({EditorActionType::ClearPreviewCamera});
        }
        if (project && !project->cameras.empty()) ImGui::Separator();
        if (project) {
            // Person tracks have no pose of their own to preview; they play from the timeline.
            for (auto const& camera : project->cameras) {
                if (camera.kind != state::editing::model::CameraTrackKind::Keyframe) continue;
                bool const current = !following && selectedCamera && selectedCamera->cameraId == camera.id;
                if (ImGui::MenuItem(camera.name.c_str(), nullptr, current)) {
                    ctx.selection.select(state::editing::model::SelectedCamera{camera.id});
                    EditorAction action{EditorActionType::SetPreviewCamera};
                    action.id = camera.id;
                    ctx.submitAction(std::move(action));
                }
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem(
                "playback.refactorEditor.viewport.teleportToPlayer"_tr().c_str(),
                nullptr,
                false,
                state.replayVisible
            )) {
            ctx.submitAction({EditorActionType::TeleportToRecordedPlayer});
        }
        if (ImGui::MenuItem(
                "playback.refactorEditor.viewport.firstPerson"_tr().c_str(),
                nullptr,
                following && !replay::ReplaySession::parseEntityChoice(state.replaySubjectChoice),
                state.replayVisible
            )) {
            ImGui::CloseCurrentPopup();
            openPlayerPicker = true;
        }
        // Any living mob, nearest first. Players stay in the picker above.
        auto const entities  = replay::ReplaySession::getInstance().replayEntities();
        bool const hasEntity = std::ranges::any_of(entities, [](auto const& entity) { return !entity.player; });
        if (ImGui::BeginMenu(
                "playback.refactorEditor.viewport.nearbyEntities"_tr().c_str(),
                state.replayVisible && hasEntity
            )) {
            size_t shown = 0;
            for (auto const& entity : entities) {
                if (entity.player) continue;
                if (shown++ >= kNearbyEntityLimit) break;
                bool const        selected = following && state.replaySubjectChoice == entity.choice;
                std::string const label    = entity.label + "##" + entity.choice;
                if (ImGui::MenuItem(label.c_str(), nullptr, selected)) {
                    EditorAction action{EditorActionType::SetFollowRecordedPlayer};
                    action.value = !selected;
                    action.id    = entity.choice;
                    ctx.submitAction(std::move(action));
                }
            }
            ImGui::EndMenu();
        }
        widgets::endAnchoredPopup();
    }
    if (openPlayerPicker) widgets::openAnchoredPopup("##viewport-player-picker", playerAnchorMin, playerAnchorMax);
    PlayerPickerResult playerPick;
    if (drawPlayerPicker(
            "##viewport-player-picker",
            PlayerPickerMode::Follow,
            state.replayPlayers,
            state.replaySubjectChoice,
            following,
            playerPick
        )) {
        EditorAction action{EditorActionType::SetFollowRecordedPlayer};
        if (playerPick.stop) action.value = false;
        else {
            action.value = true;
            action.id    = std::move(playerPick.uuid);
        }
        ctx.submitAction(std::move(action));
    }

    ImGui::SameLine(0.0f, metrics::gutter() * 2.0f);
    ImGui::SetCursorPosY((height - ImGui::GetFrameHeight()) * 0.5f);
    ImGui::Checkbox(
        ("playback.refactorEditor.viewport.autoPreview"_tr() + "##viewport-auto-preview").c_str(),
        &mAutoPreview
    );
    widgets::itemTooltip("playback.refactorEditor.viewport.autoPreviewTooltip"_tr().c_str());

    // View shading sits at the right edge as in a 3D package: three modes and the Rendered shader pack under the arrow.
    float const unit      = metrics::iconButton();
    float const shadingAt = width - metrics::gutter() - unit * 3.0f - metrics::gutter() * 2.0f - unit * 4.0f;
    ImGui::SameLine(std::max(0.0f, shadingAt), 0.0f);
    ImGui::SetCursorPosY((height - unit) * 0.5f);
    {
        using widgets::VectorIcon;
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0.0f, 0.0f});
        auto const shading = ctx.commands.viewShading();
        auto const mode    = [&](char const* id, ViewShading value, VectorIcon icon, char const* tooltip) {
            if (widgets::vectorIconButton(id, icon, tooltip, shading == value)) ctx.commands.setViewShading(value);
            ImGui::SameLine();
        };
        mode("##shading-flat",
             ViewShading::Flat,
             VectorIcon::ShadingFlat,
             "playback.refactorEditor.viewport.shadingFlat"_tr().c_str());
        mode("##shading-lit",
             ViewShading::Lit,
             VectorIcon::ShadingLit,
             "playback.refactorEditor.viewport.shadingLit"_tr().c_str());
        mode("##shading-rendered",
             ViewShading::Rendered,
             VectorIcon::ShadingRendered,
             "playback.refactorEditor.viewport.shadingRendered"_tr().c_str());
        if (widgets::iconToggle(
                "viewport-shader",
                ICON_CHEVRON_DOWN,
                "playback.refactorEditor.viewport.shaderMenu"_tr().c_str(),
                false
            )) {
            widgets::openAnchoredPopup("##viewport-shader-menu");
        }
        ImGui::PopStyleVar();
    }
    if (widgets::beginAnchoredPopup("##viewport-shader-menu", unit * 6.0f)) {
        auto const& packs   = ctx.commands.shaderPacks();
        auto const& current = ctx.commands.renderShaderPack();
        ImGui::TextDisabled("%s", "playback.refactorEditor.viewport.shaderMenu"_tr().c_str());
        ImGui::Separator();
        if (ImGui::MenuItem("playback.refactorEditor.viewport.shaderVanilla"_tr().c_str(), nullptr, current.empty())) {
            ctx.commands.setRenderShaderPack({});
        }
        for (auto const& pack : packs) {
            if (ImGui::MenuItem(pack.c_str(), nullptr, pack == current)) ctx.commands.setRenderShaderPack(pack);
        }
        if (packs.empty()) ImGui::TextDisabled("%s", "playback.refactorEditor.viewport.shaderNoPacks"_tr().c_str());
        widgets::endAnchoredPopup();
    }

    // The camera-path toggle stays in the View menu.
    ImGui::SameLine(0.0f, metrics::gutter() * 2.0f);
    ImGui::SetCursorPosY((height - unit) * 0.5f);
    if (widgets::iconToggle(
            "viewport-thirds",
            ICON_THIRDS,
            "playback.refactorEditor.viewport.thirdsGrid"_tr().c_str(),
            mThirdsVisible
        )) {
        mThirdsVisible = !mThirdsVisible;
    }
    ImGui::SameLine(0.0f, 0.0f);
    if (widgets::iconButton(
            "viewport-still",
            ICON_STILL,
            "playback.refactorEditor.viewport.exportStill"_tr().c_str(),
            state.capabilities.videoExport && !exporting::isExportActive(state.exportStatus.state) && state.totalTicks > 0
        )) {
        ctx.commands.exportStillFrame();
    }
    ImGui::SameLine(0.0f, 0.0f);
    if (widgets::iconToggle(
            "viewport-info",
            ICON_INFO,
            "playback.refactorEditor.viewport.infoOverlay"_tr().c_str(),
            mInfoOverlayVisible
        )) {
        mInfoOverlayVisible = !mInfoOverlayVisible;
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void ViewportPanel::drawInfoOverlay(PanelContext const& ctx, ImVec2 const& videoMin, ImDrawList* drawList) const {
    auto const& timeline = ctx.state.cameraTimeline;
    if (!timeline) return;

    auto const*                     selectedCamera = ctx.selection.getAs<state::editing::model::SelectedCamera>();
    visuals::ReplaySampleTime const time{std::max(0, ctx.state.currentTick), 1};
    auto const                      sample =
        selectedCamera ? timeline->sampleCameraById(selectedCamera->cameraId, time) : timeline->sample(time);
    if (!sample) return;

    auto const& pose = sample->state;
    char        position[64]{};
    char        rotation[64]{};
    char        lens[64]{};
    std::snprintf(
        position,
        sizeof(position),
        "%s  %.2f, %.2f, %.2f",
        "playback.refactorEditor.viewport.position"_tr().c_str(),
        pose.x,
        pose.y,
        pose.z
    );
    std::snprintf(
        rotation,
        sizeof(rotation),
        "%s  %.2f / %.2f",
        "playback.refactorEditor.viewport.rotation"_tr().c_str(),
        pose.yaw,
        pose.pitch
    );
    std::snprintf(lens, sizeof(lens), "FOV %.1f    Tick %d", pose.fov, ctx.state.currentTick);

    float const pad   = metrics::gutter();
    float const lineY = ImGui::GetFontSize() + 2.0f;
    float const widest =
        std::max({ImGui::CalcTextSize(position).x, ImGui::CalcTextSize(rotation).x, ImGui::CalcTextSize(lens).x});
    ImVec2 const boxMin{videoMin.x + pad * 1.5f, videoMin.y + pad * 1.5f};
    ImVec2 const boxMax{boxMin.x + widest + pad * 2.0f, boxMin.y + lineY * 3.0f + pad * 1.5f};
    drawList->AddRectFilled(boxMin, boxMax, theme::kOverlayBg, theme::kFrameRounding);
    drawList->AddRect(boxMin, boxMax, theme::kBorder, theme::kFrameRounding);
    drawList->AddText({boxMin.x + pad, boxMin.y + pad * 0.75f}, theme::kText, position);
    drawList->AddText({boxMin.x + pad, boxMin.y + pad * 0.75f + lineY}, theme::kText, rotation);
    drawList->AddText({boxMin.x + pad, boxMin.y + pad * 0.75f + lineY * 2.0f}, theme::kTextDim, lens);
}

void ViewportPanel::setGameTexture(ImTextureID texture) { mGameTexture = texture; }

void ViewportPanel::setVideoAspectRatio(float aspectRatio) {
    mVideoAspectRatio = std::max(0.1f, aspectRatio);
    // Blur areas are placed in the frame the viewport shows.
    graphics::setBlurPreviewAspect(mVideoAspectRatio);
}

} // namespace playback::editor::ui
