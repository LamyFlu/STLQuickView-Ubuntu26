#pragma once
// OpenGL 3.3 core renderer for the GtkGLArea. Every call must run with the area's context
// current (inside its "realize", "render" or "unrealize" handlers, or after make_current).

#include "../core/render.h"
#include <epoxy/gl.h>
#include <string>
#include <vector>

namespace render {
class GlRenderer {
public:
    // Compiles the shaders. Returns false when the context cannot run them.
    bool Init();
    void Release();
    // Takes the vertices; returns false when the GPU could not hold them.
    bool Upload(const std::vector<Vertex>& vertices);
    void Clear();   // drops the uploaded model
    bool HasModel() const { return count > 0; }
    // Draws into the framebuffer bound by GTK. `scale` is the display scale (thicker axes).
    // `labels` receives the screen position (pixels) of each axis label; x < -1e5 when hidden.
    void Draw(const Scene& scene, int width, int height, float scale, float labels[3][2]);
    // Draws just the flat background (no model).
    void DrawEmpty(COLORREF background);
    std::string Name() const { return name; }   // e.g. "OpenGL 4.6 · Mesa Intel(R) Graphics"
    bool Software() const { return software; }

private:
    struct Chunk { GLuint vao{}, vbo{}; GLsizei count{}; };
    void DrawColor(const ColorVertex* vertices, GLsizei count, GLenum mode, const float transform[4][4]);
    bool Multisample(int width, int height);

    GLuint meshProgram{}, colorProgram{};
    GLint uTransform{}, uRotation{}, uModelView{}, uMaterial{}, uKey{}, uFill{}, uFillColor{}, uTerms{};
    GLint uColorTransform{};
    GLuint colorVao{}, colorVbo{};
    GLsizeiptr colorCapacity{};
    std::vector<Chunk> chunks;
    uint64_t count{};
    // Multisampled target, resolved into GTK's framebuffer after each frame.
    GLuint msaaFbo{}, msaaColor{}, msaaDepth{};
    int msaaWidth{}, msaaHeight{}, samples{};
    std::string name;
    bool software{};
};
}
