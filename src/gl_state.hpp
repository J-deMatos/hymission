#pragma once

#include <string>
#include <hyprland/src/render/OpenGL.hpp>

#include "render_context.hpp"

namespace hymission {

// Guard raw GL work separately from native drawing: native draws also update
// Hyprland's GL state caches. Restore capabilities/scissor through those APIs.
// Shared by the plugin's own shader passes (Stage edges, smoke).
struct GLState {
    GLint program, vao, activeTexture, texture[2], readFB, drawFB, viewport[4], scissor[4];
    GLboolean blend, stencil, scissoring;
    GLState() {
        glGetIntegerv(GL_CURRENT_PROGRAM, &program);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &activeTexture);
        for (int i = 0; i < 2; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture[i]);
        }
        glActiveTexture(GL_TEXTURE0);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readFB);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawFB);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_SCISSOR_BOX, scissor);
        blend = glIsEnabled(GL_BLEND);
        stencil = glIsEnabled(GL_STENCIL_TEST);
        scissoring = glIsEnabled(GL_SCISSOR_TEST);
    }
    ~GLState() {
        using Render::GL::g_pHyprOpenGL;
        glUseProgram(program);
        glBindVertexArray(vao);
        for (int i = 0; i < 2; ++i) {
            glActiveTexture(GL_TEXTURE0 + i);
            glBindTexture(GL_TEXTURE_2D, texture[i]);
        }
        glActiveTexture(activeTexture);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, readFB);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, drawFB);
        g_pHyprOpenGL->setViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        g_pHyprOpenGL->blend(blend);
        g_pHyprOpenGL->setCapStatus(GL_STENCIL_TEST, stencil);
        g_pHyprOpenGL->scissor(renderContext(), CBox{scissor[0], scissor[1], scissor[2], scissor[3]}, false);
        if (!scissoring)
            g_pHyprOpenGL->disableScissor();
    }
    GLState(const GLState&) = delete;
    GLState& operator=(const GLState&) = delete;
};

// Compiles one shader stage; on failure returns 0 and puts the driver's log in `error`.
inline GLuint compileGLShader(GLenum type, const char* source, std::string& error) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint success = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (success)
        return shader;
    char message[1024]{};
    glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
    error = message;
    glDeleteShader(shader);
    return 0;
}

} // namespace hymission
