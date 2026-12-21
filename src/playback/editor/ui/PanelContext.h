#pragma once

#include "playback/editor/graphics/CameraRenderHooks.h"
#include "playback/editor/graphics/ReplayUILayout.h"
#include "playback/editor/ui/EditorLayout.h"
#include "playback/editor/ui/ViewShading.h"
#include "playback/integration/ShaderPack.h"
#include "playback/state/EditorAction.h"
#include "playback/state/EditorState.h"
#include "playback/state/editing/models/SelectionModel.h"
#include "playback/visuals/ReplayHudVisibility.h"

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace playback::editor::ui {

using SubmitAction = std::function<void(playback::state::EditorAction)>;

// Editor-level behaviour a panel may invoke, kept behind an interface so panels need no singleton.
class EditorCommands {
public:
    virtual ~EditorCommands() = default;

    virtual void               seekTo(int tick)             = 0;
    virtual void               seekRelative(int tickDelta)  = 0;
    // The viewport alone fills the editor window: menu bar, inspector, timeline and status bar hidden.
    virtual void               toggleViewportFullscreen()   = 0;
    [[nodiscard]] virtual bool isViewportFullscreen() const = 0;
    virtual void               toggleCameraPath()           = 0;
    [[nodiscard]] virtual bool isCameraPathVisible() const  = 0;
    virtual bool               deleteSelection()            = 0;
    virtual bool               addKeyframeAtPlayhead()      = 0;
    virtual bool               selectAllKeyframes()         = 0;
    virtual bool               copySelection()              = 0;
    virtual bool               pasteAtPlayhead()            = 0;
    virtual bool               addMarkerAtPlayhead()        = 0;
    // A pose keyframe for the entity (a player UUID or "entity:" choice) at the playhead, then selected.
    virtual void addPoseKeyAtPlayhead(std::string const& subject, std::string const& label) = 0;

    // View preferences the inspector's settings page edits; they live in the panels that consume them.
    [[nodiscard]] virtual bool  isInfoOverlayVisible() const        = 0;
    virtual void                setInfoOverlayVisible(bool visible) = 0;
    [[nodiscard]] virtual bool  isAutoPreviewEnabled() const        = 0;
    virtual void                setAutoPreviewEnabled(bool enabled) = 0;
    [[nodiscard]] virtual bool  isSnapEnabled() const               = 0;
    virtual void                setSnapEnabled(bool enabled)        = 0;
    [[nodiscard]] virtual float videoAspectRatio() const            = 0;
    virtual void                setVideoAspectRatio(float ratio)    = 0;
    virtual void                openExportDialog()                  = 0;
    // Exports the frame under the playhead as one PNG, with the export dialog's folder and quality.
    virtual void exportStillFrame() = 0;
    // Shows the selected camera-switch segment in the inspector with its subject search focused.

    // The export range is owned by the export dialog but drawn on the timeline as in/out markers.
    [[nodiscard]] virtual int exportStartTick() const      = 0;
    [[nodiscard]] virtual int exportEndTick() const        = 0;
    virtual void              setExportStartTick(int tick) = 0;
    virtual void              setExportEndTick(int tick)   = 0;

    [[nodiscard]] virtual UiScaleTier uiScaleTier() const              = 0;
    virtual void                      setUiScaleTier(UiScaleTier tier) = 0;

    // Where the panels sit and how big they are. A panel's grip hands the panel over with `beginPanelMove`; the editor
    // then shows where it can dock and docks it where the mouse is let go.
    [[nodiscard]] virtual layout::Settings const& layoutSettings() const                          = 0;
    virtual void                                  setLayoutSettings(layout::Settings layout)      = 0;
    virtual void                                  resetLayout()                                   = 0;
    virtual void                                  beginPanelMove(layout::MovablePanel panel)      = 0;
    [[nodiscard]] virtual bool                    isPanelMoving(layout::MovablePanel panel) const = 0;
    // Resize bands pull onto the default sizes and the size where the picture fills the viewport.
    [[nodiscard]] virtual bool isLayoutSnapEnabled() const        = 0;
    virtual void               setLayoutSnapEnabled(bool enabled) = 0;

    // What the replay shows and plays; the HUD choices carry over to an export, the audio ones are preview-only.
    [[nodiscard]] virtual bool  isHudElementShown(visuals::HudElement element) const        = 0;
    virtual void                setHudElementShown(visuals::HudElement element, bool shown) = 0;
    [[nodiscard]] virtual bool  isRecorderNameTagShown() const                              = 0;
    virtual void                setRecorderNameTagShown(bool shown)                         = 0;
    [[nodiscard]] virtual bool  isPreviewAudioMuted() const                                 = 0;
    virtual void                setPreviewAudioMuted(bool muted)                            = 0;
    [[nodiscard]] virtual float previewAudioVolume() const                                  = 0;
    // `commit` is false while a slider is still being dragged: the change is heard at once but saved on release.
    virtual void               setPreviewAudioVolume(float volume, bool commit) = 0;
    [[nodiscard]] virtual bool isPreviewSilentWhilePaused() const               = 0;
    virtual void               setPreviewSilentWhilePaused(bool silent)         = 0;

    // How the viewport draws the replay, and the shader pack Rendered shows and every export renders with (empty:
    // vanilla). The packs are Arke's; the list is empty when Arke is not installed.
    [[nodiscard]] virtual ViewShading                     viewShading() const                   = 0;
    virtual void                                          setViewShading(ViewShading shading)   = 0;
    [[nodiscard]] virtual std::string const&              renderShaderPack() const              = 0;
    virtual void                                          setRenderShaderPack(std::string pack) = 0;
    [[nodiscard]] virtual std::vector<std::string> const& shaderPacks() const                   = 0;
    // The Rendered pack's options and the user's own values for them (from Arke's settings window); null when Arke
    // or the pack cannot be read.
    [[nodiscard]] virtual integration::ShaderPackInfo const*        renderShaderPackInfo() const = 0;
    [[nodiscard]] virtual std::map<std::string, std::string> const& userShaderOptions() const    = 0;
};

// Everything a panel needs for one frame, so panels stay callable without the editor singleton.
struct PanelContext {
    playback::state::EditorState const&             state;
    state::editing::model::SelectionModel&          selection;
    SubmitAction const&                             submit;
    EditorCommands&                                 commands;
    std::optional<graphics::RenderCameraProjection> cameraProjection;

    void submitAction(playback::state::EditorAction action) const {
        if (submit) submit(std::move(action));
    }

    [[nodiscard]] state::editing::model::EditorStateExt const* project() const { return state.project.get(); }
};

} // namespace playback::editor::ui
