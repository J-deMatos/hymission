#pragma once

#include <functional>
#include <string>
#include <vector>
#include <hyprland/src/defines.hpp>
#include <hyprland/src/render/Framebuffer.hpp>

namespace hymission {

// offscreen_animation = "smoke": a fading preview dissolves into rising smoke
// instead of fading evenly. Like StageEdgeEffect, each native draw of the window
// goes into a transparent monitor-sized scratch layer inside the current pass,
// and a shader (smoke_shader.hpp) composites that layer onto the output. Nothing
// is cached between frames and no client or compositor state is changed.
class SmokeEffect {
  public:
    struct Params {
        CBox  rect;              // the window's preview, monitor pixels (damage space)
        float progress = 0.0F;   // 0: intact, 1: fully dissolved
        float seed = 0.0F;       // per-window noise offset, so windows differ
        float rise = 0.35F;      // how far the smoke rises, in window heights
        float turbulence = 1.0F; // sideways swirl
        float density = 0.5F;    // opacity of the rising haze
        float grain = 1.0F;      // noise feature size: larger means bigger patches
    };

    ~SmokeEffect();
    // Draws one native layer of the window: drawLayer(damage) must draw it into
    // the currently bound framebuffer, limited to `damage`. Returns false, having
    // drawn nothing, when the effect is unavailable; the caller then draws natively.
    bool draw(const PHLMONITOR& monitor, const Params& params, const std::function<void(const CRegion&)>& drawLayer);
    // False once shader or buffer setup has failed (GLES2, unsupported format).
    bool available() const { return m_error.empty(); }
    const std::string& error() const { return m_error; }
    void reset();

  private:
    struct Buffer {
        PHLMONITORREF            monitor;
        SP<Render::IFramebuffer> framebuffer;
    };
    std::vector<Buffer> m_buffers;
    GLuint              m_program = 0;
    GLuint              m_vao = 0;
    GLuint              m_noise = 0; // precomputed fractal noise for the shader
    struct Uniforms {
        GLint texture = -1, mirror = -1, hasMirror = -1, size = -1, axisX = -1, axisY = -1, invX = -1, invY = -1, rect = -1, sample = -1, sampleFB = -1,
              progress = -1, seed = -1, rise = -1, turbulence = -1, density = -1, grain = -1, noise = -1;
    } m_uniforms;
    std::string m_error;

    bool                     ensureShader();
    SP<Render::IFramebuffer> bufferFor(const PHLMONITOR& monitor, const SP<Render::IFramebuffer>& destination);
};

} // namespace hymission
