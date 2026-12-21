#include "DetailsPanel.h"

#include "playback/editor/ui/EditorTheme.h"
#include "playback/editor/ui/components/EasingCurveEditor.h"
#include "playback/editor/ui/components/EasingPresetPicker.h"
#include "playback/editor/ui/components/KeyframeControls.h"
#include "playback/editor/ui/components/OverlayEditing.h"
#include "playback/editor/ui/components/PanelGrip.h"
#include "playback/editor/ui/components/PlayerPicker.h"
#include "playback/editor/ui/components/StandInDraft.h"
#include "playback/editor/ui/components/PropertyControls.h"
#include "playback/editor/ui/components/Widgets.h"
#include "playback/editor/ui/iconfont.h"
#include "playback/exporting/ExportPlanCompiler.h"
#include "playback/integration/OptiPistonBridge.h"
#include "playback/keyframe/ClientCameraCapture.h"
#include "playback/replay/ReplaySession.h"
#include "playback/state/editing/models/CameraLens.h"
#include "playback/utils/PathUtils.h"

#include "ll/api/i18n/I18n.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <utility>
#include <filesystem>
#include <fstream>
#include <map>
#include <string_view>
#include <vector>

namespace playback::editor::ui {
using namespace playback::state;

using namespace ll::i18n_literals;

namespace {

template <typename T>
T const* findById(std::vector<T> const& values, std::string const& id) {
    auto const it = std::find_if(values.begin(), values.end(), [&id](T const& value) { return value.id == id; });
    return it == values.end() ? nullptr : &*it;
}

using widgets::formatTick;

std::string interpolationName(state::editing::model::CameraInterpolationType interpolation) {
    using Interpolation = state::editing::model::CameraInterpolationType;
    switch (interpolation) {
    case Interpolation::Linear:
        return "playback.refactorEditor.details.interpolationType.linear"_tr();
    case Interpolation::EaseIn:
        return "playback.refactorEditor.details.interpolationType.easeIn"_tr();
    case Interpolation::EaseOut:
        return "playback.refactorEditor.details.interpolationType.easeOut"_tr();
    case Interpolation::EaseInOut:
        return "playback.refactorEditor.details.interpolationType.easeInOut"_tr();
    case Interpolation::Hold:
        return "playback.refactorEditor.details.interpolationType.hold"_tr();
    case Interpolation::Hermite:
        return "playback.refactorEditor.details.interpolationType.hermite"_tr();
    case Interpolation::CubicBezier:
        return "playback.refactorEditor.details.interpolationType.cubicBezier"_tr();
    case Interpolation::Smooth:
    default:
        return "playback.refactorEditor.details.interpolationType.smooth"_tr();
    }
}

// The key's easing preset: only a CubicBezier key whose control points match one has it.
std::optional<std::size_t> keyEasingPreset(state::editing::model::CameraKeyframe const& key) {
    if (key.interpolationType != state::editing::model::CameraInterpolationType::CubicBezier) return std::nullopt;
    return state::editing::model::findEasingPreset(key.bezierCtrl1, key.bezierCtrl2);
}

std::string easingPresetPreview(state::editing::model::CameraKeyframe const& key) {
    if (key.interpolationType != state::editing::model::CameraInterpolationType::CubicBezier) {
        return "playback.refactorEditor.details.easingPresetNone"_tr();
    }
    if (auto const preset = keyEasingPreset(key))
        return easingPresetName(state::editing::model::EasingPresets[*preset]);
    return "playback.refactorEditor.details.easingPresetCustom"_tr();
}

// The keys' easing as picked in the combo: a preset is a Cubic Bezier curve; None goes back to Smooth, the default.
state::EditorAction easingAction(std::vector<state::editing::model::KeyframeRef> refs, EasingPick const& pick) {
    using state::editing::model::CameraInterpolationType;
    state::EditorAction action{state::EditorActionType::SetKeyframesInterpolation};
    action.keyframeRefs = std::move(refs);
    if (pick.preset) {
        action.kind           = static_cast<int>(CameraInterpolationType::CubicBezier);
        action.bezierControls = std::array{pick.preset->control1, pick.preset->control2};
    } else {
        action.kind = static_cast<int>(CameraInterpolationType::Smooth);
    }
    return action;
}

std::string categoryName(state::editing::model::SubActorCategory category) {
    using Category = state::editing::model::SubActorCategory;
    switch (category) {
    case Category::Players:
        return "playback.refactorEditor.details.categoryName.players"_tr();
    case Category::Creatures:
        return "playback.refactorEditor.details.categoryName.creatures"_tr();
    case Category::Entities:
        return "playback.refactorEditor.details.categoryName.entities"_tr();
    case Category::Default:
    default:
        return "playback.refactorEditor.details.categoryName.default"_tr();
    }
}

bool vectorInput(
    char const* id,
    float (&values)[3],
    std::array<char const*, 3> const& labels,
    std::array<ImVec4, 3> const*      colors,
    char const*                       format
) {
    bool edited = false;
    ImGui::PushID(id);
    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {3.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {4.0f, 3.0f});
    if (ImGui::BeginTable("##axes", 3, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_NoPadOuterX)) {
        for (int axis = 0; axis < 3; ++axis) {
            ImGui::TableNextColumn();
            if (colors) ImGui::TextColored((*colors)[axis], "%s", labels[axis]);
            else ImGui::TextDisabled("%s", labels[axis]);
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::PushID(axis);
            edited |= widgets::dragFloatOnRelease("##value", &values[axis], 0.0f, 0.0f, format, 0.02f);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::PopStyleVar(2);
    ImGui::PopID();
    return edited;
}

std::filesystem::path utf8Path(std::string const& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}

// A template name as a Windows file name: characters it cannot hold dropped, no trailing dots or spaces.
std::string templateFileName(std::string_view name) {
    std::string result;
    for (char ch : name) {
        if (static_cast<unsigned char>(ch) < 32 || std::string_view("<>:\"/\\|?*").find(ch) != std::string_view::npos) {
            continue;
        }
        result += ch;
    }
    while (!result.empty() && (result.back() == '.' || result.back() == ' ')) result.pop_back();
    while (!result.empty() && result.front() == ' ') result.erase(result.begin());
    return result;
}

// A shader template: Arke's `<pack>.txt` format, one `NAME=value` per line.
std::map<std::string, std::string> readShaderTemplate(std::filesystem::path const& file) {
    std::map<std::string, std::string> values;
    std::ifstream                      in(file, std::ios::binary);
    std::string                        line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto const eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        values.insert_or_assign(line.substr(0, eq), line.substr(eq + 1));
    }
    return values;
}

} // namespace

void DetailsPanel::draw(PanelContext const& ctx) {
    // A new pick (a camera, layer, keyframe or anything else, from any panel or shortcut) shows its adjustments
    // whatever page was open. The Stand-in page stays up for picks on the Replay layer it marks its In and Out on.
    if (ctx.selection.pickCount() != mSeenPicks) {
        mSeenPicks             = ctx.selection.pickCount();
        bool const replayLayer = ctx.selection.getAs<state::editing::model::SelectedWorldActor>()
                              || ctx.selection.getAs<state::editing::model::SelectedWorldActorSegment>();
        if (ctx.selection.hasSelection() && !(mPage == InspectorPage::StandIn && replayLayer)) {
            mPage = InspectorPage::Adjustment;
        }
    }

    ImVec2 const origin = ImGui::GetCursorScreenPos();
    ImVec2 const avail  = ImGui::GetContentRegionAvail();
    float const  railW  = metrics::rail();
    drawRail(ctx, railW, avail.y);

    ImGui::SetCursorScreenPos({origin.x + railW, origin.y});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {theme::kPanelPadding, theme::kPanelPadding});
    ImGui::BeginChild("##InspectorBody", {std::max(1.0f, avail.x - railW), avail.y}, false);
    // The Stand-in page marks its In and Out on the Replay lane only while it is open.
    if (mPage != mShownPage) {
        auto& draft  = standInDraft();
        draft.active = mPage == InspectorPage::StandIn;
        if (draft.active) {
            // Opening it brings up the Replay layer, with a few seconds from the playhead marked to start from.
            ctx.selection.select(state::editing::model::SelectedWorldActor{});
            int const total = std::max(1, ctx.state.totalTicks);
            if (draft.in < 0 || draft.out <= draft.in || draft.out > total) {
                draft.in  = std::clamp(ctx.state.currentTick, 0, total - 1);
                draft.out = std::min(total, draft.in + 100);
            }
        }
        mShownPage = mPage;
    }
    if (!ctx.state.project) {
        widgets::noActiveProjectPlaceholder();
    } else {
        switch (mPage) {
        case InspectorPage::StandIn:
            drawStandInPage(ctx);
            break;
        case InspectorPage::Adjustment:
            drawAdjustmentPage(ctx);
            break;
        case InspectorPage::Export:
            drawExportPage(ctx);
            break;
        case InspectorPage::Preview:
            drawPreviewPage(ctx);
            break;
        case InspectorPage::Settings:
            drawSettingsPage(ctx);
            break;
        }
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void DetailsPanel::drawRail(PanelContext const& ctx, float width, float height) {
    ImVec2 const origin   = ImGui::GetCursorScreenPos();
    auto*        drawList = ImGui::GetWindowDrawList();
    drawList->AddRectFilled(origin, {origin.x + width, origin.y + height}, theme::kRailBg);
    drawList->AddLine({origin.x + width, origin.y}, {origin.x + width, origin.y + height}, theme::kBorder);

    struct Entry {
        InspectorPage page;
        char const*   icon;
        std::string   tooltip;
        bool          enabled;
    };
    bool const       exportActive = exporting::isExportActive(ctx.state.exportStatus.state);
    std::array const entries{
        Entry{InspectorPage::Adjustment, ICON_PANEL_LEFT, "playback.refactorEditor.inspector.adjustment"_tr(), true},
        Entry{InspectorPage::StandIn,    ICON_STANDIN,    "playback.refactorEditor.standIn.title"_tr(),        true},
        Entry{InspectorPage::Export,     ICON_EXPORT,     "playback.refactorEditor.inspector.export"_tr(),     true},
        Entry{InspectorPage::Preview,    ICON_EYE,        "playback.refactorEditor.inspector.preview"_tr(),    true},
        Entry{InspectorPage::Settings,   ICON_SETTINGS,   "playback.refactorEditor.inspector.settings"_tr(),   true},
    };

    float const button = metrics::iconButton();
    float       y      = origin.y + 4.0f;
    for (auto const& entry : entries) {
        bool const active = mPage == entry.page;
        ImGui::SetCursorScreenPos({origin.x + (width - button) * 0.5f, y});
        ImGui::PushID(static_cast<int>(entry.page));
        if (widgets::iconToggle("rail", entry.icon, entry.tooltip.c_str(), active, entry.enabled)) mPage = entry.page;
        ImGui::PopID();
        if (active) {
            drawList->AddRectFilled({origin.x, y + 3.0f}, {origin.x + 2.0f, y + button - 3.0f}, theme::kRailActive);
        }
        y += button + 2.0f;
    }
    // The grip at the rail's foot moves the inspector to the window's other side.
    float const gripY = std::max(y, origin.y + height - button - 4.0f);
    ImGui::SetCursorScreenPos({origin.x + (width - button) * 0.5f, gripY});
    panelGrip(ctx, layout::MovablePanel::Inspector, "playback.refactorEditor.layout.moveInspector"_tr().c_str());
    (void)exportActive;
}

void DetailsPanel::drawAdjustmentPage(PanelContext const& ctx) {
    auto const  project   = ctx.state.project;
    auto const& selection = ctx.selection;
    std::string subject   = "playback.refactorEditor.details.noSelection"_tr();
    if (selection.getAs<state::editing::model::SelectedWorldActor>()) {
        subject = "playback.refactorEditor.details.worldActor"_tr();
    } else if (selection.getAs<state::editing::model::SelectedWorldActorSegment>()) {
        subject = "playback.refactorEditor.details.worldActorSegment"_tr();
    } else if (selection.getAs<state::editing::model::SelectedSubActor>()) {
        subject = "playback.refactorEditor.details.subActor"_tr();
    } else if (auto const* selectedCamera = selection.getAs<state::editing::model::SelectedCamera>()) {
        auto const* camera = findById(project->cameras, selectedCamera->cameraId);
        subject            = camera ? camera->name : "playback.refactorEditor.details.camera"_tr();
    } else if (selection.keyframeCount() > 1) {
        subject = "playback.refactorEditor.details.keyframesSelected"_tr(selection.keyframeCount());
    } else if (selection.getAs<state::editing::model::SelectedKeyframe>()) {
        subject = "playback.refactorEditor.details.cameraKeyframe"_tr();
    } else if (selection.getAs<state::editing::model::SelectedMarker>()) {
        subject = "playback.refactorEditor.details.marker"_tr();
    } else if (selection.getAs<state::editing::model::SelectedPoseKey>()) {
        subject = "playback.refactorEditor.details.poseKey"_tr();
    } else if (auto layer = LayerInspector::subject(ctx); !layer.empty()) {
        subject = std::move(layer);
    }
    property::beginInspector("playback.refactorEditor.inspector.adjustment"_tr(), subject);

    if (drawWorldActor(ctx)) return;
    if (drawWorldActorSegment(ctx)) return;
    if (drawSubActor(ctx)) return;
    if (drawCamera(ctx)) return;
    if (drawKeyframes(ctx)) return;
    if (drawKeyframe(ctx)) return;
    if (drawMarker(ctx)) return;
    if (drawPoseKey(ctx)) return;
    if (mLayerInspector.draw(ctx)) return;
    drawOverview(ctx);
}

bool DetailsPanel::drawWorldActor(PanelContext const& ctx) {
    auto const  project   = ctx.state.project;
    auto const& selection = ctx.selection;

    if (selection.getAs<state::editing::model::SelectedWorldActor>()) {
        if (property::beginSection("playback.refactorEditor.details.worldActor"_tr().c_str())) {
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.name"_tr(
                    project->worldActor.name.empty() ? "playback.refactorEditor.details.untitled"_tr()
                                                     : project->worldActor.name
                )
                    .c_str()
            );
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.total"_tr(formatTick(project->worldActor.totalTicks)).c_str()
            );
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.segments"_tr(project->worldActor.segments.size()).c_str()
            );
            for (auto const& segment : project->worldActor.segments) {
                if (ImGui::Selectable((formatTick(segment.startTick) + " - " + formatTick(segment.endTick)).c_str())) {
                    ctx.selection.select(state::editing::model::SelectedWorldActorSegment{segment.id});
                }
            }
            property::separator();
            if (property::beginSection("playback.refactorEditor.details.subActors"_tr().c_str())) {
                static constexpr std::array<state::editing::model::SubActorCategory, 4> categories{
                    state::editing::model::SubActorCategory::Default,
                    state::editing::model::SubActorCategory::Players,
                    state::editing::model::SubActorCategory::Creatures,
                    state::editing::model::SubActorCategory::Entities,
                };
                for (auto category : categories) {
                    auto const&  actors = project->worldActor.subActors;
                    size_t const count =
                        static_cast<size_t>(std::count_if(actors.begin(), actors.end(), [category](auto const& actor) {
                            return actor.category == category;
                        }));
                    std::string const header = categoryName(category) + " (" + std::to_string(count) + ")";
                    if (count > 0 && ImGui::CollapsingHeader(header.c_str())) {
                        size_t shown = 0;
                        for (auto const& actor : actors) {
                            if (actor.category != category) continue;
                            if (shown >= 100) {
                                ImGui::TextDisabled(
                                    "%s",
                                    "playback.refactorEditor.details.moreActors"_tr(count - shown).c_str()
                                );
                                break;
                            }
                            ++shown;
                            if (ImGui::Selectable(actor.name.empty() ? actor.id.c_str() : actor.name.c_str())) {
                                ctx.selection.select(state::editing::model::SelectedSubActor{actor.id});
                            }
                        }
                    }
                }
                property::endSection();
            }
            property::endSection();
        }
        return true;
    }
    return false;
}

bool DetailsPanel::drawWorldActorSegment(PanelContext const& ctx) {
    auto const  project   = ctx.state.project;
    auto const& selection = ctx.selection;
    auto const  submit    = [&ctx](EditorAction action) { ctx.submitAction(std::move(action)); };

    if (auto const* selected = selection.getAs<state::editing::model::SelectedWorldActorSegment>()) {
        auto const* segment = findById(project->worldActor.segments, selected->segmentId);
        if (!segment) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.details.worldActorSegmentMissing"_tr().c_str());
            return true;
        }
        bool const onlySegment = project->worldActor.segments.size() <= 1;
        if (property::beginSection("playback.refactorEditor.details.worldActorSegment"_tr().c_str())) {
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.range"_tr(formatTick(segment->startTick), formatTick(segment->endTick))
                    .c_str()
            );
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.duration"_tr(segment->endTick - segment->startTick).c_str()
            );
            ImGui::TextUnformatted("playback.refactorEditor.details.sourceTick"_tr(segment->sourceTick).c_str());
            ImGui::BeginDisabled(segment->locked);
            int        startTick  = segment->startTick;
            int        endTick    = segment->endTick;
            auto const startLabel = "playback.refactorEditor.details.start"_tr();
            auto const endLabel   = "playback.refactorEditor.details.end"_tr();
            if (widgets::dragIntOnRelease(startLabel.c_str(), &startTick, 0, project->totalTicks, "%d", 0.25f)) {
                EditorAction action{EditorActionType::TrimWorldActor};
                action.id   = segment->id;
                action.tick = std::clamp(startTick, 0, endTick - 1);
                action.kind = endTick;
                submit(std::move(action));
            }
            if (widgets::dragIntOnRelease(endLabel.c_str(), &endTick, 0, project->totalTicks, "%d", 0.25f)) {
                EditorAction action{EditorActionType::TrimWorldActor};
                action.id   = segment->id;
                action.tick = startTick;
                action.kind = std::clamp(endTick, startTick + 1, project->totalTicks);
                submit(std::move(action));
            }
            if (property::actionButton("playback.refactorEditor.details.splitAtPlayhead"_tr().c_str())) {
                EditorAction action{EditorActionType::SplitWorldActor};
                action.tick = ctx.state.currentTick;
                submit(std::move(action));
            }
            ImGui::BeginDisabled(onlySegment);
            if (property::actionButton("playback.refactorEditor.details.cutSegment"_tr().c_str())) {
                EditorAction action{EditorActionType::DeleteWorldActorSegment};
                action.id = segment->id;
                submit(std::move(action));
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
            if (segment->locked) {
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.segmentLocked"_tr().c_str());
            }
            property::endSection();
        }
        return true;
    }
    return false;
}

bool DetailsPanel::drawSubActor(PanelContext const& ctx) {
    auto const  project   = ctx.state.project;
    auto const& selection = ctx.selection;
    auto const  submit    = [&ctx](EditorAction action) { ctx.submitAction(std::move(action)); };

    if (auto const* selected = selection.getAs<state::editing::model::SelectedSubActor>()) {
        auto const* actor = findById(project->worldActor.subActors, selected->subActorId);
        if (!actor) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.details.subActorMissing"_tr().c_str());
            return true;
        }
        if (property::beginSection("playback.refactorEditor.details.subActor"_tr().c_str())) {
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.name"_tr(actor->name.empty() ? actor->id : actor->name).c_str()
            );
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.category"_tr(categoryName(actor->category)).c_str()
            );
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.positionValue"_tr(
                    actor->position.x,
                    actor->position.y,
                    actor->position.z
                )
                    .c_str()
            );
            ImGui::TextUnformatted(
                "playback.refactorEditor.details.rotationValue"_tr(actor->rotation.x, actor->rotation.y).c_str()
            );
            if (actor->boundCameraIds.empty()) {
                ImGui::TextUnformatted("playback.refactorEditor.details.noBoundCameras"_tr().c_str());
            } else {
                ImGui::TextUnformatted("playback.refactorEditor.details.boundCamerasLabel"_tr().c_str());
                for (auto const& cameraId : actor->boundCameraIds) {
                    auto const* camera = findById(project->cameras, cameraId);
                    ImGui::BulletText("%s", camera ? camera->name.c_str() : cameraId.c_str());
                }
            }
            property::separator();
            if (!actor->agentDetails.empty()) {
                if (property::beginSection("playback.refactorEditor.details.agentDetails"_tr().c_str())) {
                    auto updated = actor->agentDetails;
                    bool edited  = false;
                    for (auto& [key, value] : updated) {
                        char buf[256]{};
                        std::snprintf(buf, sizeof(buf), "%s", value.c_str());
                        ImGui::SetNextItemWidth(-1.0f);
                        if (ImGui::InputText(("##agent-" + key).c_str(), buf, sizeof(buf))) value = buf;
                        if (ImGui::IsItemDeactivatedAfterEdit()) edited = true;
                    }
                    if (edited) {
                        EditorAction action{EditorActionType::SetSubActorDetails};
                        action.id      = actor->id;
                        action.details = std::move(updated);
                        submit(std::move(action));
                    }
                    property::endSection();
                }
            }
            static char newDetailKey[64]{};
            auto const  newFieldHint = "playback.refactorEditor.details.newDetailField"_tr();
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint("##agent-new-key", newFieldHint.c_str(), newDetailKey, sizeof(newDetailKey));
            if (property::actionButton("playback.refactorEditor.details.addDetailField"_tr().c_str())
                && newDetailKey[0] != '\0') {
                auto details          = actor->agentDetails;
                details[newDetailKey] = "";
                EditorAction action{EditorActionType::SetSubActorDetails};
                action.id      = actor->id;
                action.details = std::move(details);
                submit(std::move(action));
                newDetailKey[0] = '\0';
            }
            ImGui::Spacing();
            if (property::actionButton("playback.refactorEditor.details.createBindingCamera"_tr().c_str())) {
                EditorAction action{EditorActionType::CreateBindingCamera};
                action.id   = actor->id;
                action.name = "playback.refactorEditor.details.bindingCameraName"_tr(actor->name);
                submit(std::move(action));
            }
            property::endSection();
        }
        return true;
    }
    return false;
}

bool DetailsPanel::drawCamera(PanelContext const& ctx) {
    auto const  project   = ctx.state.project;
    auto const& selection = ctx.selection;
    auto const  submit    = [&ctx](EditorAction action) { ctx.submitAction(std::move(action)); };

    if (auto const* selectedCamera = selection.getAs<state::editing::model::SelectedCamera>()) {
        auto const* camera = findById(project->cameras, selectedCamera->cameraId);
        if (!camera) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.details.cameraMissing"_tr().c_str());
            return true;
        }
        if (property::beginSection("playback.refactorEditor.details.camera"_tr().c_str())) {
            property::textRow("playback.refactorEditor.details.nameLabel"_tr().c_str(), camera->name.c_str());
            std::string const keyframeCount = std::to_string(camera->keysByTick.size());
            property::textRow("playback.refactorEditor.details.keyframesLabel"_tr().c_str(), keyframeCount.c_str());
            bool       enabled      = camera->enabled;
            auto const enabledLabel = "playback.refactorEditor.details.enabled"_tr();
            if (ImGui::Checkbox(enabledLabel.c_str(), &enabled)) {
                EditorAction action{EditorActionType::SetCameraEnabled};
                action.id    = camera->id;
                action.value = enabled;
                submit(std::move(action));
            }
            bool locked = camera->locked;
            if (ImGui::Checkbox("playback.refactorEditor.details.locked"_tr().c_str(), &locked)) {
                EditorAction action{EditorActionType::SetCameraLocked};
                action.id    = camera->id;
                action.value = locked;
                submit(std::move(action));
            }
            ImGui::BeginDisabled(camera->locked);
            if (!camera->bindingEntityUuid.empty()) {
                property::separator();
                auto const* actor = findById(project->worldActor.subActors, camera->bindingEntityUuid);
                ImGui::TextUnformatted(
                    "playback.refactorEditor.details.boundTo"_tr(actor ? actor->name : camera->bindingEntityUuid)
                        .c_str()
                );
                if (property::actionButton("playback.refactorEditor.details.unbindCamera"_tr().c_str())) {
                    EditorAction action{EditorActionType::UnbindCamera};
                    action.id = camera->id;
                    submit(std::move(action));
                }
            }
            if (camera->kind != state::editing::model::CameraTrackKind::Keyframe) {
                // A person track follows each key's subject until its next key; the one under the playhead is shown.
                property::separator();
                int const  playhead  = ctx.state.currentTick;
                auto       governing = camera->keysByTick.upper_bound(playhead);
                if (governing != camera->keysByTick.begin()) --governing;
                std::string const subject =
                    governing == camera->keysByTick.end() ? std::string{} : governing->second.subject;
                std::string const atPlayhead = "playback.refactorEditor.details.trackPlayerAtPlayhead"_tr(
                    playerSubjectLabel(ctx.state.replayPlayers, subject)
                );
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.trackPlayer"_tr().c_str());
                ImGui::TextUnformatted(atPlayhead.c_str());
                PlayerPickerResult picked;
                if (drawPlayerList(
                        "##track-player-list",
                        PlayerPickerMode::SegmentSubject,
                        ctx.state.replayPlayers,
                        subject,
                        false,
                        picked
                    )
                    && picked.uuid != subject) {
                    if (!camera->keysByTick.contains(playhead)) {
                        EditorAction add{EditorActionType::AddCameraKeyframe};
                        add.id   = camera->id;
                        add.tick = playhead;
                        submit(std::move(add));
                    }
                    EditorAction action{EditorActionType::SetKeyframeSubject};
                    action.id          = camera->id;
                    action.tick        = playhead;
                    action.secondaryId = std::move(picked.uuid);
                    submit(std::move(action));
                }
                widgets::itemTooltip("playback.refactorEditor.details.trackPlayerHint"_tr().c_str());
            }
            property::separator();
            if (property::actionButton("playback.refactorEditor.details.addKeyframeAtPlayhead"_tr().c_str())) {
                EditorAction action{EditorActionType::AddCameraKeyframe};
                action.id   = camera->id;
                action.tick = ctx.state.currentTick;
                submit(std::move(action));
            }
            property::separator();
            if (property::actionButton("playback.refactorEditor.details.deleteCamera"_tr().c_str())) {
                EditorAction action{EditorActionType::DeleteCamera};
                action.id = camera->id;
                submit(std::move(action));
            }
            ImGui::EndDisabled();
            if (camera->locked) {
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.cameraLocked"_tr().c_str());
            }
            property::endSection();
        }
        if (camera->kind == state::editing::model::CameraTrackKind::ThirdPerson) drawFollowSection(ctx, *camera);
        drawLensSection(ctx, *camera);
        return true;
    }
    return false;
}

bool DetailsPanel::drawKeyframes(PanelContext const& ctx) {
    auto const& selection = ctx.selection;
    if (selection.keyframeCount() <= 1) return false;
    auto const project = ctx.state.project;

    std::vector<state::editing::model::KeyframeRef> refs;
    std::optional<int>                              shared;
    bool                                            mixed   = false;
    int                                             tracks  = 0;
    std::string                                     lastTrack;
    std::optional<std::string>                      sharedPresetPreview;
    std::optional<std::size_t>                      sharedPreset;
    bool                                            presetMixed = false;
    for (auto const& entry : selection.keyframes()) {
        refs.push_back({entry.trackId, entry.tick, std::nullopt});
        if (entry.trackId != lastTrack) {
            ++tracks;
            lastTrack = entry.trackId;
        }
        auto const* camera = findById(project->cameras, entry.trackId);
        if (!camera) continue;
        auto const key = camera->keysByTick.find(entry.tick);
        if (key == camera->keysByTick.end()) continue;
        int const type = static_cast<int>(key->second.interpolationType);
        if (!shared) shared = type;
        else if (*shared != type) mixed = true;
        auto const preview = easingPresetPreview(key->second);
        if (!sharedPresetPreview) {
            sharedPresetPreview = preview;
            sharedPreset        = keyEasingPreset(key->second);
        } else if (*sharedPresetPreview != preview) {
            presetMixed = true;
        }
    }

    if (property::beginSection("playback.refactorEditor.details.multiKeyframe"_tr().c_str())) {
        property::textRow(
            "playback.refactorEditor.details.keyframeCount"_tr().c_str(),
            std::to_string(selection.keyframeCount()).c_str()
        );
        property::textRow("playback.refactorEditor.details.trackCount"_tr().c_str(), std::to_string(tracks).c_str());
        property::separator();
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", "playback.refactorEditor.details.interpolation"_tr().c_str());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        std::string const preview =
            mixed || !shared ? "playback.refactorEditor.details.mixed"_tr()
                             : interpolationName(static_cast<state::editing::model::CameraInterpolationType>(*shared));
        if (widgets::beginCombo("##batch-interpolation", preview.c_str())) {
            for (int index = 0; index < 8; ++index) {
                auto const value = static_cast<state::editing::model::CameraInterpolationType>(index);
                if (ImGui::Selectable(interpolationName(value).c_str(), !mixed && shared == index)) {
                    EditorAction action{EditorActionType::SetKeyframesInterpolation};
                    action.keyframeRefs = refs;
                    action.kind         = index;
                    ctx.submitAction(std::move(action));
                }
            }
            widgets::endCombo();
        }
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", "playback.refactorEditor.details.easingPreset"_tr().c_str());
        ImGui::SameLine();
        ImGui::SetNextItemWidth(-1.0f);
        std::string const presetPreview =
            presetMixed || !sharedPresetPreview ? "playback.refactorEditor.details.mixed"_tr() : *sharedPresetPreview;
        bool const noneShared =
            !mixed && shared
            && *shared != static_cast<int>(state::editing::model::CameraInterpolationType::CubicBezier);
        if (auto const picked = drawEasingPresetCombo(
                "##batch-easing-preset",
                presetPreview.c_str(),
                presetMixed ? std::nullopt : sharedPreset,
                noneShared
            )) {
            ctx.submitAction(easingAction(refs, *picked));
        }
        property::separator();
        if (property::actionButton(
                "playback.refactorEditor.details.deleteKeyframes"_tr(selection.keyframeCount()).c_str()
            )) {
            EditorAction action{EditorActionType::DeleteCameraKeyframes};
            action.keyframeRefs = std::move(refs);
            ctx.submitAction(std::move(action));
            ctx.selection.clear();
        }
        ImGui::TextDisabled("%s", "playback.refactorEditor.details.multiKeyframeHint"_tr().c_str());
        property::endSection();
    }
    return true;
}

bool DetailsPanel::drawKeyframe(PanelContext const& ctx) {
    auto const  project   = ctx.state.project;
    auto const& selection = ctx.selection;
    auto const  submit    = [&ctx](EditorAction action) { ctx.submitAction(std::move(action)); };

    if (auto const* selected = selection.getAs<state::editing::model::SelectedKeyframe>()) {
        auto const* camera = findById(project->cameras, selected->trackId);
        if (!camera) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.details.keyframeMissing"_tr().c_str());
            return true;
        }
        auto const key = camera->keysByTick.find(selected->tick);
        if (key == camera->keysByTick.end()) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.details.keyframeMissing"_tr().c_str());
            return true;
        }
        if (property::beginSection("playback.refactorEditor.details.cameraKeyframe"_tr().c_str())) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.details.camera"_tr().c_str());
            ImGui::SameLine();
            ImGui::TextUnformatted(camera->name.c_str());
            property::separator();
            ImGui::BeginDisabled(camera->locked);
            bool const      person       = camera->kind != state::editing::model::CameraTrackKind::Keyframe;
            int const       originalTick = key->first;
            int             tick         = originalTick;
            constexpr float labelWidth   = 72.0f;
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {4.0f, 5.0f});
            if (ImGui::BeginTable(
                    "##keyframe-properties",
                    2,
                    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoPadOuterX
                )) {
                ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, labelWidth);
                ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.tick"_tr().c_str());
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                if (widgets::dragIntOnRelease("##tick", &tick, 0, ctx.state.totalTicks, "%d", 0.25f)) {
                    EditorAction action{EditorActionType::MoveCameraKeyframe};
                    action.id            = camera->id;
                    action.tick          = originalTick;
                    action.secondaryTick = tick;
                    submit(std::move(action));
                }

                // Person tracks only use their keys for range and subject; the view comes from the player.
                if (!person) {
                    float position[3] = {key->second.position.x, key->second.position.y, key->second.position.z};
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", "playback.refactorEditor.details.position"_tr().c_str());
                    ImGui::TableNextColumn();
                    static constexpr std::array positionLabels{"X", "Y", "Z"};
                    static std::array const     positionColors{
                        ImGui::ColorConvertU32ToFloat4(theme::kAxisX),
                        ImGui::ColorConvertU32ToFloat4(theme::kAxisY),
                        ImGui::ColorConvertU32ToFloat4(theme::kAxisZ),
                    };
                    if (vectorInput("position", position, positionLabels, &positionColors, "%.3f")
                        && std::ranges::all_of(position, [](float value) { return std::isfinite(value); })) {
                        EditorAction action{EditorActionType::SetKeyframePosition};
                        action.id       = camera->id;
                        action.tick     = originalTick;
                        action.position = {position[0], position[1], position[2]};
                        submit(std::move(action));
                    }

                    float rotation[3] = {key->second.yaw, key->second.pitch, key->second.roll};
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", "playback.refactorEditor.details.rotation"_tr().c_str());
                    ImGui::TableNextColumn();
                    static constexpr std::array rotationLabels{"Yaw", "Pitch", "Roll"};
                    if (vectorInput("rotation", rotation, rotationLabels, nullptr, "%.2f")
                        && std::ranges::all_of(rotation, [](float value) { return std::isfinite(value); })) {
                        EditorAction action{EditorActionType::SetKeyframeRotation};
                        action.id       = camera->id;
                        action.tick     = originalTick;
                        action.position = {rotation[0], rotation[1], rotation[2]};
                        submit(std::move(action));
                    }

                    int interpolation = static_cast<int>(key->second.interpolationType);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", "playback.refactorEditor.details.interpolation"_tr().c_str());
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-1.0f);
                    if (widgets::beginCombo(
                            "##interpolation",
                            interpolationName(key->second.interpolationType).c_str()
                        )) {
                        for (int index = 0; index < 8; ++index) {
                            auto const value = static_cast<state::editing::model::CameraInterpolationType>(index);
                            if (ImGui::Selectable(interpolationName(value).c_str(), index == interpolation)) {
                                EditorAction action{EditorActionType::SetKeyframeInterpolation};
                                action.id   = camera->id;
                                action.tick = originalTick;
                                action.kind = index;
                                submit(std::move(action));
                            }
                        }
                        widgets::endCombo();
                    }

                    auto const preset = keyEasingPreset(key->second);
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextDisabled("%s", "playback.refactorEditor.details.easingPreset"_tr().c_str());
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-1.0f);
                    if (auto const picked = drawEasingPresetCombo(
                            "##easing-preset",
                            easingPresetPreview(key->second).c_str(),
                            preset,
                            key->second.interpolationType != state::editing::model::CameraInterpolationType::CubicBezier
                        )) {
                        submit(easingAction(
                            {
                                {camera->id, originalTick, std::nullopt}
                        },
                            *picked
                        ));
                    }
                }
                ImGui::EndTable();
            }
            ImGui::PopStyleVar();
            if (!person
                && key->second.interpolationType == state::editing::model::CameraInterpolationType::CubicBezier) {
                // A key's curve eases the move from it to the next key.
                property::separator();
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.easingCurve"_tr().c_str());
                if (auto const edit =
                        drawEasingCurveEditor("##easing-curve", key->second.bezierCtrl1, key->second.bezierCtrl2);
                    edit && edit->committed) {
                    EditorAction action{EditorActionType::SetKeyframesInterpolation};
                    action.keyframeRefs = {
                        {camera->id, originalTick, std::nullopt}
                    };
                    action.kind = static_cast<int>(state::editing::model::CameraInterpolationType::CubicBezier);
                    action.bezierControls = edit->controls;
                    submit(std::move(action));
                }
            }
            if (person) {
                // The subject holds from this key until the next key on the same track.
                property::separator();
                std::string const current = playerSubjectLabel(ctx.state.replayPlayers, key->second.subject);
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.keyframeSubject"_tr().c_str());
                ImGui::SameLine();
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(current.c_str());
                ImGui::PopTextWrapPos();
                PlayerPickerResult picked;
                if (drawPlayerList(
                        "##keyframe-subject-list",
                        PlayerPickerMode::SegmentSubject,
                        ctx.state.replayPlayers,
                        key->second.subject,
                        false,
                        picked
                    )
                    && picked.uuid != key->second.subject) {
                    EditorAction action{EditorActionType::SetKeyframeSubject};
                    action.id          = camera->id;
                    action.tick        = originalTick;
                    action.secondaryId = std::move(picked.uuid);
                    submit(std::move(action));
                }
            }
            property::separator();
            if (property::actionButton("playback.refactorEditor.details.deleteKeyframe"_tr().c_str())) {
                EditorAction action{EditorActionType::DeleteCameraKeyframe};
                action.id   = camera->id;
                action.tick = originalTick;
                submit(std::move(action));
            }
            ImGui::EndDisabled();
            if (camera->locked) {
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.cameraLocked"_tr().c_str());
            }
            property::endSection();
        }
        return true;
    }
    return false;
}

bool DetailsPanel::drawMarker(PanelContext const& ctx) {
    auto const  project   = ctx.state.project;
    auto const& selection = ctx.selection;

    if (auto const* selected = selection.getAs<state::editing::model::SelectedMarker>()) {
        auto const* marker = findById(project->markers, selected->markerId);
        if (!marker) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.details.markerMissing"_tr().c_str());
            return true;
        }
        if (property::beginSection("playback.refactorEditor.details.marker"_tr().c_str())) {
            if (mMarkerLabelId != marker->id || !mMarkerLabelEditing) {
                mMarkerLabelId     = marker->id;
                mMarkerLabelBuffer = {};
                marker->label.copy(mMarkerLabelBuffer.data(), mMarkerLabelBuffer.size() - 1);
            }
            ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, {4.0f, 5.0f});
            if (ImGui::BeginTable(
                    "##marker-properties",
                    2,
                    ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_NoPadOuterX
                )) {
                ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, 72.0f);
                ImGui::TableSetupColumn("##value", ImGuiTableColumnFlags_WidthStretch);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.nameLabel"_tr().c_str());
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputText("##marker-label", mMarkerLabelBuffer.data(), mMarkerLabelBuffer.size());
                mMarkerLabelEditing = ImGui::IsItemActive();
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    std::string label = mMarkerLabelBuffer.data();
                    if (!label.empty() && label != marker->label) {
                        EditorAction action{EditorActionType::RenameMarker};
                        action.id   = marker->id;
                        action.name = std::move(label);
                        ctx.submitAction(std::move(action));
                    }
                }

                int tick = marker->tick;
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", "playback.refactorEditor.details.tick"_tr().c_str());
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
                if (widgets::dragIntOnRelease("##marker-tick", &tick, 0, ctx.state.totalTicks, "%d", 0.25f)) {
                    tick = std::clamp(tick, 0, ctx.state.totalTicks);
                    if (tick != marker->tick) {
                        EditorAction action{EditorActionType::MoveMarker};
                        action.id   = marker->id;
                        action.tick = tick;
                        ctx.submitAction(std::move(action));
                    }
                }
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TableNextColumn();
                ImGui::TextDisabled("%s", formatTick(marker->tick).c_str());
                ImGui::EndTable();
            }
            ImGui::PopStyleVar();
            property::separator();
            if (property::actionButton("playback.refactorEditor.timeline.seekToMarker"_tr().c_str())) {
                ctx.commands.seekTo(marker->tick);
            }
            if (property::actionButton("playback.refactorEditor.details.deleteMarker"_tr().c_str())) {
                EditorAction action{EditorActionType::DeleteMarker};
                action.id = marker->id;
                ctx.submitAction(std::move(action));
                ctx.selection.clear();
            }
            property::endSection();
        }
        return true;
    }
    return false;
}

void DetailsPanel::drawOverview(PanelContext const& ctx) {
    auto const project = ctx.state.project;
    auto const submit  = [&ctx](EditorAction action) { ctx.submitAction(std::move(action)); };

    if (property::beginSection("playback.refactorEditor.details.overview"_tr().c_str())) {
        ImGui::TextDisabled("%s", "playback.refactorEditor.details.selectionHint"_tr().c_str());
        ImGui::Spacing();
        ImGui::TextUnformatted(
            "playback.refactorEditor.details.name"_tr(
                project->worldActor.name.empty() ? "playback.refactorEditor.details.untitled"_tr()
                                                 : project->worldActor.name
            )
                .c_str()
        );
        ImGui::TextUnformatted("playback.refactorEditor.details.total"_tr(formatTick(project->totalTicks)).c_str());
        ImGui::TextUnformatted("playback.refactorEditor.details.cameras"_tr(project->cameras.size()).c_str());
        ImGui::TextUnformatted(
            "playback.refactorEditor.details.segments"_tr(project->worldActor.segments.size()).c_str()
        );
        ImGui::Spacing();
        if (property::actionButton("playback.refactorEditor.details.addFreeCamera"_tr().c_str())) {
            submit({EditorActionType::AddFreeCamera});
        }
        property::endSection();
    }
}

void DetailsPanel::drawExportPage(PanelContext const& ctx) {
    auto const& state        = ctx.state;
    auto const& status       = state.exportStatus;
    bool const  exportActive = exporting::isExportActive(status.state);

    property::beginInspector(
        "playback.refactorEditor.inspector.export"_tr(),
        state.capabilities.ffmpegVideoExport ? "playback.refactorEditor.export.mp4"_tr()
                                             : "playback.refactorEditor.export.pngSequence"_tr()
    );

    if (property::beginSection("playback.refactorEditor.export.output"_tr().c_str())) {
        property::textRow(
            "playback.refactorEditor.export.frameRate"_tr().c_str(),
            (std::to_string(static_cast<int>(state.project->fps)) + " FPS").c_str()
        );
        property::textRow(
            "playback.refactorEditor.export.timeline"_tr().c_str(),
            (formatTick(0) + " - " + formatTick(state.totalTicks)).c_str()
        );
        if (!state.capabilities.ffmpegVideoExport) {
            ImGui::TextDisabled("%s  %s", ICON_INFO, "playback.refactorEditor.export.ffmpegUnavailable"_tr().c_str());
        }
        if (property::actionButton(
                "playback.refactorEditor.inspector.openExportDialog"_tr().c_str(),
                state.capabilities.videoExport && !exportActive && state.totalTicks > 0
            )) {
            ctx.commands.openExportDialog();
        }
        property::endSection();
    }

    if (property::beginSection("playback.refactorEditor.inspector.exportStatus"_tr().c_str())) {
        if (status.state == exporting::ExportState::Idle) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.export.state.idle"_tr().c_str());
        } else {
            if (status.totalFrames > 0) {
                auto const completed =
                    std::min(status.totalFrames, std::max(status.submittedFrames, status.writtenFrames));
                float const fraction = static_cast<float>(completed) / static_cast<float>(status.totalFrames);
                ImGui::ProgressBar(fraction, {-1.0f, ImGui::GetFontSize() + 4.0f});
            }
            if (!status.message.empty()) {
                ImGui::PushTextWrapPos(0.0f);
                ImGui::TextUnformatted(status.message.c_str());
                ImGui::PopTextWrapPos();
            }
            if (property::actionButton("playback.refactorEditor.export.cancel"_tr().c_str(), exportActive)) {
                ctx.submitAction({EditorActionType::CancelExport});
            }
        }
        property::endSection();
    }
}

void DetailsPanel::drawPreviewPage(PanelContext const& ctx) {
    property::beginInspector(
        "playback.refactorEditor.inspector.preview"_tr(),
        "playback.refactorEditor.inspector.previewSubtitle"_tr()
    );
    auto const hint = [](std::string const& text) {
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", text.c_str());
        ImGui::PopTextWrapPos();
    };

    // An export renders what these say, so they stay put while one is running.
    ImGui::BeginDisabled(exporting::isExportActive(ctx.state.exportStatus.state));

    if (property::beginSection((ICON_HUD "  " + "playback.refactorEditor.inspector.hud"_tr()).c_str())) {
        struct Toggle {
            visuals::HudElement element;
            char const*         icon;
            std::string         label;
        };
        std::array const toggles{
            Toggle{visuals::HudElement::Chat,       ICON_CHAT,       "playback.refactorEditor.inspector.hudChat"_tr()      },
            Toggle{visuals::HudElement::CommandFeedback,
                   ICON_COMMAND_FEEDBACK,
                   "playback.refactorEditor.inspector.hudCommandFeedback"_tr()},
            Toggle{visuals::HudElement::BossBar,    ICON_BOSS_BAR,   "playback.refactorEditor.inspector.hudBossBar"_tr()   },
            Toggle{visuals::HudElement::Title,      ICON_HEADING,    "playback.refactorEditor.inspector.hudTitle"_tr()     },
            Toggle{visuals::HudElement::Scoreboard, ICON_SCOREBOARD, "playback.refactorEditor.inspector.hudScoreboard"_tr()},
            Toggle{visuals::HudElement::ActionBar,  ICON_ACTION_BAR, "playback.refactorEditor.inspector.hudActionBar"_tr() },
            Toggle{visuals::HudElement::Hotbar,     ICON_HOTBAR,     "playback.refactorEditor.inspector.hudHotbar"_tr()    },
        };
        for (auto const& toggle : toggles) {
            bool shown = ctx.commands.isHudElementShown(toggle.element);
            ImGui::PushID(static_cast<int>(toggle.element));
            std::string const tooltip = toggle.element == visuals::HudElement::Hotbar
                                          ? "playback.refactorEditor.inspector.hudHotbarHint"_tr()
                                      : toggle.element == visuals::HudElement::CommandFeedback
                                          ? "playback.refactorEditor.inspector.hudCommandFeedbackHint"_tr()
                                          : std::string{};
            if (widgets::toggleRow(
                    "##set-hud",
                    toggle.icon,
                    toggle.label.c_str(),
                    &shown,
                    tooltip.empty() ? nullptr : tooltip.c_str()
                )) {
                ctx.commands.setHudElementShown(toggle.element, shown);
            }
            ImGui::PopID();
        }
        bool recorderNameTag = ctx.commands.isRecorderNameTagShown();
        if (widgets::toggleRow(
                "##set-recorder-name-tag",
                ICON_USER,
                "playback.refactorEditor.inspector.recorderNameTag"_tr().c_str(),
                &recorderNameTag,
                "playback.refactorEditor.inspector.recorderNameTagHint"_tr().c_str()
            )) {
            ctx.commands.setRecorderNameTagShown(recorderNameTag);
        }
        hint("playback.refactorEditor.inspector.hudHint"_tr());
        property::endSection();
    }

    if (property::beginSection((ICON_VOLUME "  " + "playback.refactorEditor.inspector.previewAudio"_tr()).c_str())) {
        bool muted = ctx.commands.isPreviewAudioMuted();
        if (widgets::toggleRow(
                "##set-mute",
                ICON_MUTE,
                "playback.refactorEditor.inspector.previewMute"_tr().c_str(),
                &muted
            )) {
            ctx.commands.setPreviewAudioMuted(muted);
        }

        ImGui::BeginDisabled(muted);
        widgets::fieldLabel(ICON_VOLUME, "playback.refactorEditor.inspector.previewVolume"_tr().c_str());
        float percent = ctx.commands.previewAudioVolume() * 100.0f;
        if (widgets::dragFloat("##set-preview-volume", &percent, 0.0f, 100.0f, "%.0f%%"))
            ctx.commands.setPreviewAudioVolume(percent / 100.0f, false);
        if (ImGui::IsItemDeactivatedAfterEdit()) ctx.commands.setPreviewAudioVolume(percent / 100.0f, true);
        ImGui::EndDisabled();

        bool silent = ctx.commands.isPreviewSilentWhilePaused();
        if (widgets::toggleRow(
                "##set-silent-paused",
                ICON_PAUSE_SOUND,
                "playback.refactorEditor.inspector.previewSilentPaused"_tr().c_str(),
                &silent,
                "playback.refactorEditor.inspector.previewSilentPausedHint"_tr().c_str()
            )) {
            ctx.commands.setPreviewSilentWhilePaused(silent);
        }
        hint("playback.refactorEditor.inspector.previewAudioHint"_tr());
        property::endSection();
    }

    drawWorldSection(ctx);
    drawShaderSection(ctx);

    ImGui::EndDisabled();
}

void DetailsPanel::drawSettingsPage(PanelContext const& ctx) {
    property::beginInspector(
        "playback.refactorEditor.inspector.settings"_tr(),
        "playback.refactorEditor.inspector.settingsSubtitle"_tr()
    );

    if (property::beginSection("playback.refactorEditor.inspector.uiScale"_tr().c_str())) {
        struct Tier {
            UiScaleTier tier;
            std::string label;
        };
        std::array const tiers{
            Tier{UiScaleTier::Auto,   "playback.refactorEditor.inspector.uiScaleAuto"_tr()  },
            Tier{UiScaleTier::Small,  "playback.refactorEditor.inspector.uiScaleSmall"_tr() },
            Tier{UiScaleTier::Medium, "playback.refactorEditor.inspector.uiScaleMedium"_tr()},
            Tier{UiScaleTier::Large,  "playback.refactorEditor.inspector.uiScaleLarge"_tr() },
            Tier{UiScaleTier::Huge,   "playback.refactorEditor.inspector.uiScaleHuge"_tr()  },
        };
        UiScaleTier const current = ctx.commands.uiScaleTier();
        for (auto const& entry : tiers) {
            if (ImGui::RadioButton(entry.label.c_str(), current == entry.tier)) ctx.commands.setUiScaleTier(entry.tier);
        }
        if (current == UiScaleTier::Auto) {
            ImGui::TextDisabled(
                "%s",
                "playback.refactorEditor.inspector.uiScaleAutoHint"_tr(
                    static_cast<int>(calculateReplayUIScale(current, ImGui::GetIO().DisplaySize.y) * 100.0f)
                )
                    .c_str()
            );
        }
        property::endSection();
    }

    if (property::beginSection("playback.refactorEditor.inspector.viewSettings"_tr().c_str())) {
        bool infoOverlay = ctx.commands.isInfoOverlayVisible();
        if (ImGui::Checkbox(("playback.refactorEditor.viewport.infoOverlay"_tr() + "##set-info").c_str(), &infoOverlay))
            ctx.commands.setInfoOverlayVisible(infoOverlay);
        bool autoPreview = ctx.commands.isAutoPreviewEnabled();
        if (ImGui::Checkbox(("playback.refactorEditor.viewport.autoPreview"_tr() + "##set-auto").c_str(), &autoPreview))
            ctx.commands.setAutoPreviewEnabled(autoPreview);
        bool cameraPath = ctx.commands.isCameraPathVisible();
        if (ImGui::Checkbox(("playback.refactorEditor.menu.cameraPath"_tr() + "##set-path").c_str(), &cameraPath))
            ctx.commands.toggleCameraPath();
        bool snap = ctx.commands.isSnapEnabled();
        if (ImGui::Checkbox(("playback.refactorEditor.timeline.snap"_tr() + "##set-snap").c_str(), &snap))
            ctx.commands.setSnapEnabled(snap);
        property::endSection();
    }

    drawOptiPistonSection();

    if (property::beginSection("playback.refactorEditor.viewport.aspectTooltip"_tr().c_str())) {
        struct Preset {
            char const* label;
            float       ratio;
        };
        static constexpr std::array presets{
            Preset{"16:9",   16.0f / 9.0f},
            Preset{"21:9",   21.0f / 9.0f},
            Preset{"4:3",    4.0f / 3.0f },
            Preset{"1:1",    1.0f        },
            Preset{"9:16",   9.0f / 16.0f},
            Preset{"2.39:1", 2.39f       },
        };
        float const current = ctx.commands.videoAspectRatio();
        for (auto const& preset : presets) {
            if (ImGui::RadioButton(preset.label, std::abs(current - preset.ratio) < 0.01f))
                ctx.commands.setVideoAspectRatio(preset.ratio);
        }
        property::endSection();
    }
}

void DetailsPanel::drawStandInPage(PanelContext const& ctx) {
    auto const* project = ctx.project();
    auto&       draft   = standInDraft();
    int const   total   = std::max(1, ctx.state.totalTicks);
    property::beginInspector(
        "playback.refactorEditor.standIn.title"_tr(),
        "playback.refactorEditor.standIn.subtitle"_tr()
    );
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", "playback.refactorEditor.standIn.hint"_tr().c_str());
    ImGui::PopTextWrapPos();

    // A hire finishes on the controller's next tick: the new layer is selected (which opens its adjustments), or the
    // reason it failed shows.
    if (!mHireId.empty() && ctx.state.standInHireSerial != mHireSerial) {
        mHireError = ctx.state.standInError;
        if (mHireError.empty()) ctx.selection.select(state::editing::model::SelectedOverlay{mHireId});
        mHireId.clear();
    }

    if (property::beginSection((ICON_USER "  " + "playback.refactorEditor.standIn.source"_tr()).c_str())) {
        widgets::fieldLabel(nullptr, playerSubjectLabel(ctx.state.replayPlayers, draft.subject).c_str());
        PlayerPickerResult picked;
        if (drawPlayerList(
                "##standin-players",
                PlayerPickerMode::SegmentSubject,
                ctx.state.replayPlayers,
                draft.subject,
                false,
                picked
            )
            && picked.picked) {
            draft.subject = picked.uuid;
        }
        property::endSection();
    }

    if (property::beginSection((ICON_FILM "  " + "playback.refactorEditor.standIn.range"_tr()).c_str())) {
        // In and Out are recording time; they also drag on the Replay lane while this page is open.
        constexpr float ticksPerSecond = static_cast<float>(widgets::kTicksPerSecond);
        auto const      mark           = [&](char const* id, char const* icon, std::string const& label, int& tick, int low,
                                int high) {
            widgets::fieldLabel(icon, label.c_str());
            float seconds = static_cast<float>(tick) / ticksPerSecond;
            ImGui::SetNextItemWidth(-1.0f);
            if (widgets::dragFloat(id, &seconds, low / ticksPerSecond, high / ticksPerSecond, "%.2f s", 0.05f)) {
                tick = std::clamp(static_cast<int>(std::lround(seconds * ticksPerSecond)), low, high);
            }
        };
        mark("##standin-in", ICON_MARK_IN, "playback.refactorEditor.standIn.in"_tr(), draft.in, 0, std::max(0, draft.out - 1));
        mark("##standin-out", ICON_MARK_OUT, "playback.refactorEditor.standIn.out"_tr(), draft.out, draft.in + 1, total);
        if (property::actionButton((ICON_MARK_IN "  " + "playback.refactorEditor.standIn.inAtPlayhead"_tr()).c_str())) {
            draft.in = std::clamp(ctx.state.currentTick, 0, total - 1);
            if (draft.out <= draft.in) draft.out = std::min(total, draft.in + 100);
        }
        if (property::actionButton((ICON_MARK_OUT "  " + "playback.refactorEditor.standIn.outAtPlayhead"_tr()).c_str())) {
            draft.out = std::clamp(ctx.state.currentTick, 1, total);
            if (draft.in >= draft.out) draft.in = std::max(0, draft.out - 100);
        }
        ImGui::TextDisabled(
            "%s",
            "playback.refactorEditor.standIn.length"_tr(widgets::formatTick(std::max(0, draft.out - draft.in))).c_str()
        );
        property::endSection();
    }

    bool const hiring = !mHireId.empty();
    ImGui::BeginDisabled(hiring || !project || draft.out <= draft.in);
    if (property::actionButton(
            hiring ? (ICON_HIRE "  " + "playback.refactorEditor.standIn.hiring"_tr()).c_str()
                   : (ICON_HIRE "  " + "playback.refactorEditor.standIn.hire"_tr()).c_str()
        )) {
        // The layer plays the marked stretch where it was recorded; it is moved from there on the timeline.
        auto item               = overlays::makeLayer(*project, editing::model::OverlayKind::StandIn, draft.in);
        item.endTick            = draft.out;
        item.standIn.subject    = draft.subject;
        item.standIn.subjectLabel = playerSubjectLabel(ctx.state.replayPlayers, draft.subject);
        item.standIn.sourceTick = draft.in;
        auto layers             = project->overlays;
        layers.push_back(item);
        EditorAction action{EditorActionType::HireStandIn};
        action.id       = draft.subject;
        action.tick     = draft.in;
        action.kind     = draft.out;
        action.overlays = std::move(layers);
        ctx.submitAction(std::move(action));
        mHireId     = item.id;
        mHireSerial = ctx.state.standInHireSerial;
        mHireError.clear();
    }
    ImGui::EndDisabled();
    if (!mHireError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, theme::kError);
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted(mHireError.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }
}

void DetailsPanel::drawWorldSection(PanelContext const& ctx) {
    using editing::model::WorldSettings;
    if (!ctx.state.project) return;
    if (!property::beginSection((ICON_WORLD "  " + "playback.refactorEditor.inspector.world"_tr()).c_str())) return;

    auto const submit = [&ctx](EditorActionType type, std::optional<WorldSettings> settings) {
        EditorAction action{type};
        action.worldSettings = settings;
        ctx.submitAction(std::move(action));
    };
    // A dragged slider or colour shows live and becomes one undo step once no control is active any more.
    WorldSettings world  = mWorldDraft.value_or(ctx.state.project->world);
    // By value: the draft is reset here, and committing the draft itself must not read it after that.
    auto const commit = [&](WorldSettings edited) {
        mWorldDraft.reset();
        submit(EditorActionType::SetWorldSettings, std::move(edited));
    };
    auto const drag = [&](bool changed, WorldSettings const& edited) {
        if (!changed) return;
        mWorldDraft = edited;
        submit(EditorActionType::PreviewWorldSettings, edited);
    };
    auto const toggle = [&](char const*         id,
                            char const*         icon,
                            std::string const&  label,
                            bool WorldSettings::* field,
                            std::string const&  tooltip = {}) {
        if (widgets::toggleRow(id, icon, label.c_str(), &(world.*field), tooltip.empty() ? nullptr : tooltip.c_str())) {
            commit(world);
        }
    };

    toggle(
        "##set-override-time",
        ICON_SUN,
        "playback.refactorEditor.inspector.worldOverrideTime"_tr(),
        &WorldSettings::overrideTime
    );

    int const tick = ctx.state.currentTick;
    // A keyable World number: its diamond keys it at the playhead; an edit previews while held and commits on release.
    auto const keyed = [&](keyframes::RowResult const& result) {
        if (result.seek) ctx.commands.seekTo(*result.seek);
        if (!result.changed) return;
        if (ImGui::IsAnyItemActive()) drag(true, world);
        else commit(world);
    };

    ImGui::BeginDisabled(!world.overrideTime);
    // Minecraft's day starts at 06:00: 1000 ticks are one hour.
    float      timeOfDay = static_cast<float>(world.timeOfDay);
    int const  shownTime = static_cast<int>(editing::model::worldAt(world, tick).timeOfDay);
    int const  minutes   = (shownTime * 60 / 1000 + 6 * 60) % (24 * 60);
    std::array clock{'0', '0', ':', '0', '0', '\0'};
    std::snprintf(clock.data(), clock.size(), "%02d:%02d", minutes / 60, minutes % 60);
    auto const timeResult = keyframes::propertyRow(
        "time-of-day",
        ICON_SUN,
        "playback.refactorEditor.inspector.worldTimeOfDay"_tr(clock.data()),
        world.channels,
        editing::model::WorldTimeOfDay,
        timeOfDay,
        tick,
        0.0f,
        static_cast<float>(WorldSettings::TicksPerDay - 1),
        "%.0f"
    );
    world.timeOfDay = static_cast<int>(std::lround(timeOfDay));
    keyed(timeResult);

    toggle(
        "##set-freeze-time",
        ICON_SNOWFLAKE,
        "playback.refactorEditor.inspector.worldFreezeTime"_tr(),
        &WorldSettings::freezeTime,
        "playback.refactorEditor.inspector.worldFreezeTimeHint"_tr()
    );
    ImGui::EndDisabled();

    toggle(
        "##set-hide-clouds",
        ICON_CLOUD_OFF,
        "playback.refactorEditor.inspector.worldHideClouds"_tr(),
        &WorldSettings::hideClouds
    );

    property::separator();
    toggle(
        "##set-override-fog",
        ICON_FOG,
        "playback.refactorEditor.inspector.worldOverrideFog"_tr(),
        &WorldSettings::overrideFog
    );
    ImGui::BeginDisabled(!world.overrideFog);
    // Shown in percent of the render distance; stored as fractions.
    float const maxPercent = WorldSettings::MaxFogDistance * 100.0f;
    keyed(keyframes::propertyRow(
        "fog-start",
        nullptr,
        "playback.refactorEditor.inspector.worldFogStart"_tr(),
        world.channels,
        "fogStart",
        world.fogStart,
        tick,
        0.0f,
        maxPercent,
        "%.0f%%",
        100.0f
    ));
    widgets::itemTooltip("playback.refactorEditor.inspector.worldFogDistanceHint"_tr().c_str());
    keyed(keyframes::propertyRow(
        "fog-end",
        nullptr,
        "playback.refactorEditor.inspector.worldFogEnd"_tr(),
        world.channels,
        "fogEnd",
        world.fogEnd,
        tick,
        0.0f,
        maxPercent,
        "%.0f%%",
        100.0f
    ));
    widgets::itemTooltip("playback.refactorEditor.inspector.worldFogDistanceHint"_tr().c_str());

    toggle(
        "##set-override-fog-color",
        ICON_PALETTE,
        "playback.refactorEditor.inspector.worldOverrideFogColor"_tr(),
        &WorldSettings::overrideFogColor,
        "playback.refactorEditor.inspector.worldFogColorHint"_tr()
    );
    ImGui::BeginDisabled(!world.overrideFogColor);
    keyed(keyframes::colorRow(
        "fog-color",
        nullptr,
        "playback.refactorEditor.inspector.worldFogColor"_tr(),
        world.channels,
        "fogColor",
        world.fogColor,
        tick
    ));
    ImGui::EndDisabled();

    ImGui::EndDisabled();

    property::separator();
    toggle(
        "##set-override-weather",
        ICON_WEATHER,
        "playback.refactorEditor.inspector.worldOverrideWeather"_tr(),
        &WorldSettings::overrideWeather
    );
    ImGui::BeginDisabled(!world.overrideWeather);
    // Indexed by WeatherStyle.
    std::array const weatherStyles{
        "playback.refactorEditor.inspector.worldWeatherClear"_tr(),
        "playback.refactorEditor.inspector.worldWeatherRain"_tr(),
        "playback.refactorEditor.inspector.worldWeatherThunder"_tr(),
    };
    auto const currentWeather = static_cast<std::size_t>(world.weather);
    ImGui::SetNextItemWidth(-1.0f);
    if (widgets::beginCombo("##set-weather", weatherStyles[currentWeather].c_str())) {
        for (std::size_t index = 0; index < weatherStyles.size(); ++index) {
            if (ImGui::Selectable(weatherStyles[index].c_str(), index == currentWeather)) {
                world.weather = static_cast<editing::model::WeatherStyle>(index);
                commit(world);
            }
        }
        widgets::endCombo();
    }
    widgets::itemTooltip("playback.refactorEditor.inspector.worldWeatherHint"_tr().c_str());
    ImGui::EndDisabled();

    property::separator();
    toggle(
        "##set-override-graphics",
        ICON_GRAPHICS,
        "playback.refactorEditor.inspector.worldOverrideGraphics"_tr(),
        &WorldSettings::overrideGraphics
    );
    ImGui::BeginDisabled(!world.overrideGraphics);
    // Indexed by GraphicsStyle.
    std::array const graphicsStyles{
        "playback.refactorEditor.inspector.worldGraphicsSimple"_tr(),
        "playback.refactorEditor.inspector.worldGraphicsFancy"_tr(),
        "playback.refactorEditor.inspector.worldGraphicsVibrant"_tr(),
    };
    auto const currentStyle = static_cast<std::size_t>(world.graphics);
    ImGui::SetNextItemWidth(-1.0f);
    if (widgets::beginCombo("##set-graphics", graphicsStyles[currentStyle].c_str())) {
        for (std::size_t index = 0; index < graphicsStyles.size(); ++index) {
            if (ImGui::Selectable(graphicsStyles[index].c_str(), index == currentStyle)) {
                world.graphics = static_cast<editing::model::GraphicsStyle>(index);
                commit(world);
            }
        }
        widgets::endCombo();
    }
    widgets::itemTooltip("playback.refactorEditor.inspector.worldGraphicsHint"_tr().c_str());
    ImGui::EndDisabled();

    property::separator();
    toggle(
        "##set-override-global-packs",
        ICON_PACKS,
        "playback.refactorEditor.inspector.worldOverrideGlobalPacks"_tr(),
        &WorldSettings::overrideGlobalPacks
    );
    ImGui::BeginDisabled(!world.overrideGlobalPacks);
    {
        auto const& installed   = ctx.state.installedGlobalPacks;
        auto const  isInstalled = [&](editing::model::GlobalPack const& pack) {
            return installed && std::ranges::any_of(*installed, [&](auto const& entry) {
                       return entry.id == pack.id && entry.version == pack.version;
                   });
        };
        std::optional<WorldSettings> packEdit;
        if (world.globalPacks.empty()) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.inspector.worldGlobalPacksEmpty"_tr().c_str());
        }
        // Top priority first, as the game lists global packs.
        for (std::size_t index = 0; index < world.globalPacks.size(); ++index) {
            auto const& pack = world.globalPacks[index];
            ImGui::PushID(static_cast<int>(index));
            ImGui::BeginDisabled(index == 0);
            if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
                packEdit = world;
                std::swap(packEdit->globalPacks[index], packEdit->globalPacks[index - 1]);
            }
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 2.0f);
            ImGui::BeginDisabled(index + 1 == world.globalPacks.size());
            if (ImGui::ArrowButton("##down", ImGuiDir_Down)) {
                packEdit = world;
                std::swap(packEdit->globalPacks[index], packEdit->globalPacks[index + 1]);
            }
            ImGui::EndDisabled();
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::Button(ICON_CLOSE "##remove")) {
                packEdit = world;
                packEdit->globalPacks.erase(packEdit->globalPacks.begin() + static_cast<std::ptrdiff_t>(index));
            }
            widgets::itemTooltip("playback.refactorEditor.inspector.worldGlobalPackRemove"_tr().c_str());
            ImGui::SameLine();
            if (isInstalled(pack)) {
                ImGui::Text("%s  %s", pack.name.c_str(), pack.version.c_str());
            } else {
                ImGui::TextDisabled(
                    "%s  %s (%s)",
                    pack.name.c_str(),
                    pack.version.c_str(),
                    "playback.refactorEditor.inspector.worldGlobalPackMissing"_tr().c_str()
                );
            }
            ImGui::PopID();
        }
        ImGui::SetNextItemWidth(-1.0f);
        if (widgets::beginCombo(
                "##add-global-pack",
                "playback.refactorEditor.inspector.worldGlobalPacksAdd"_tr().c_str()
            )) {
            bool listed = false;
            if (installed) {
                for (auto const& pack : *installed) {
                    if (std::ranges::find(world.globalPacks, pack) != world.globalPacks.end()) continue;
                    listed = true;
                    if (ImGui::Selectable((pack.name + "  " + pack.version + "##" + pack.id + pack.version).c_str())) {
                        packEdit = world;
                        packEdit->globalPacks.push_back(pack);
                    }
                }
            }
            if (!listed) {
                ImGui::TextDisabled(
                    "%s",
                    "playback.refactorEditor.inspector.worldGlobalPacksNoneInstalled"_tr().c_str()
                );
            }
            widgets::endCombo();
        }
        if (packEdit) commit(*packEdit);
    }
    ImGui::EndDisabled();
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", "playback.refactorEditor.inspector.worldGlobalPacksHint"_tr().c_str());
    ImGui::PopTextWrapPos();

    property::separator();
    toggle(
        "##set-override-color",
        ICON_CONTRAST,
        "playback.refactorEditor.inspector.worldOverrideColor"_tr(),
        &WorldSettings::overrideColor
    );
    ImGui::BeginDisabled(!world.overrideColor);
    auto const colorSlider = [&](std::string const& label,
                                 char const*        icon,
                                 char const*        id,
                                 float WorldSettings::* field,
                                 float                  low,
                                 float                  high,
                                 char const*            format) {
        char const* name = field == &WorldSettings::exposure      ? "exposure"
                         : field == &WorldSettings::temperature   ? "temperature"
                                                                  : "tint";
        keyed(keyframes::propertyRow(id, icon, label, world.channels, name, world.*field, tick, low, high, format));
    };
    colorSlider(
        "playback.refactorEditor.inspector.worldExposure"_tr(),
        ICON_EXPOSURE,
        "##set-exposure",
        &WorldSettings::exposure,
        -WorldSettings::MaxExposure,
        WorldSettings::MaxExposure,
        "%+.2f EV"
    );
    colorSlider(
        "playback.refactorEditor.inspector.worldTemperature"_tr(),
        ICON_TEMPERATURE,
        "##set-temperature",
        &WorldSettings::temperature,
        -1.0f,
        1.0f,
        "%+.2f"
    );
    colorSlider(
        "playback.refactorEditor.inspector.worldTint"_tr(),
        ICON_TINT,
        "##set-tint",
        &WorldSettings::tint,
        -1.0f,
        1.0f,
        "%+.2f"
    );
    widgets::itemTooltip("playback.refactorEditor.inspector.worldColorHint"_tr().c_str());
    ImGui::EndDisabled();

    if (mWorldDraft && !ImGui::IsAnyItemActive()) commit(*mWorldDraft);

    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", "playback.refactorEditor.inspector.worldHint"_tr().c_str());
    ImGui::PopTextWrapPos();
    property::endSection();
}

bool DetailsPanel::drawPoseKey(PanelContext const& ctx) {
    using editing::model::PoseKey;
    auto const* selected = ctx.selection.getAs<state::editing::model::SelectedPoseKey>();
    if (!selected || !ctx.state.project) return false;
    auto const& keys  = ctx.state.project->poseKeys;
    auto const  found = std::ranges::find(keys, selected->poseKeyId, &PoseKey::id);
    if (found == keys.end()) return false;
    auto const& key = *found;

    auto const commit = [&](auto&& change) {
        auto edited = keys;
        change(*std::ranges::find(edited, key.id, &PoseKey::id));
        EditorAction action{EditorActionType::SetPoseKeys};
        action.poseKeys = std::move(edited);
        ctx.submitAction(std::move(action));
    };

    if (!property::beginSection("playback.refactorEditor.details.poseKey"_tr().c_str())) return true;

    // The entity: any player or mob in the replay, as the viewport's right-click menu lists them.
    ImGui::TextDisabled("%s", "playback.refactorEditor.details.poseEntity"_tr().c_str());
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##pose-entity", key.subjectLabel.empty() ? key.subject.c_str() : key.subjectLabel.c_str())) {
        for (auto const& entity : replay::ReplaySession::getInstance().replayEntities()) {
            if (entity.recorder || entity.choice.empty()) continue;
            if (ImGui::Selectable(entity.label.c_str(), entity.choice == key.subject) && entity.choice != key.subject) {
                commit([&](PoseKey& edited) {
                    edited.subject      = entity.choice;
                    edited.subjectLabel = entity.label;
                });
            }
        }
        ImGui::EndCombo();
    }

    // The pose: the bundled one, back to the recorded animation, or any animation a loaded pack defines.
    ImGui::TextDisabled("%s", "playback.refactorEditor.details.posePose"_tr().c_str());
    struct Preset {
        std::string_view animation;
        std::string      label;
    };
    std::array const presets{
        Preset{PoseKey::DefaultAnimation, "playback.refactorEditor.details.poseLeanCrossedArms"_tr()},
        Preset{{},                        "playback.refactorEditor.details.poseInGame"_tr()         },
    };
    auto const preset = std::ranges::find(presets, std::string_view{key.animation}, &Preset::animation);
    std::string const current =
        preset != presets.end() ? preset->label : "playback.refactorEditor.details.poseCustom"_tr();
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo("##pose-preset", current.c_str())) {
        for (auto const& entry : presets) {
            if (ImGui::Selectable(entry.label.c_str(), entry.animation == key.animation)
                && entry.animation != key.animation) {
                commit([&](PoseKey& edited) { edited.animation = entry.animation; });
            }
        }
        ImGui::EndCombo();
    }
    std::array<char, 256> animation{};
    std::snprintf(animation.data(), animation.size(), "%s", key.animation.c_str());
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint(
            "##pose-animation",
            "playback.refactorEditor.details.poseAnimationHint"_tr().c_str(),
            animation.data(),
            animation.size(),
            ImGuiInputTextFlags_EnterReturnsTrue
        )) {
        commit([&](PoseKey& edited) { edited.animation = animation.data(); });
    }
    widgets::itemTooltip("playback.refactorEditor.details.poseAnimationTooltip"_tr().c_str());

    ImGui::BeginDisabled(key.animation.empty());
    bool hideItems = key.hideItems;
    if (ImGui::Checkbox("playback.refactorEditor.details.poseEmptyHands"_tr().c_str(), &hideItems)) {
        commit([&](PoseKey& edited) { edited.hideItems = hideItems; });
    }
    ImGui::EndDisabled();

    property::separator();
    int tick = key.tick;
    widgets::fieldLabel(nullptr, "playback.refactorEditor.details.poseTick"_tr().c_str());
    if (widgets::dragIntOnRelease("##pose-tick", &tick, 0, ctx.state.totalTicks, "%d", 0.25f)) {
        commit([&](PoseKey& edited) { edited.tick = std::clamp(tick, 0, ctx.state.totalTicks); });
    }
    if (property::actionButton("playback.refactorEditor.details.poseMoveToPlayhead"_tr().c_str())) {
        commit([&](PoseKey& edited) { edited.tick = ctx.state.currentTick; });
    }
    if (property::actionButton("playback.refactorEditor.details.poseDelete"_tr().c_str())) {
        auto edited = keys;
        std::erase_if(edited, [&](PoseKey const& entry) { return entry.id == key.id; });
        EditorAction action{EditorActionType::SetPoseKeys};
        action.poseKeys = std::move(edited);
        ctx.submitAction(std::move(action));
    }
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", "playback.refactorEditor.details.poseHint"_tr().c_str());
    ImGui::PopTextWrapPos();
    property::endSection();
    return true;
}

void DetailsPanel::drawFollowSection(PanelContext const& ctx, state::editing::model::CameraEntity const& camera) {
    using editing::model::FollowSettings;
    using editing::model::FollowStyle;
    if (!property::beginSection("playback.refactorEditor.details.follow"_tr().c_str())) return;

    bool const     draft  = mFollowDraft && mFollowDraft->first == camera.id;
    FollowSettings follow = draft ? mFollowDraft->second : camera.follow;
    auto const     commit = [&](FollowSettings const edited) {
        mFollowDraft.reset();
        EditorAction action{EditorActionType::SetCameraFollow};
        action.id             = camera.id;
        action.followSettings = edited;
        ctx.submitAction(std::move(action));
    };
    // A slider keeps its value here while dragged and becomes one undo step once no control is active any more.
    auto const slider =
        [&](std::string const& label, char const* id, float& value, float low, float high, char const* format) {
            ImGui::TextDisabled("%s", label.c_str());
            ImGui::SetNextItemWidth(-1.0f);
            if (widgets::dragFloat(id, &value, low, high, format)) {
                mFollowDraft = {camera.id, follow};
            }
        };

    ImGui::BeginDisabled(camera.locked);
    std::array const styles{
        "playback.refactorEditor.details.followStyleBehind"_tr(),
        "playback.refactorEditor.details.followStyleShoulder"_tr(),
        "playback.refactorEditor.details.followStyleOrbit"_tr(),
        "playback.refactorEditor.details.followStyleTripod"_tr(),
        "playback.refactorEditor.details.followStyleFront"_tr(),
    };
    auto const current = static_cast<std::size_t>(follow.style);
    ImGui::TextDisabled("%s", "playback.refactorEditor.details.followStyle"_tr().c_str());
    ImGui::SetNextItemWidth(-1.0f);
    if (widgets::beginCombo("##follow-style", styles[current].c_str())) {
        for (std::size_t index = 0; index < styles.size(); ++index) {
            if (ImGui::Selectable(styles[index].c_str(), index == current)) {
                follow.style = static_cast<FollowStyle>(index);
                commit(follow);
            }
        }
        widgets::endCombo();
    }

    if (follow.style != FollowStyle::Tripod) {
        slider(
            "playback.refactorEditor.details.followDistance"_tr(),
            "##follow-distance",
            follow.distance,
            0.0f,
            FollowSettings::MaxDistance,
            "%.1f"
        );
        slider(
            "playback.refactorEditor.details.followHeight"_tr(),
            "##follow-height",
            follow.height,
            -FollowSettings::MaxHeight,
            FollowSettings::MaxHeight,
            "%.1f"
        );
    }
    if (follow.style == FollowStyle::Shoulder) {
        slider(
            "playback.refactorEditor.details.followSide"_tr(),
            "##follow-side",
            follow.side,
            -FollowSettings::MaxSide,
            FollowSettings::MaxSide,
            "%.2f"
        );
        widgets::itemTooltip("playback.refactorEditor.details.followSideHint"_tr().c_str());
    }
    if (follow.style == FollowStyle::Orbit) {
        slider(
            "playback.refactorEditor.details.followOrbitSpeed"_tr(),
            "##follow-orbit-speed",
            follow.orbitSpeed,
            -FollowSettings::MaxOrbitSpeed,
            FollowSettings::MaxOrbitSpeed,
            "%.0f°/s"
        );
        slider(
            "playback.refactorEditor.details.followOrbitStart"_tr(),
            "##follow-orbit-start",
            follow.orbitStart,
            -180.0f,
            180.0f,
            "%.0f°"
        );
        widgets::itemTooltip("playback.refactorEditor.details.followOrbitHint"_tr().c_str());
    }
    if (follow.style == FollowStyle::Tripod) {
        std::string const where = follow.hasTripod ? "playback.refactorEditor.details.followTripodAt"_tr(
                                                         static_cast<int>(std::floor(follow.tripod.x)),
                                                         static_cast<int>(std::floor(follow.tripod.y)),
                                                         static_cast<int>(std::floor(follow.tripod.z))
                                                     )
                                                   : "playback.refactorEditor.details.followTripodUnset"_tr();
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextDisabled("%s", where.c_str());
        ImGui::PopTextWrapPos();
        if (property::actionButton("playback.refactorEditor.details.followTripodSet"_tr().c_str())) {
            if (auto const view = keyframe::captureClientCamera()) {
                follow.tripod    = {view->x, view->y, view->z};
                follow.hasTripod = true;
                commit(follow);
            }
        }
        widgets::itemTooltip("playback.refactorEditor.details.followTripodHint"_tr().c_str());
    }
    slider(
        "playback.refactorEditor.details.followSmoothing"_tr(),
        "##follow-smoothing",
        follow.smoothing,
        0.0f,
        FollowSettings::MaxSmoothing,
        "%.2f s"
    );
    widgets::itemTooltip("playback.refactorEditor.details.followSmoothingHint"_tr().c_str());
    ImGui::EndDisabled();

    if (mFollowDraft && mFollowDraft->first == camera.id && !ImGui::IsAnyItemActive()) commit(mFollowDraft->second);
    property::endSection();
}

void DetailsPanel::drawLensSection(PanelContext const& ctx, state::editing::model::CameraEntity const& camera) {
    using editing::model::ShakeSettings;
    namespace Property = editing::model::CameraProperty;
    // A person track shows the followed player's own FOV unless it sets one; only keyframe tracks shake.
    bool const        person = camera.kind != editing::model::CameraTrackKind::Keyframe;
    std::string const title  = person ? "playback.refactorEditor.details.lens"_tr()
                                      : "playback.refactorEditor.details.lensAndShake"_tr();
    if (!property::beginSection((ICON_GRAPH "  " + title).c_str())) return;

    bool const draft      = mCameraDraft && mCameraDraft->first == camera.id;
    auto       properties = draft ? mCameraDraft->second : editing::model::cameraProperties(camera);
    auto const before     = properties;
    int const  tick       = ctx.state.currentTick;
    bool       clicked    = false;
    auto const row = [&](char const* id, char const* icon, std::string const& label, char const* name, float& value,
                         float low, float high, char const* format) {
        auto const result =
            keyframes::propertyRow(id, icon, label, properties.channels, name, value, tick, low, high, format);
        if (result.seek) ctx.commands.seekTo(*result.seek);
        // A diamond or arrow is a click, committed at once; a held field previews until it is let go.
        if (result.changed && !ImGui::IsAnyItemActive()) clicked = true;
    };

    auto const finish = [&] {
        auto const submit = [&](EditorActionType type, std::optional<editing::model::CameraProperties> edited) {
            EditorAction action{type};
            action.id               = camera.id;
            action.cameraProperties = std::move(edited);
            ctx.submitAction(std::move(action));
        };
        if (!(properties == before)) {
            mCameraDraft = std::pair{camera.id, properties};
            submit(EditorActionType::PreviewCameraProperties, properties);
        }
        // A click, or a field let go, becomes one undo step.
        if (mCameraDraft && mCameraDraft->first == camera.id && (clicked || !ImGui::IsAnyItemActive())) {
            submit(EditorActionType::SetCameraProperties, mCameraDraft->second);
            mCameraDraft.reset();
        }
        property::endSection();
    };

    ImGui::BeginDisabled(camera.locked);
    if (person
        && widgets::toggleRow(
            "##camera-override-fov",
            ICON_FOV,
            "playback.refactorEditor.details.overrideFov"_tr().c_str(),
            &properties.overrideFov,
            "playback.refactorEditor.details.overrideFovHint"_tr().c_str()
        )) {
        clicked = true;
    }
    ImGui::BeginDisabled(person && !properties.overrideFov);
    row("fov", ICON_FOV, "playback.refactorEditor.details.fov"_tr(), Property::Fov, properties.fov, 1.0f, 179.0f, "%.1f°");

    // A lens sets the FOV as typing it would: keyed at the playhead, and the value without keys. Its FOV depends on
    // the frame's shape, so the same lens frames a 9:16 shot as a camera turned upright would.
    float const aspect  = ctx.commands.videoAspectRatio();
    float const shown   = editing::model::channelValue(properties.channels, Property::Fov, tick, properties.fov);
    auto const  lens    = editing::model::matchingLens(shown, aspect);
    std::string const preview = lens ? "playback.refactorEditor.details.lensFocal"_tr(*lens)
                                     : "playback.refactorEditor.details.lensCustom"_tr();
    widgets::fieldLabel(ICON_CAMERA, "playback.refactorEditor.details.lensPreset"_tr().c_str());
    ImGui::SetNextItemWidth(-1.0f);
    if (widgets::beginCombo("##camera-lens", preview.c_str())) {
        for (int const focalLength : editing::model::LensFocalLengths) {
            std::string const label = "playback.refactorEditor.details.lensFocal"_tr(focalLength);
            if (ImGui::Selectable(label.c_str(), lens == focalLength)) {
                float const fov = editing::model::lensFov(static_cast<float>(focalLength), aspect);
                properties.fov  = fov;
                properties.channels[Property::Fov][tick].value = fov;
                clicked         = true;
            }
        }
        widgets::endCombo();
    }
    widgets::itemTooltip("playback.refactorEditor.details.lensHint"_tr().c_str());
    ImGui::EndDisabled();
    if (person) {
        ImGui::EndDisabled();
        finish();
        return;
    }

    // The shake keys as one: a shake key holds all five values, so the header carries the only diamond and an edit to
    // any of them keys the whole shake at the playhead.
    auto const staticOf = [&](std::string_view name) -> float& {
        if (name == Property::ShakeStrength) return properties.shakeStrength;
        if (name == Property::ShakeFrequency) return properties.shakeFrequency;
        if (name == Property::ShakePosition) return properties.shake.positionAmount;
        if (name == Property::ShakeRotation) return properties.shake.rotationAmount;
        return properties.shake.rollAmount;
    };
    auto const valueAt = [&](std::string const& name) {
        auto const channel = properties.channels.find(name);
        if (channel == properties.channels.end() || channel->second.empty()) return staticOf(name);
        return editing::model::sampleChannel(channel->second, tick).value_or(staticOf(name));
    };
    std::vector<std::string> const shakeNames(Property::ShakeMembers.begin(), Property::ShakeMembers.end());
    auto const header = keyframes::groupHeader(
        "shake",
        nullptr,
        "playback.refactorEditor.details.shake"_tr(),
        properties.channels,
        shakeNames,
        tick,
        valueAt
    );
    if (header.seek) ctx.commands.seekTo(*header.seek);
    if (header.changed && !ImGui::IsAnyItemActive()) clicked = true;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", "playback.refactorEditor.details.shakeHint"_tr().c_str());
    ImGui::PopTextWrapPos();
    auto const shakeField = [&](char const* id, char const* icon, std::string const& label, char const* name,
                                float low, float high, char const* format) {
        widgets::fieldLabel(icon, label.c_str());
        float value = valueAt(name);
        if (!widgets::dragFloat(id, &value, low, high, format)) return;
        // Keys every shake value at the playhead, the others as they stand there, so the shake stays one key.
        for (auto const& member : shakeNames) {
            float const keyed = member == name ? value : valueAt(member);
            properties.channels[member][tick].value = keyed;
        }
        staticOf(name) = value;
    };
    shakeField(
        "##shake-strength",
        ICON_ACTION_BAR,
        "playback.refactorEditor.details.shakeStrength"_tr(),
        Property::ShakeStrength,
        0.0f,
        ShakeSettings::MaxStrength,
        "%.2f"
    );
    shakeField(
        "##shake-frequency",
        ICON_GRAPH,
        "playback.refactorEditor.details.shakeFrequency"_tr(),
        Property::ShakeFrequency,
        ShakeSettings::MinFrequency,
        ShakeSettings::MaxFrequency,
        "%.2f Hz"
    );
    shakeField(
        "##shake-position",
        ICON_POSITION,
        "playback.refactorEditor.details.shakePosition"_tr(),
        Property::ShakePosition,
        0.0f,
        ShakeSettings::MaxPositionAmount,
        "%.2f"
    );
    shakeField(
        "##shake-rotation",
        ICON_ROTATE,
        "playback.refactorEditor.details.shakeRotation"_tr(),
        Property::ShakeRotation,
        0.0f,
        ShakeSettings::MaxRotationAmount,
        "%.1f°"
    );
    shakeField(
        "##shake-roll",
        ICON_ROTATE,
        "playback.refactorEditor.details.shakeRoll"_tr(),
        Property::ShakeRoll,
        0.0f,
        ShakeSettings::MaxRotationAmount,
        "%.1f°"
    );

    ImGui::TextDisabled("%s", "playback.refactorEditor.details.shakeSeed"_tr().c_str());
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputScalar("##shake-seed", ImGuiDataType_U32, &properties.shake.seed);
    widgets::itemTooltip("playback.refactorEditor.details.shakeSeedHint"_tr().c_str());
    if (property::actionButton("playback.refactorEditor.details.shakeNewSeed"_tr().c_str())) {
        properties.shake.seed = editing::model::randomShakeSeed();
        clicked               = true;
    }
    ImGui::EndDisabled();
    finish();
}

void DetailsPanel::drawOptiPistonSection() {
    // Absent OptiPiston means no section at all, not a disabled one.
    auto const piston = integration::optiPistonSettings();
    if (!piston) {
        mPistonDurationDraft.reset();
        return;
    }
    if (!property::beginSection("playback.refactorEditor.inspector.optiPiston"_tr().c_str())) return;

    bool enabled = piston->enabled;
    if (ImGui::Checkbox(("playback.refactorEditor.inspector.pistonEnabled"_tr() + "##set-piston").c_str(), &enabled))
        integration::setOptiPistonEnabled(enabled);

    ImGui::BeginDisabled(!piston->enabled);
    ImGui::TextUnformatted("playback.refactorEditor.inspector.pistonDuration"_tr().c_str());
    // Held locally while dragging so the config is written once, on release.
    float duration = mPistonDurationDraft.value_or(piston->durationTicks);
    ImGui::SetNextItemWidth(-1.0f);
    widgets::dragFloat(
        "##set-piston-duration",
        &duration,
        piston->minDurationTicks,
        piston->maxDurationTicks,
        "%.2f gt"
    );
    if (ImGui::IsItemActive()) mPistonDurationDraft = duration;
    if (ImGui::IsItemDeactivatedAfterEdit()) integration::setOptiPistonDuration(duration);
    if (!ImGui::IsItemActive()) mPistonDurationDraft.reset();
    ImGui::EndDisabled();
    ImGui::TextDisabled("%s", "playback.refactorEditor.inspector.optiPistonHint"_tr().c_str());
    property::endSection();
}

void DetailsPanel::drawShaderSection(PanelContext const& ctx) {
    if (!ctx.state.project) return;
    auto const& packName = ctx.commands.renderShaderPack();
    auto const* pack     = ctx.commands.renderShaderPackInfo();
    if (packName.empty() || !pack) return;
    if (!property::beginSection("playback.refactorEditor.inspector.shader"_tr().c_str())) return;

    ImGui::TextDisabled("%s", packName.c_str());
    auto const&                               world   = ctx.state.project->world;
    auto const                                project = world.shaderOptions.find(packName);
    static std::map<std::string, std::string> const none;
    auto const& projectValues = project != world.shaderOptions.end() ? project->second : none;
    auto const  packKey       = [&](std::string const& name) {
        auto const parts = editing::model::shaderChannelParts(name);
        return parts && parts->first == packName;
    };
    bool const keyed = std::ranges::any_of(world.channels, [&](auto const& entry) { return packKey(entry.first); });
    if ((!projectValues.empty() || keyed)
        && property::actionButton("playback.refactorEditor.inspector.shaderReset"_tr().c_str())) {
        auto edited = world;
        edited.shaderOptions.erase(packName);
        std::erase_if(edited.channels, [&](auto const& entry) { return packKey(entry.first); });
        EditorAction action{EditorActionType::SetWorldSettings};
        action.worldSettings = std::move(edited);
        ctx.submitAction(std::move(action));
    }
    drawShaderTemplates(ctx, *pack, packName, projectValues);
    drawShaderScreen(ctx, *pack, "", projectValues, 0);
    ImGui::PushTextWrapPos(0.0f);
    ImGui::TextDisabled("%s", "playback.refactorEditor.inspector.shaderHint"_tr().c_str());
    ImGui::PopTextWrapPos();
    property::endSection();
}

void DetailsPanel::drawShaderScreen(
    PanelContext const&                       ctx,
    integration::ShaderPackInfo const&        pack,
    std::string const&                        screen,
    std::map<std::string, std::string> const& projectValues,
    int                                       depth
) {
    auto const entries = pack.screens.find(screen);
    // A pack's menu nests a few levels at most; this stops a screen that lists itself.
    if (entries == pack.screens.end() || depth > 8) return;
    auto const& packName = ctx.commands.renderShaderPack();
    auto const& user     = ctx.commands.userShaderOptions();
    auto const& world    = ctx.state.project->world;
    int const   tick     = ctx.state.currentTick;
    auto const  submit   = [&](editing::model::WorldSettings edited) {
        EditorAction action{EditorActionType::SetWorldSettings};
        action.worldSettings = std::move(edited);
        ctx.submitAction(std::move(action));
    };
    // Playback's value for one option; nullopt hands it back to the user's own, keys and all. A keyed option keys the
    // value at the playhead.
    auto const set = [&](std::string const& name, integration::ShaderOption const& option,
                         std::optional<std::string> value) {
        auto       edited  = world;
        auto const channel = editing::model::shaderChannelName(packName, name);
        if (value && editing::model::hasKeys(edited.channels, channel)) {
            auto const key = integration::shaderKeyValue(option, *value);
            if (!key) return;
            edited.channels[channel][tick].value = *key;
            submit(std::move(edited));
            return;
        }
        auto& values = edited.shaderOptions[packName];
        if (value) values.insert_or_assign(name, std::move(*value));
        else values.erase(name);
        if (values.empty()) edited.shaderOptions.erase(packName);
        if (!value) edited.channels.erase(channel);
        submit(std::move(edited));
    };

    for (auto const& entry : entries->second) {
        if (entry.size() > 2 && entry.front() == '[' && entry.back() == ']') {
            auto const sub = entry.substr(1, entry.size() - 2);
            if (ImGui::TreeNode((pack.text("screen." + sub, sub) + "##shader-screen-" + sub).c_str())) {
                drawShaderScreen(ctx, pack, sub, projectValues, depth + 1);
                ImGui::TreePop();
            }
            continue;
        }
        auto const* option = pack.option(entry);
        if (!option) continue;

        auto const channelName = editing::model::shaderChannelName(packName, entry);
        auto const keys        = world.channels.find(channelName);
        bool const keyed       = keys != world.channels.end() && !keys->second.empty();
        auto const projectValue = projectValues.find(entry);
        auto const userValue    = user.find(entry);
        bool const ours         = keyed || projectValue != projectValues.end();
        // A keyed option shows its value at the playhead.
        auto const value = keyed ? integration::shaderValueAtKey(
                                       *option,
                                       editing::model::sampleChannel(keys->second, tick).value_or(0.0f)
                                   )
                         : projectValue != projectValues.end() ? projectValue->second
                         : userValue != user.end()             ? userValue->second
                                                               : option->defaultValue;
        // Options the project sets or keys are marked; right-clicking one hands it back to the user's own value.
        auto const label   = (ours ? "* " : "") + pack.text("option." + entry, entry);
        auto const comment = pack.text("option." + entry + ".comment", "");
        auto const menu    = [&] {
            if (!comment.empty()) widgets::itemTooltip(comment.c_str());
            if (ours && ImGui::BeginPopupContextItem("##reset")) {
                if (ImGui::MenuItem("playback.refactorEditor.inspector.shaderResetOption"_tr().c_str())) {
                    set(entry, *option, std::nullopt);
                }
                ImGui::EndPopup();
            }
        };
        // The diamond keys the value shown; its key holds the value as shaderKeyValue encodes it.
        auto const keyRow = [&](std::string const* rowLabel, std::string const& shownValue) {
            editing::model::ValueChannels channels;
            if (keyed) channels.emplace(channelName, keys->second);
            auto const result = keyframes::keyHeader(
                "key",
                rowLabel,
                channels,
                channelName,
                tick,
                integration::shaderKeyValue(*option, shownValue).value_or(0.0f)
            );
            if (result.seek) ctx.commands.seekTo(*result.seek);
            if (!result.changed) return;
            auto edited = world;
            edited.channels.erase(channelName);
            if (auto kept = channels.find(channelName); kept != channels.end()) {
                edited.channels.insert_or_assign(channelName, std::move(kept->second));
            }
            submit(std::move(edited));
        };
        ImGui::PushID(entry.c_str());
        if (option->toggle) {
            bool on = value == "true";
            if (ImGui::Checkbox(label.c_str(), &on)) set(entry, *option, on ? "true" : "false");
            menu();
            keyRow(nullptr, value);
        } else {
            auto const current = std::ranges::find(option->values, value);
            int index = current != option->values.end() ? static_cast<int>(current - option->values.begin()) : 0;
            keyRow(&label, option->values[index]);
            if (mShaderSliderDraft && mShaderSliderDraft->first == entry) index = mShaderSliderDraft->second;
            auto const shown = pack.text("value." + entry + "." + option->values[index], option->values[index]);
            ImGui::SetNextItemWidth(-1.0f);
            if (option->slider) {
                // ImGui reads the format as printf; the value's own text is shown as it is.
                std::string format;
                for (char ch : shown) format += ch == '%' ? std::string("%%") : std::string(1, ch);
                int const last = static_cast<int>(option->values.size()) - 1;
                if (widgets::dragInt("##value", &index, 0, last, format.c_str())) {
                    mShaderSliderDraft = {entry, index};
                }
                if (ImGui::IsItemDeactivated()) {
                    if (mShaderSliderDraft && mShaderSliderDraft->first == entry
                        && option->values[mShaderSliderDraft->second] != value) {
                        set(entry, *option, option->values[mShaderSliderDraft->second]);
                    }
                    mShaderSliderDraft.reset();
                }
            } else if (widgets::beginCombo("##value", shown.c_str())) {
                for (auto const& candidate : option->values) {
                    auto const text = pack.text("value." + entry + "." + candidate, candidate);
                    if (ImGui::Selectable(text.c_str(), candidate == value) && candidate != value) {
                        set(entry, *option, candidate);
                    }
                }
                widgets::endCombo();
            }
            menu();
        }
        ImGui::PopID();
    }
}

void DetailsPanel::drawShaderTemplates(
    PanelContext const&                       ctx,
    integration::ShaderPackInfo const&        pack,
    std::string const&                        packName,
    std::map<std::string, std::string> const& projectValues
) {
    namespace fs     = std::filesystem;
    auto const  dir  = utils::PathUtils::getShaderTemplatesDir() / utf8Path(packName);
    auto const& user = ctx.commands.userShaderOptions();
    // The user's value for an option, or the pack's default when Arke has none saved.
    auto const userValue = [&](std::string const& name, integration::ShaderOption const& option) {
        auto const found = user.find(name);
        return found != user.end() ? found->second : option.defaultValue;
    };

    ImGui::SetNextItemWidth(-1.0f);
    if (widgets::beginCombo(
            "##shader-template",
            "playback.refactorEditor.inspector.shaderTemplateSelect"_tr().c_str()
        )) {
        std::vector<fs::path> files;
        std::error_code       ec;
        for (auto it = fs::directory_iterator(dir, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            if (it->is_regular_file(ec) && it->path().extension() == ".txt") files.push_back(it->path());
        }
        std::ranges::sort(files);
        if (files.empty()) {
            ImGui::TextDisabled("%s", "playback.refactorEditor.inspector.shaderTemplateNone"_tr().c_str());
        }
        for (auto const& file : files) {
            auto const stem = file.stem().u8string();
            if (!ImGui::Selectable(std::string(stem.begin(), stem.end()).c_str())) continue;
            // Only values that differ from the user's own are the project's, as Use my Arke settings leaves them.
            std::map<std::string, std::string> values;
            for (auto const& [name, value] : readShaderTemplate(file)) {
                auto const* option = pack.option(name);
                if (option && value != userValue(name, *option)) values.insert_or_assign(name, value);
            }
            auto edited = ctx.state.project->world;
            if (values.empty()) edited.shaderOptions.erase(packName);
            else edited.shaderOptions.insert_or_assign(packName, std::move(values));
            EditorAction action{EditorActionType::SetWorldSettings};
            action.worldSettings = std::move(edited);
            ctx.submitAction(std::move(action));
        }
        widgets::endCombo();
    }

    auto const title = "playback.refactorEditor.inspector.shaderTemplateCreate"_tr() + "###shader-template-create";
    if (property::actionButton("playback.refactorEditor.inspector.shaderTemplateCreate"_tr().c_str())) {
        mShaderTemplateName = {};
        ImGui::OpenPopup(title.c_str());
    }
    if (!ImGui::BeginPopupModal(title.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
    ImGui::TextUnformatted("playback.refactorEditor.inspector.shaderTemplateName"_tr().c_str());
    if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
    ImGui::SetNextItemWidth(320.0f);
    bool const entered = ImGui::InputText(
        "##name",
        mShaderTemplateName.data(),
        mShaderTemplateName.size(),
        ImGuiInputTextFlags_EnterReturnsTrue
    );
    auto const      name = templateFileName(mShaderTemplateName.data());
    std::error_code ec;
    if (!name.empty() && fs::exists(dir / utf8Path(name + ".txt"), ec)) {
        ImGui::TextDisabled("%s", "playback.refactorEditor.inspector.shaderTemplateOverwrite"_tr().c_str());
    }
    ImGui::BeginDisabled(name.empty());
    bool const ok = ImGui::Button("playback.refactorEditor.inspector.shaderTemplateOk"_tr().c_str()) || entered;
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("playback.refactorEditor.inspector.shaderTemplateCancel"_tr().c_str())) {
        ImGui::CloseCurrentPopup();
    }
    if (ok && !name.empty()) {
        // The values in effect: the user's own with the project's over them, for every option the pack declares.
        std::string text;
        for (auto const& [option, info] : pack.options) {
            auto const ours = projectValues.find(option);
            text += option + "=" + (ours != projectValues.end() ? ours->second : userValue(option, info)) + "\n";
        }
        fs::create_directories(dir, ec);
        std::ofstream(dir / utf8Path(name + ".txt"), std::ios::binary | std::ios::trunc) << text;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace playback::editor::ui
