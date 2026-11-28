#include "smoke_effect.hpp"
#include "smoke_shader.hpp"
#include "stage_edge_shader.hpp"
#include "stage_edge_native_framebuffer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include <hyprland/src/debug/log/Logger.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprutils/utils/ScopeGuard.hpp>

#include "gl_state.hpp"
#include "render_context.hpp"

namespace hymission {

namespace {
using Render::GL::g_pHyprOpenGL;

bool hyprlandContextCurrent() {
    return g_pHyprOpenGL && eglGetCurrentContext() != EGL_NO_CONTEXT && eglGetCurrentContext() == g_pHyprOpenGL->m_eglContext;
}

// Four independent channels of tileable 4-octave value noise (8 lattice cells per
// tile at the base octave), sampled by smoke_shader.hpp instead of computing
// fractal noise per pixel: a few texture lookups replace ~130 hashes.
std::vector<uint8_t> smokeNoise(int size) {
    const auto lattice = [](uint32_t x, uint32_t y, uint32_t salt) {
        uint32_t h = x * 374761393U + y * 668265263U + salt * 2246822519U;
        h = (h ^ (h >> 13)) * 1274126177U;
        return static_cast<float>((h ^ (h >> 16)) & 0xFFFFU) / 65535.0F;
    };
    const auto smooth = [](float t) { return t * t * (3.0F - 2.0F * t); };
    std::vector<uint8_t> pixels(static_cast<std::size_t>(size) * size * 4);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            for (uint32_t channel = 0; channel < 4; ++channel) {
                float value = 0.0F, amplitude = 0.5F, total = 0.0F;
                for (int octave = 0; octave < 4; ++octave) {
                    const int   cells = 8 << octave;
                    const float fx = (x + 0.5F) * cells / size;
                    const float fy = (y + 0.5F) * cells / size;
                    const int   ix = static_cast<int>(std::floor(fx));
                    const int   iy = static_cast<int>(std::floor(fy));
                    const float ux = smooth(fx - ix), uy = smooth(fy - iy);
                    const auto  at = [&](int i, int j) {
                        return lattice(static_cast<uint32_t>((i % cells + cells) % cells), static_cast<uint32_t>((j % cells + cells) % cells), channel * 16 + octave);
                    };
                    const float top = at(ix, iy) + (at(ix + 1, iy) - at(ix, iy)) * ux;
                    const float bottom = at(ix, iy + 1) + (at(ix + 1, iy + 1) - at(ix, iy + 1)) * ux;
                    value += amplitude * (top + (bottom - top) * uy);
                    total += amplitude;
                    amplitude *= 0.5F;
                }
                pixels[(static_cast<std::size_t>(y) * size + x) * 4 + channel] = static_cast<uint8_t>(std::lround(std::clamp(value / total, 0.0F, 1.0F) * 255.0F));
            }
        }
    }
    return pixels;
}

// Smallest whole-pixel box containing `box`.
CBox outwardPixels(const CBox& box) {
    const double x = std::floor(box.x);
    const double y = std::floor(box.y);
    return CBox{x, y, std::ceil(box.x + box.w) - x, std::ceil(box.y + box.h) - y};
}
} // namespace

SmokeEffect::~SmokeEffect() { reset(); }

void SmokeEffect::reset() {
    if (g_pHyprOpenGL)
        g_pHyprOpenGL->makeEGLCurrent();
    m_buffers.clear();
    if (m_program)
        glDeleteProgram(m_program);
    if (m_vao)
        glDeleteVertexArrays(1, &m_vao);
    if (m_noise)
        glDeleteTextures(1, &m_noise);
    m_program = m_vao = m_noise = 0;
    m_uniforms = {};
    m_error.clear();
}

bool SmokeEffect::ensureShader() {
    if (!hyprlandContextCurrent())
        return false;
    if (m_program)
        return true;
    if (!m_error.empty())
        return false;
    if (legacyGLES2Renderer()) {
        m_error = "GLES2 renderer: the smoke shader needs GLES3";
        LOG(Log::ERR, "[hymission] smoke animation unavailable; previews fade instead: {}", m_error);
        return false;
    }
    GLState    restore;
    const auto vertex = compileGLShader(GL_VERTEX_SHADER, stage::edgeVertexShader, m_error);
    const auto fragment = compileGLShader(GL_FRAGMENT_SHADER, smoke::fragmentShader, m_error);
    if (vertex && fragment) {
        m_program = glCreateProgram();
        glAttachShader(m_program, vertex);
        glAttachShader(m_program, fragment);
        glLinkProgram(m_program);
        GLint linked = 0;
        glGetProgramiv(m_program, GL_LINK_STATUS, &linked);
        if (!linked) {
            char message[1024]{};
            glGetProgramInfoLog(m_program, sizeof(message), nullptr, message);
            m_error = message;
            glDeleteProgram(m_program);
            m_program = 0;
        } else {
            glGenVertexArrays(1, &m_vao);
            constexpr int noiseSize = 256;
            const auto    noise = smokeNoise(noiseSize);
            glGenTextures(1, &m_noise);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, m_noise);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, noiseSize, noiseSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, noise.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            const auto location = [&](const char* name) { return glGetUniformLocation(m_program, name); };
            m_uniforms = {location("uTexture"), location("uMirror"),    location("uHasMirror"), location("uSize"),     location("uAxisX"), location("uAxisY"),
                          location("uInvX"),    location("uInvY"),      location("uRect"),      location("uSample"),   location("uSampleFB"), location("uProgress"),
                          location("uSeed"),    location("uRise"),      location("uTurbulence"), location("uDensity"), location("uGrain"),
                          location("uNoise")};
        }
    }
    if (vertex)
        glDeleteShader(vertex);
    if (fragment)
        glDeleteShader(fragment);
    if (!m_program) {
        if (m_error.empty())
            m_error = "could not create the smoke shader";
        LOG(Log::ERR, "[hymission] smoke animation unavailable; previews fade instead: {}", m_error);
    }
    return m_program != 0;
}

SP<Render::IFramebuffer> SmokeEffect::bufferFor(const PHLMONITOR& monitor, const SP<Render::IFramebuffer>& destination) {
    if (!monitor || !destination || !hyprlandContextCurrent())
        return nullptr;
    const auto destinationMirror = destination->getMirrorTexture();
    const auto format = stage::edgeAlphaFormat(destination->m_drmFormat);
    const auto mirrorFormat = destinationMirror ? stage::edgeAlphaFormat(destinationMirror->m_drmFormat) : 0;
    const auto fail = [&]() -> SP<Render::IFramebuffer> {
        if (m_error.empty()) {
            m_error = "unsupported or unavailable output framebuffer";
            LOG(Log::ERR, "[hymission] smoke animation unavailable; previews fade instead: {} (format {}, mirror {})", m_error, destination->m_drmFormat,
                destinationMirror ? destinationMirror->m_drmFormat : 0);
        }
        return nullptr;
    };
    if (!format || (destinationMirror && !mirrorFormat) || !std::isfinite(monitor->m_pixelSize.x) || !std::isfinite(monitor->m_pixelSize.y) ||
        monitor->m_pixelSize.x < 1 || monitor->m_pixelSize.y < 1)
        return fail();
    if (std::ranges::any_of(m_buffers, [](const Buffer& b) { return b.monitor.expired(); })) {
        GLState restore;
        std::erase_if(m_buffers, [](const Buffer& b) { return b.monitor.expired(); });
    }
    auto it = std::ranges::find_if(m_buffers, [&](const Buffer& b) { return b.monitor == monitor; });
    if (it == m_buffers.end()) {
        m_buffers.push_back({monitor, nullptr});
        it = std::prev(m_buffers.end());
    }
    auto&      fb = it->framebuffer;
    const auto oldMirror = fb ? fb->getMirrorTexture() : nullptr;
    if (!fb || fb->m_size != monitor->m_pixelSize || fb->m_drmFormat != format || (oldMirror ? oldMirror->m_drmFormat : 0) != mirrorFormat) {
        // Only an allocation needs GL limits queried and bindings restored.
        GLState restore;
        GLint   maxSize = 0;
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxSize);
        if (monitor->m_pixelSize.x > maxSize || monitor->m_pixelSize.y > maxSize)
            return fail();
        // Replace the whole attachment set when the output size or format changes.
        fb.reset();
        auto candidate = makeShared<stage::EdgeFramebuffer>(mirrorFormat);
        if (!candidate->alloc(static_cast<int>(monitor->m_pixelSize.x), static_cast<int>(monitor->m_pixelSize.y), format))
            return fail();
        fb = candidate;
    }
    fb->setImageDescription(destination->imageDescription());
    if (destinationMirror)
        fb->getMirrorTexture()->m_imageDescription = destinationMirror->m_imageDescription;
    return fb;
}

bool SmokeEffect::draw(const PHLMONITOR& monitor, const Params& params, const std::function<void(const CRegion&)>& drawLayer) {
    const auto& r = params.rect;
    if (!monitor || !(r.w >= 1.0) || !(r.h >= 1.0) || !std::isfinite(r.x) || !std::isfinite(r.y))
        return false;

    // Framebuffer pixels -> monitor pixels (damage space), as an affine map, and
    // its inverse for sampling the layer at displaced monitor positions. CBox's
    // dimensions are the input extent, matching native damage/scissor transforms.
    const auto transform = Math::wlTransformToHyprutils(monitor->m_transform);
    const auto map = [&](double x, double y) { return CBox{x, y, 0, 0}.transform(transform, monitor->m_pixelSize.x, monitor->m_pixelSize.y).pos(); };
    const auto origin = map(0, 0);
    const auto axisX = map(1, 0) - origin;
    const auto axisY = map(0, 1) - origin;
    const double det = axisX.x * axisY.y - axisY.x * axisX.y;
    if (std::abs(det) < 1e-9)
        return false;
    const double inv00 = axisY.y / det, inv01 = -axisY.x / det, inv10 = -axisX.y / det, inv11 = axisX.x / det;

    auto&      state = renderContext().m_data;
    const auto destination = state.currentFB;
    if (!destination || !ensureShader())
        return false;
    const auto fb = bufferFor(monitor, destination);
    if (!fb)
        return false;

    // The smoke drifts up to (rise + 0.2 turbulence) window heights above the
    // window and 0.4 turbulence to either side; the haze reaches a little further.
    const double     rise = std::clamp(params.rise, 0.0F, 4.0F);
    const double     turbulence = std::clamp(params.turbulence, 0.0F, 4.0F);
    const CBox       output{{}, monitor->m_transformedSize};
    const double     up = r.h * (rise + 0.2 * turbulence + 0.1);
    const double     side = r.h * (0.4 * turbulence + 0.12);
    const double     down = r.h * (0.2 * turbulence + 0.05);
    const CBox       reach = outwardPixels(CBox{r.x - side, r.y - up, r.w + side * 2, r.h + up + down}).intersection(output);
    // Popups and subsurfaces may reach slightly past the window.
    const double     margin = r.h * 0.1 + 8.0;
    const CBox       sample = outwardPixels(CBox{r.x - margin, r.y - margin, r.w + margin * 2, r.h + margin * 2}).intersection(output);
    const CRegion    outputDamage = state.damage.copy().intersect(reach);
    if (reach.empty() || sample.empty() || outputDamage.empty())
        return true; // nothing of this layer is repainted this frame

    {
        // Bind through the renderer only: it caches the bound framebuffer, so a
        // raw GL rebind here would leave it believing the scratch layer is still
        // bound and send the window's draw straight to the output.
        const auto previousDamage = state.damage;
        const auto previousClip = state.clipBox;
        g_pHyprRenderer->bindFB(renderContext(), fb);
        Hyprutils::Utils::CScopeGuard restore{[&] {
            state.damage = previousDamage;
            state.clipBox = previousClip;
            g_pHyprRenderer->bindFB(renderContext(), destination);
        }};
        {
            // Clear the sample area of the scratch layer; restore the scissor after.
            GLint      scissorBox[4];
            const bool scissoring = glIsEnabled(GL_SCISSOR_TEST);
            glGetIntegerv(GL_SCISSOR_BOX, scissorBox);
            g_pHyprOpenGL->scissor(renderContext(), sample, true);
            const GLfloat transparent[4] = {0, 0, 0, 0};
            glClearBufferfv(GL_COLOR, 0, transparent);
            if (fb->getMirrorTexture())
                glClearBufferfv(GL_COLOR, 1, transparent);
            g_pHyprOpenGL->scissor(renderContext(), CBox{scissorBox[0], scissorBox[1], scissorBox[2], scissorBox[3]}, false);
            if (!scissoring)
                g_pHyprOpenGL->disableScissor();
        }
        state.damage = CRegion{sample};
        state.clipBox = sample;
        drawLayer(CRegion{sample});
    }

    GLState restoreGL;
    glUseProgram(m_program);
    glBindVertexArray(m_vao);
    glActiveTexture(GL_TEXTURE0);
    fb->getTexture()->bind();
    const auto mirror = fb->getMirrorTexture();
    if (mirror) {
        glActiveTexture(GL_TEXTURE1);
        mirror->bind();
    }
    const auto& u = m_uniforms;
    glUniform1i(u.texture, 0);
    glUniform1i(u.mirror, 1);
    glUniform1i(u.hasMirror, mirror ? 1 : 0);
    glUniform2f(u.size, monitor->m_pixelSize.x, monitor->m_pixelSize.y);
    glUniform3f(u.axisX, axisX.x, axisY.x, origin.x);
    glUniform3f(u.axisY, axisX.y, axisY.y, origin.y);
    glUniform3f(u.invX, inv00, inv01, -(inv00 * origin.x + inv01 * origin.y));
    glUniform3f(u.invY, inv10, inv11, -(inv10 * origin.x + inv11 * origin.y));
    glUniform4f(u.rect, r.x, r.y, r.w, r.h);
    glUniform4f(u.sample, sample.x, sample.y, sample.w, sample.h);
    auto sampleFB = sample.copy().transform(Math::wlTransformToHyprutils(Math::invertTransform(monitor->m_transform)), monitor->m_transformedSize.x,
                                            monitor->m_transformedSize.y);
    const auto end = Vector2D{std::floor(sampleFB.x + sampleFB.w), std::floor(sampleFB.y + sampleFB.h)};
    sampleFB.x = std::ceil(sampleFB.x);
    sampleFB.y = std::ceil(sampleFB.y);
    sampleFB.w = std::max(1.0, end.x - sampleFB.x);
    sampleFB.h = std::max(1.0, end.y - sampleFB.y);
    glUniform4f(u.sampleFB, sampleFB.x, sampleFB.y, sampleFB.w, sampleFB.h);
    glUniform1f(u.progress, std::clamp(params.progress, 0.0F, 1.0F));
    glUniform1f(u.seed, params.seed);
    glUniform1f(u.rise, rise);
    glUniform1f(u.turbulence, turbulence);
    glUniform1f(u.density, std::clamp(params.density, 0.0F, 1.0F));
    glUniform1f(u.grain, std::clamp(params.grain, 0.2F, 5.0F));
    glActiveTexture(GL_TEXTURE2);
    glBindTexture(GL_TEXTURE_2D, m_noise);
    glUniform1i(u.noise, 2);
    g_pHyprOpenGL->blend(true);
    g_pHyprOpenGL->setCapStatus(GL_STENCIL_TEST, false);
    outputDamage.forEachRect([&](const auto& rect) {
        g_pHyprOpenGL->scissor(renderContext(), &rect, true);
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    });
    return true;
}

} // namespace hymission
