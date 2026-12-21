#pragma once

#include "playback/editor/ui/PanelContext.h"
#include "playback/editor/ui/components/CameraPathOverlay.h"
#include "playback/editor/ui/components/OverlayPreview.h"
#include "playback/editor/ui/components/Splitter.h"
#include "playback/replay/ReplaySession.h"

#include "imgui.h"

#include <optional>
#include <string>
#include <utility>

namespace playback::editor::ui {

class ViewportPanel {
public:
    void               draw(PanelContext const& ctx);
    void               setGameTexture(ImTextureID texture);
    void               setVideoAspectRatio(float aspectRatio);
    void               clearCameraPath() { mCameraPath.clear(); }
    // Back to the whole picture fitted in the viewer.
    void               resetZoom();
    // The part of the picture on screen (all of it unless zoomed past the viewer): a left click there flies the
    // camera.
    [[nodiscard]] Rect        videoRect() const { return mVideoRect; }
    [[nodiscard]] ImTextureID gameTexture() const { return mGameTexture; }
    // The frame aspect the last draw asked the game to render a band at (wider than the window), and forgets it, so a
    // viewport not drawn since asks for nothing.
    [[nodiscard]] std::optional<float> takeFrameAspectRequest() {
        return std::exchange(mFrameAspectRequest, std::nullopt);
    }

    [[nodiscard]] bool isInfoOverlayVisible() const { return mInfoOverlayVisible; }
    void               setInfoOverlayVisible(bool visible) { mInfoOverlayVisible = visible; }
    [[nodiscard]] bool isAutoPreviewEnabled() const { return mAutoPreview; }
    void               setAutoPreviewEnabled(bool enabled) { mAutoPreview = enabled; }
    // The panel's height that is not picture outside full screen: the toolbar over it and the player bar under it.
    [[nodiscard]] static float chromeHeight();

private:
    void drawToolbar(PanelContext const& ctx);
    // The player bar under the picture: time and play on the left, Full, zoom, Ratio and full screen on the right.
    void drawPlayerBar(PanelContext const& ctx, ImVec2 const& origin, float width, float height);
    void drawInfoOverlay(PanelContext const& ctx, ImVec2 const& videoMin, ImDrawList* drawList) const;
    // Nearest entity whose projected box covers the mouse in the last rendered view.
    [[nodiscard]] std::optional<replay::ReplaySession::ReplayEntityInfo>
         pickEntityAt(PanelContext const& ctx, ImVec2 const& mouse) const;
    void drawEntityPickMenu(PanelContext const& ctx);
    // Zooms to `zoom` (1 fits the picture in the viewer) keeping the picture point under `anchor` where it is.
    void zoomAt(float zoom, ImVec2 const& anchor);
    // The zoom as a percentage of the game's own pixels: 100% shows one game pixel per screen pixel.
    [[nodiscard]] int zoomPercent() const;

    ImTextureID       mGameTexture{};
    float             mVideoAspectRatio{16.0f / 9.0f};
    Rect              mVideoRect{};
    // Where the camera's view lands: the whole window frame at the video frame's height, which the video frame crops,
    // or the video frame itself while the game renders the frame's band. Zoomed with the frame.
    Rect              mImageRect{};
    std::optional<float> mFrameAspectRequest;
    CameraPathOverlay mCameraPath;
    bool              mInfoOverlayVisible{true};
    bool              mAutoPreview{true};
    // Rule-of-thirds guide over the picture; a viewing aid only, never exported.
    bool              mThirdsVisible{};
    OverlayPreview    mOverlayPreview;
    // Entity under the cursor when the viewport was right-clicked; the menu acts on it.
    std::optional<replay::ReplaySession::ReplayEntityInfo> mPickedEntity;
    // View-only zoom, never exported or saved: the frame's scale over the fitted one, and its centre's offset from the
    // viewer's centre in screen units. The viewer's rectangle and the fitted frame's screen pixels per game pixel are
    // kept from the last draw for zooming from the bar.
    float  mZoom{1.0f};
    ImVec2 mPan{};
    Rect   mSceneRect{};
    float  mFitPixelScale{};
};

} // namespace playback::editor::ui
