#include "BlurEffects.h"

#include "playback/editor/graphics/CameraRenderHooks.h"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <mutex>
#include <optional>

namespace playback::editor::graphics {
namespace {

using state::editing::model::OverlayItem;
using state::editing::model::OverlayKind;

std::mutex gMutex;
// Swapped whole, so a frame copies a pointer rather than the layers.
std::shared_ptr<std::vector<OverlayItem> const> gLayers;
double                                          gFallbackTick{};
float                                           gPreviewAspect{16.0f / 9.0f};
std::optional<float>                            gExportAspect;

// A colour temperature as linear RGB (Tanner Helland's fit of the Planckian locus, in sRGB, then linearised),
// scaled so 6500 K is white (1, 1, 1).
std::array<float, 3> kelvinColour(float kelvin) {
    auto const fit = [](double kelvinValue) {
        double const t = std::clamp(kelvinValue, 1000.0, 40000.0) / 100.0;
        double const r = t <= 66.0 ? 255.0 : 329.698727446 * std::pow(t - 60.0, -0.1332047592);
        double const g = t <= 66.0 ? 99.4708025861 * std::log(t) - 161.1195681661
                                   : 288.1221695283 * std::pow(t - 60.0, -0.0755148492);
        double const b = t >= 66.0 ? 255.0 : t <= 19.0 ? 0.0 : 138.5177312231 * std::log(t - 10.0) - 305.0447927307;
        auto const linear = [](double value) { return std::pow(std::clamp(value, 0.0, 255.0) / 255.0, 2.2); };
        return std::array{linear(r), linear(g), linear(b)};
    };
    static auto const white  = fit(6500.0);
    auto const        colour = fit(static_cast<double>(kelvin));
    return {
        static_cast<float>(colour[0] / white[0]),
        static_cast<float>(colour[1] / white[1]),
        static_cast<float>(colour[2] / white[2]),
    };
}

// A light block's glow in the frame, from where the camera projection puts its block: centred on the block, as wide
// as the light's reach (its level in blocks). The frame is the largest centred rectangle of `frameAspect` inside a
// texture of `textureAspect`, whose NDC the projection spans. Nullopt when the block is behind the camera.
std::optional<BlurPass> lightGlow(
    OverlayItem const&            layer,
    double                        tick,
    RenderCameraProjection const& projection,
    float                         textureAspect,
    float                         frameAspect
) {
    auto const block = state::editing::model::lightBlockAt(layer, tick);
    if (!block) return std::nullopt;
    auto const  item = state::editing::model::overlayAt(layer, tick);
    float const glow = std::isfinite(item.light.glow) ? std::clamp(item.light.glow, 0.0f, 1.0f) : 0.0f;
    if (glow <= 0.0f) return std::nullopt;

    double const nearW = std::max(0.001, static_cast<double>(projection.nearClipW));
    // Texture UV (v down), or nullopt behind the near plane.
    auto const project = [&](::glm::dvec3 point) -> std::optional<::glm::dvec2> {
        ::glm::dvec4 const clip = projection.viewProjection * ::glm::dvec4{point, 1.0};
        if (!std::isfinite(clip.w) || clip.w < nearW) return std::nullopt;
        ::glm::dvec2 const uv{clip.x / clip.w * 0.5 + 0.5, 0.5 - clip.y / clip.w * 0.5};
        if (!std::isfinite(uv.x) || !std::isfinite(uv.y)) return std::nullopt;
        return uv;
    };
    ::glm::dvec3 const centre{block->x + 0.5, block->y + 0.5, block->z + 0.5};
    auto const         middle = project(centre);
    if (!middle) return std::nullopt;
    // The reach on screen: the longest of the projected world axes, in texture heights.
    double const reach  = static_cast<double>(block->level);
    double       radius = 0.0;
    for (::glm::dvec3 const axis : {::glm::dvec3{1, 0, 0}, ::glm::dvec3{0, 1, 0}, ::glm::dvec3{0, 0, 1}}) {
        if (auto const edge = project(centre + axis * reach)) {
            radius = std::max(radius, std::hypot((edge->x - middle->x) * textureAspect, edge->y - middle->y));
        }
    }
    if (!(radius > 0.0)) return std::nullopt;

    bool const   wider       = textureAspect > frameAspect;
    double const frameWidth  = wider ? frameAspect / textureAspect : 1.0;
    double const frameHeight = wider ? 1.0 : textureAspect / frameAspect;
    BlurPass     pass;
    pass.light   = true;
    pass.centreX = static_cast<float>((middle->x - (1.0 - frameWidth) * 0.5) / frameWidth);
    pass.centreY = static_cast<float>((middle->y - (1.0 - frameHeight) * 0.5) / frameHeight);
    pass.width   = static_cast<float>(radius * 2.0 / frameHeight);
    pass.height  = pass.width;
    pass.level   = glow * static_cast<float>(block->level) / state::editing::model::LightSettings::MaxLevel;
    auto const temperature = kelvinColour(item.light.kelvin);
    std::copy(temperature.begin(), temperature.end(), pass.colour);
    return pass;
}

} // namespace

void setBlurLayers(std::vector<OverlayItem> layers) {
    std::erase_if(layers, [](OverlayItem const& item) {
        return item.kind != OverlayKind::Blur && item.kind != OverlayKind::Light;
    });
    auto shared = layers.empty() ? nullptr : std::make_shared<std::vector<OverlayItem> const>(std::move(layers));
    std::scoped_lock lock(gMutex);
    gLayers = std::move(shared);
}

void setBlurFallbackTick(double tick) {
    std::scoped_lock lock(gMutex);
    gFallbackTick = tick;
}

void setBlurPreviewAspect(float aspect) {
    if (!(aspect > 0.0f)) return;
    std::scoped_lock lock(gMutex);
    gPreviewAspect = aspect;
}

void setBlurExportAspect(std::optional<float> aspect) {
    std::scoped_lock lock(gMutex);
    gExportAspect = aspect && *aspect > 0.0f ? aspect : std::nullopt;
}

std::vector<BlurPass> currentBlurPasses(float textureAspect) {
    std::shared_ptr<std::vector<OverlayItem> const> layers;
    double                                          tick{};
    float                                           frameAspect{};
    {
        std::scoped_lock lock(gMutex);
        layers      = gLayers;
        tick        = gFallbackTick;
        frameAspect = gExportAspect.value_or(gPreviewAspect);
    }
    if (!layers) return {};
    auto const projection = currentRenderCameraProjection();
    if (projection && projection->sampleTime) tick = static_cast<double>(projection->sampleTime->value());

    std::vector<BlurPass> passes;
    for (auto const& layer : *layers) {
        if (layer.kind == OverlayKind::Light) {
            if (!projection || !(textureAspect > 0.0f)) continue;
            if (auto const glow = lightGlow(layer, tick, *projection, textureAspect, frameAspect)) passes.push_back(*glow);
            continue;
        }
        float const fade = layer.fadeAt(tick);
        if (fade <= 0.0f) continue;
        auto const  item = state::editing::model::overlayAt(layer, tick);
        float const mix  = std::clamp(item.transform.opacity, 0.0f, 1.0f) * fade;
        if (mix <= 0.0f) continue;
        auto const& blur   = item.blur;
        bool const  radial = blur.style == state::editing::model::BlurStyle::Radial;
        float const amount = std::clamp(blur.amount, 0.0f, radial ? 1.0f : 0.5f);
        if (amount <= 0.0f) continue;
        passes.push_back({
            blur.style,
            amount,
            blur.angle,
            item.transform.x,
            item.transform.y,
            std::max(0.0f, item.transform.width),
            std::max(0.0f, item.transform.height),
            item.transform.rotation,
            std::max(0.0f, blur.feather),
            blur.area,
            blur.invert,
            mix,
        });
    }
    return passes;
}

float blurFrameAspect() {
    std::scoped_lock lock(gMutex);
    return gExportAspect.value_or(gPreviewAspect);
}

} // namespace playback::editor::graphics
