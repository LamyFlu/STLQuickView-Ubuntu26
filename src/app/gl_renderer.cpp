#include "gl_renderer.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <glib.h>

namespace render {
namespace {
// Matrices are row-major for row vectors (p * M); uploaded as they are, GLSL sees the transpose,
// so the shaders write M * p. The depth comes out in Direct3D's [0, 1] range and is remapped.
constexpr char MeshVertex[] = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec4 color;
uniform mat4 transform;
uniform mat4 rotation;
uniform mat4 modelView;
uniform vec4 material;
out vec3 vNormal;
out vec3 vColor;
out vec3 vEye;
void main() {
    gl_Position = transform * vec4(position, 1.0);
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
    vNormal = (rotation * vec4(normal, 0.0)).xyz;
    vColor = mix(material.rgb, color.rgb, color.a);
    vEye = (modelView * vec4(position, 1.0)).xyz;
}
)";

// Same lighting as the Windows Direct3D 11 shader: ambient, a key light with a soft highlight,
// a dim fill light, and a rim on dark surfaces so their shape stays readable.
constexpr char MeshFragment[] = R"(#version 330 core
in vec3 vNormal;
in vec3 vColor;
in vec3 vEye;
uniform vec4 keyDirection;   // xyz eye space, w = key diffuse
uniform vec4 fillDirection;
uniform vec4 fillColor;
uniform vec4 terms;          // ambient, key specular, shininess, perspective
out vec4 fragment;
void main() {
    vec3 n = normalize(vNormal);
    vec3 toViewer = terms.w > 0.0 ? normalize(-vEye) : vec3(0.0, 0.0, 1.0);
    if (dot(n, toViewer) < 0.0) n = -n;
    vec3 base = vColor;
    float key = dot(n, keyDirection.xyz);
    vec3 color = terms.x * base;
    color += keyDirection.w * base * clamp(key, 0.0, 1.0);
    color += fillColor.rgb * base * clamp(dot(n, fillDirection.xyz), 0.0, 1.0);
    if (key > 0.0) {
        vec3 halfway = normalize(keyDirection.xyz + toViewer);
        color += terms.y * pow(clamp(dot(n, halfway), 0.0, 1.0), terms.z);
    }
    float darkness = clamp((0.32 - dot(base, vec3(0.299, 0.587, 0.114))) / 0.32, 0.0, 1.0);
    color += darkness * 0.22 * pow(1.0 - clamp(dot(n, toViewer), 0.0, 1.0), 2.0) * vec3(0.85, 0.9, 1.0);
    fragment = vec4(clamp(color, 0.0, 1.0), 1.0);
}
)";

constexpr char ColorVertexSource[] = R"(#version 330 core
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
uniform mat4 transform;
out vec4 vColor;
void main() {
    gl_Position = transform * vec4(position, 1.0);
    gl_Position.z = gl_Position.z * 2.0 - gl_Position.w;
    vColor = color;
}
)";

constexpr char ColorFragment[] = R"(#version 330 core
in vec4 vColor;
out vec4 fragment;
void main() { fragment = vColor; }
)";

constexpr float Identity[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
// Vertices per buffer: large models are split so no single allocation gets huge.
constexpr size_t ChunkVertices = 6'000'000;

GLuint Compile(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024]{};
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        g_warning("shader: %s", log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint Link(const char* vertex, const char* fragment) {
    const GLuint vs = Compile(GL_VERTEX_SHADER, vertex), fs = Compile(GL_FRAGMENT_SHADER, fragment);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    const GLuint program = glCreateProgram();
    glAttachShader(program, vs);
    glAttachShader(program, fs);
    glLinkProgram(program);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(program);
        return 0;
    }
    return program;
}
}

bool GlRenderer::Init() {
    meshProgram = Link(MeshVertex, MeshFragment);
    colorProgram = Link(ColorVertexSource, ColorFragment);
    if (!meshProgram || !colorProgram) {
        Release();
        return false;
    }
    uTransform = glGetUniformLocation(meshProgram, "transform");
    uRotation = glGetUniformLocation(meshProgram, "rotation");
    uModelView = glGetUniformLocation(meshProgram, "modelView");
    uMaterial = glGetUniformLocation(meshProgram, "material");
    uKey = glGetUniformLocation(meshProgram, "keyDirection");
    uFill = glGetUniformLocation(meshProgram, "fillDirection");
    uFillColor = glGetUniformLocation(meshProgram, "fillColor");
    uTerms = glGetUniformLocation(meshProgram, "terms");
    uColorTransform = glGetUniformLocation(colorProgram, "transform");
    glGenVertexArrays(1, &colorVao);
    glGenBuffers(1, &colorVbo);
    glBindVertexArray(colorVao);
    glBindBuffer(GL_ARRAY_BUFFER, colorVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(ColorVertex), reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, sizeof(ColorVertex), reinterpret_cast<void*>(3 * sizeof(float)));
    glBindVertexArray(0);

    const auto* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const auto* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    std::string shortVersion = version ? version : "";
    shortVersion = shortVersion.substr(0, shortVersion.find(' '));
    name = "OpenGL " + shortVersion + (renderer ? std::string(" · ") + renderer : "");
    const std::string lower = g_ascii_strdown(renderer ? renderer : "", -1);
    software = lower.find("llvmpipe") != std::string::npos || lower.find("softpipe") != std::string::npos ||
               lower.find("software") != std::string::npos;
    GLint maxSamples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    samples = std::min(software ? 0 : 8, int(maxSamples));
    return true;
}

void GlRenderer::Release() {
    Clear();
    if (meshProgram) glDeleteProgram(meshProgram);
    if (colorProgram) glDeleteProgram(colorProgram);
    if (colorVbo) glDeleteBuffers(1, &colorVbo);
    if (colorVao) glDeleteVertexArrays(1, &colorVao);
    if (msaaFbo) glDeleteFramebuffers(1, &msaaFbo);
    if (msaaColor) glDeleteRenderbuffers(1, &msaaColor);
    if (msaaDepth) glDeleteRenderbuffers(1, &msaaDepth);
    meshProgram = colorProgram = colorVbo = colorVao = msaaFbo = msaaColor = msaaDepth = 0;
    colorCapacity = 0;
    msaaWidth = msaaHeight = 0;
}

void GlRenderer::Clear() {
    for (auto& chunk : chunks) {
        glDeleteBuffers(1, &chunk.vbo);
        glDeleteVertexArrays(1, &chunk.vao);
    }
    chunks.clear();
    count = 0;
}

bool GlRenderer::Upload(const std::vector<Vertex>& vertices) {
    Clear();
    while (glGetError() != GL_NO_ERROR) {}
    for (size_t first = 0; first < vertices.size(); first += ChunkVertices) {
        const size_t n = std::min(ChunkVertices, vertices.size() - first);
        Chunk chunk;
        chunk.count = GLsizei(n);
        glGenVertexArrays(1, &chunk.vao);
        glGenBuffers(1, &chunk.vbo);
        chunks.push_back(chunk);
        glBindVertexArray(chunk.vao);
        glBindBuffer(GL_ARRAY_BUFFER, chunk.vbo);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(n * sizeof(Vertex)), vertices.data() + first, GL_STATIC_DRAW);
        if (glGetError() != GL_NO_ERROR) {
            glBindVertexArray(0);
            Clear();
            return false;
        }
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, p)));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex), reinterpret_cast<void*>(offsetof(Vertex, n)));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(Vertex),
                              reinterpret_cast<void*>(offsetof(Vertex, color)));
    }
    glBindVertexArray(0);
    count = vertices.size();
    return true;
}

bool GlRenderer::Multisample(int width, int height) {
    if (samples < 2) return false;
    if (msaaFbo && width == msaaWidth && height == msaaHeight) return true;
    if (!msaaFbo) {
        glGenFramebuffers(1, &msaaFbo);
        glGenRenderbuffers(1, &msaaColor);
        glGenRenderbuffers(1, &msaaDepth);
    }
    glBindRenderbuffer(GL_RENDERBUFFER, msaaColor);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, msaaDepth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, msaaFbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msaaColor);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, msaaDepth);
    const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    if (!complete) {
        samples = 0;   // stay single-sampled from now on
        return false;
    }
    msaaWidth = width;
    msaaHeight = height;
    return true;
}

void GlRenderer::DrawColor(const ColorVertex* vertices, GLsizei n, GLenum mode, const float transform[4][4]) {
    if (n <= 0) return;
    glUseProgram(colorProgram);
    glUniformMatrix4fv(uColorTransform, 1, GL_FALSE, &transform[0][0]);
    glBindVertexArray(colorVao);
    glBindBuffer(GL_ARRAY_BUFFER, colorVbo);
    const GLsizeiptr bytes = GLsizeiptr(n) * GLsizeiptr(sizeof(ColorVertex));
    if (bytes > colorCapacity) {
        colorCapacity = std::max(bytes, colorCapacity * 2);
        glBufferData(GL_ARRAY_BUFFER, colorCapacity, nullptr, GL_DYNAMIC_DRAW);
    }
    glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, vertices);
    glDrawArrays(mode, 0, n);
    glBindVertexArray(0);
}

void GlRenderer::DrawEmpty(COLORREF background) {
    glClearColor(GetRValue(background) / 255.f, GetGValue(background) / 255.f, GetBValue(background) / 255.f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
}

void GlRenderer::Draw(const Scene& scene, int width, int height, float scale, float labels[3][2]) {
    for (int axis = 0; axis < 3; ++axis) labels[axis][0] = labels[axis][1] = -1e6f;
    GLint target = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &target);
    const bool msaa = Multisample(width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, msaa ? msaaFbo : GLuint(target));
    glViewport(0, 0, width, height);
    glDisable(GL_CULL_FACE);
    glClearDepth(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Backdrop: two triangles straight in clip space, lighter at the top.
    float top[3], bottom[3];
    Backdrop(scene.background, top, bottom);
    const ColorVertex backdrop[] = {
        {-1, -1, 0.5f, bottom[0], bottom[1], bottom[2], 1}, {-1, 1, 0.5f, top[0], top[1], top[2], 1},
        {1, 1, 0.5f, top[0], top[1], top[2], 1}, {-1, -1, 0.5f, bottom[0], bottom[1], bottom[2], 1},
        {1, 1, 0.5f, top[0], top[1], top[2], 1}, {1, -1, 0.5f, bottom[0], bottom[1], bottom[2], 1}};
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    DrawColor(backdrop, 6, GL_TRIANGLES, Identity);

    // Mesh.
    const Matrices matrices = SceneMatrices(scene);
    const auto light = Lights();
    const auto model = stl::ShadeColor(scene.model);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glUseProgram(meshProgram);
    glUniformMatrix4fv(uTransform, 1, GL_FALSE, &matrices.transform[0][0]);
    glUniformMatrix4fv(uRotation, 1, GL_FALSE, &matrices.rotation[0][0]);
    glUniformMatrix4fv(uModelView, 1, GL_FALSE, &matrices.modelView[0][0]);
    glUniform4f(uMaterial, GetRValue(model) / 255.f, GetGValue(model) / 255.f, GetBValue(model) / 255.f, 1);
    glUniform4f(uKey, light.key[0], light.key[1], light.key[2], light.keyDiffuse);
    glUniform4f(uFill, light.fill[0], light.fill[1], light.fill[2], 0);
    glUniform4f(uFillColor, light.fillDiffuse[0], light.fillDiffuse[1], light.fillDiffuse[2], 1);
    glUniform4f(uTerms, light.ambient, light.keySpecular, light.shininess, scene.perspective ? 1.f : 0.f);
    const uint64_t rangeStart = scene.first;
    const uint64_t rangeEnd = scene.count == UINT32_MAX ? UINT64_MAX : uint64_t(scene.first) + scene.count;
    uint64_t chunkStart = 0;
    for (const auto& chunk : chunks) {
        const uint64_t chunkEnd = chunkStart + uint64_t(chunk.count);
        const uint64_t from = std::max(rangeStart, chunkStart), to = std::min(rangeEnd, chunkEnd);
        if (from < to) {
            glBindVertexArray(chunk.vao);
            glDrawArrays(GL_TRIANGLES, GLint(from - chunkStart), GLsizei(to - from));
        }
        chunkStart = chunkEnd;
    }
    glBindVertexArray(0);

    // Floor grid (model space, blended).
    if (!scene.grid.empty()) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        DrawColor(scene.grid.data(), GLsizei(scene.grid.size()), GL_LINES, matrices.transform);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
    }

    // Axes: core-profile lines are one pixel wide, so each axis is a screen-aligned quad.
    if (scene.axes) {
        const float thickness = 2.5f * scale;
        ColorVertex quads[18]{};
        int used = 0;
        float origin[3];
        const bool originShown = Project(matrices.transform, scene.origin, origin);
        for (int axis = 0; axis < 3; ++axis) {
            stl::Point tip = scene.origin, label = scene.origin;
            (&tip.x)[axis] += scene.axisLength;
            (&label.x)[axis] += scene.axisLength * 1.1f;
            float end[3], labelClip[3];
            if (!originShown || !Project(matrices.transform, tip, end) || !Project(matrices.transform, label, labelClip))
                continue;
            labels[axis][0] = (labelClip[0] + 1) * 0.5f * float(width) / scale;
            labels[axis][1] = (1 - labelClip[1]) * 0.5f * float(height) / scale;
            const float dx = (end[0] - origin[0]) * float(width) * 0.5f, dy = (end[1] - origin[1]) * float(height) * 0.5f;
            const float length = std::max(1e-4f, std::sqrt(dx * dx + dy * dy));
            const float nx = -dy / length * thickness / float(width), ny = dx / length * thickness / float(height);
            const auto* c = AxisColors[axis];
            const ColorVertex a{origin[0] + nx, origin[1] + ny, origin[2], c[0], c[1], c[2], 1};
            const ColorVertex b{origin[0] - nx, origin[1] - ny, origin[2], c[0], c[1], c[2], 1};
            const ColorVertex d{end[0] + nx, end[1] + ny, end[2], c[0], c[1], c[2], 1};
            const ColorVertex e{end[0] - nx, end[1] - ny, end[2], c[0], c[1], c[2], 1};
            ColorVertex* q = quads + used;
            q[0] = a; q[1] = d; q[2] = e; q[3] = a; q[4] = e; q[5] = b;
            used += 6;
        }
        DrawColor(quads, used, GL_TRIANGLES, Identity);
    }
    glDisable(GL_DEPTH_TEST);

    if (msaa) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, msaaFbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(target));
        glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, GLuint(target));
    }
}
}
