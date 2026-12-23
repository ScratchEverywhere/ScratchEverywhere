#include "renderer_gl_core.hpp"
#include "image_gl_core.hpp"
#include "menuManager.hpp"
#include "speech_manager_gl_core.hpp"
#include <algorithm>
#include <cmath>
#include <log.hpp>
#include <replay.hpp>
#include <runtime.hpp>
#include <unordered_map>
#include <utility>
#include <vector>
#include <window.hpp>

#ifdef LIBRETRO
#include <libretro.h>

extern struct retro_hw_render_callback hw_render;
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

GLuint spriteProgram = 0;
static GLuint solidProgram = 0;

const SpriteUniforms &getSpriteUniforms() {
    static SpriteUniforms cache;
    static GLuint cachedProgram = 0;
    if (cachedProgram != spriteProgram) {
        cache.projection = glGetUniformLocation(spriteProgram, "u_projection");
        cache.model = glGetUniformLocation(spriteProgram, "u_model");
        cache.tex = glGetUniformLocation(spriteProgram, "u_tex");
        cache.opacity = glGetUniformLocation(spriteProgram, "u_opacity");
        cache.brightness = glGetUniformLocation(spriteProgram, "u_brightness");
        cache.color = glGetUniformLocation(spriteProgram, "u_color");
        cache.fisheye = glGetUniformLocation(spriteProgram, "u_fisheye");
        cache.whirl = glGetUniformLocation(spriteProgram, "u_whirl");
        cache.pixelate = glGetUniformLocation(spriteProgram, "u_pixelate");
        cache.mosaic = glGetUniformLocation(spriteProgram, "u_mosaic");
        cache.texSize = glGetUniformLocation(spriteProgram, "u_tex_size");
        cache.premult = glGetUniformLocation(spriteProgram, "u_premult");
        glUniform1i(cache.tex, 0); // the program is bound by the caller
        cachedProgram = spriteProgram;
    }
    return cache;
}

GLuint quadVAO = 0;
static GLuint quadVBO = 0;

static GLuint penFBO = 0;
static GLuint penTexture = 0;
static int penWidth = 0;
static int penHeight = 0;

static GLuint penMSFBO = 0;
static GLuint penMSColorRB = 0;
static bool penNeedsResolve = false;
static uint64_t penGeneration = 0;
static constexpr GLsizei kPenSamples = 4;

static GLuint dynamicVAO = 0, dynamicVBO = 0;

static std::vector<float> penBatchVerts;
static constexpr size_t kPenBatchFlushThreshold = 60000 * 6; // ~60k vertices

static void buildOrtho(float out[16], float l, float r, float b, float t) {
    for (int i = 0; i < 16; ++i)
        out[i] = 0.0f;
    out[0] = 2.0f / (r - l);
    out[5] = 2.0f / (t - b);
    out[10] = -1.0f;
    out[12] = -(r + l) / (r - l);
    out[13] = -(t + b) / (t - b);
    out[15] = 1.0f;
}

static void ensureDynamicBuffers() {
    if (dynamicVAO == 0) {
        glGenVertexArrays(1, &dynamicVAO);
        glGenBuffers(1, &dynamicVBO);
        glBindVertexArray(dynamicVAO);
        glBindBuffer(GL_ARRAY_BUFFER, dynamicVBO);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void *)(2 * sizeof(float)));
        glBindVertexArray(0);
    }
}

static void flushPenBatch() {
    if (penBatchVerts.empty()) return;

    ensureDynamicBuffers();

    float proj[16];
    buildOrtho(proj, 0.0f, (float)penWidth, (float)penHeight, 0.0f);

    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(solidProgram);
    glUniformMatrix4fv(glGetUniformLocation(solidProgram, "u_projection"), 1, GL_FALSE, proj);

    glBindVertexArray(dynamicVAO);
    glBindBuffer(GL_ARRAY_BUFFER, dynamicVBO);
    glBufferData(GL_ARRAY_BUFFER, penBatchVerts.size() * sizeof(float), penBatchVerts.data(), GL_STREAM_DRAW);

    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(penBatchVerts.size() / 6));
    glBindVertexArray(0);

    penBatchVerts.clear();
}

static void discardPenBatch() {
    penBatchVerts.clear();
}

static void flushPenBatchIfLarge() {
    if (penBatchVerts.size() < kPenBatchFlushThreshold) return;
    Replay::DrawScope drawTime;
    flushPenBatch();
}

static GLuint compileShader(GLenum type, const char *src) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, nullptr);
    glCompileShader(shader);

    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        Log::logError(std::string("[GL Core] Shader compile error: ") + log);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

static GLuint linkProgram(const char *vertSrc, const char *fragSrc) {
    GLuint vert = compileShader(GL_VERTEX_SHADER, vertSrc);
    GLuint frag = compileShader(GL_FRAGMENT_SHADER, fragSrc);
    if (!vert || !frag) {
        glDeleteShader(vert);
        glDeleteShader(frag);
        return 0;
    }

    GLuint prog = glCreateProgram();
    glAttachShader(prog, vert);
    glAttachShader(prog, frag);
    glLinkProgram(prog);

    glDeleteShader(vert);
    glDeleteShader(frag);

    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        Log::logError(std::string("[GL Core] Program link error: ") + log);
        glDeleteProgram(prog);
        return 0;
    }
    return prog;
}

static const char *kSpriteVert =
    SE_GL_SHADER_VERSION
    R"glsl(
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec2 a_uv;

out vec2 v_uv;

uniform mat4 u_model;
uniform mat4 u_projection;

void main() {
    gl_Position = u_projection * u_model * vec4(a_pos, 0.0, 1.0);
    v_uv = a_uv;
}
)glsl";

static const char *kSpriteFrag =
    SE_GL_SHADER_VERSION SE_GL_FRAG_PRECISION
    R"glsl(
in  vec2 v_uv;
out vec4 frag_color;

uniform sampler2D u_tex;
uniform float u_opacity;
uniform float u_brightness;
uniform float u_color;
uniform float u_fisheye;
uniform float u_whirl;
uniform float u_pixelate;
uniform float u_mosaic;
uniform float u_premult;
uniform vec2  u_tex_size;

const float epsilon = 1e-3;
const vec2 kCenter = vec2(0.5, 0.5);

vec3 rgb2hsv(vec3 c) {
    vec4 K = vec4(0.0, -1.0/3.0, 2.0/3.0, -1.0);
    vec4 p = mix(vec4(c.bg, K.wz), vec4(c.gb, K.xy), step(c.b, c.g));
    vec4 q = mix(vec4(p.xyw, c.r), vec4(c.r, p.yzx), step(p.x, c.r));
    float d = q.x - min(q.w, q.y);
    float e = 1.0e-10;
    return vec3(abs(q.z + (q.w - q.y) / (6.0 * d + e)), d / (q.x + e), q.x);
}

vec3 hsv2rgb(vec3 c) {
    vec4 K = vec4(1.0, 2.0/3.0, 1.0/3.0, 3.0);
    vec3 p = abs(fract(c.xxx + K.xyz) * 6.0 - K.www);
    return c.z * mix(K.xxx, clamp(p - K.xxx, 0.0, 1.0), c.y);
}

void main() {
    vec2 uv = v_uv;

    if (abs(u_mosaic) > 0.001) {
        float tiles = clamp(round((abs(u_mosaic) + 10.0) / 10.0 + epsilon), 1.0, 512.0);
        uv = fract(tiles * uv);
    }

    if (abs(u_pixelate) > 0.001) {
        float pixelateAmount = abs(u_pixelate) / 10.0;
        vec2 pixelTexelSize = u_tex_size / max(pixelateAmount, epsilon);
        uv = (floor(uv * pixelTexelSize) + kCenter) / pixelTexelSize;
    }

    vec2 centered = uv - kCenter;

    if (abs(u_whirl) > 0.001) {
        float whirlRad = u_whirl * 3.14159265 / 180.0;
        float kRadius = 0.5;
        float dist = length(centered);
        float whirlFactor = max(1.0 - (dist / kRadius), 0.0);
        float whirlActual = whirlRad * whirlFactor * whirlFactor;
        float s = sin(whirlActual);
        float cosA = cos(whirlActual);
        centered = vec2(cosA * centered.x - s * centered.y,
                        s * centered.x + cosA * centered.y);
    }

    if (abs(u_fisheye) > 0.001) {
        float fisheyeAmount = max(0.0, (u_fisheye + 100.0) / 100.0);
        vec2 vec = centered / 0.5;
        float vecLength = length(vec);
        if (vecLength > 0.0001) {
            float r = pow(min(vecLength, 1.0), fisheyeAmount) * max(1.0, vecLength);
            vec2 unit = vec / vecLength;
            centered = r * unit * 0.5;
        }
    }

    uv = centered + kCenter;

    vec2 uvDx = dFdx(uv);
    vec2 uvDy = dFdy(uv);

    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
        discard;
    }

    vec4 color = textureGrad(u_tex, uv, uvDx, uvDy);
    if (color.a < 0.001) discard;
    if (u_premult > 0.5) color.rgb = clamp(color.rgb / color.a, 0.0, 1.0);

    if (abs(u_color) > 0.001) {
        vec3 hsv = rgb2hsv(color.rgb);

        const float minLightness = 0.11 / 2.0;
        const float minSaturation = 0.09;
        if (hsv.z < minLightness) hsv = vec3(0.0, 1.0, minLightness);
        else if (hsv.y < minSaturation) hsv = vec3(0.0, minSaturation, hsv.z);

        hsv.x = fract(hsv.x + u_color / 200.0);
        color.rgb = hsv2rgb(hsv);
    }

    if (abs(u_brightness) > 0.001) {
        float brightnessAmount = clamp(u_brightness, -100.0, 100.0) / 100.0;
        color.rgb = clamp(color.rgb + vec3(brightnessAmount), 0.0, 1.0);
    }

    color.a *= u_opacity;

    frag_color = color;
}
)glsl";

static const char *kSolidVert =
    SE_GL_SHADER_VERSION
    R"glsl(
layout(location = 0) in vec2 a_pos;
layout(location = 1) in vec4 a_color;

out vec4 v_color;

uniform mat4 u_projection;

void main() {
    gl_Position = u_projection * vec4(a_pos, 0.0, 1.0);
    v_color = a_color;
}
)glsl";

static const char *kSolidFrag =
    SE_GL_SHADER_VERSION SE_GL_FRAG_PRECISION
    R"glsl(
in vec4 v_color;
out vec4 frag_color;

void main() {
    frag_color = v_color;
}
)glsl";

static void setupQuadGeometry() {
    const float verts[] = {
        0.0f,
        0.0f,
        0.0f,
        0.0f,
        1.0f,
        0.0f,
        1.0f,
        0.0f,
        1.0f,
        1.0f,
        1.0f,
        1.0f,
        0.0f,
        1.0f,
        0.0f,
        1.0f,
    };
    static const GLuint indices[] = {0, 1, 2, 2, 3, 0};

    GLuint ebo = 0;
    glGenVertexArrays(1, &quadVAO);
    glGenBuffers(1, &quadVBO);
    glGenBuffers(1, &ebo);

    glBindVertexArray(quadVAO);

    glBindBuffer(GL_ARRAY_BUFFER, quadVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(0));

    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)(2 * sizeof(float)));

    glBindVertexArray(0);
}

static void drawSolidRect(float x, float y, float w, float h,
                          float r, float g, float b, float a,
                          const float proj[16]) {
    ensureDynamicBuffers();

    glUseProgram(solidProgram);
    glUniformMatrix4fv(glGetUniformLocation(solidProgram, "u_projection"), 1, GL_FALSE, proj);

    float verts[] = {
        x, y, r, g, b, a,
        x + w, y, r, g, b, a,
        x + w, y + h, r, g, b, a,
        x, y + h, r, g, b, a};

    glBindVertexArray(dynamicVAO);
    glBindBuffer(GL_ARRAY_BUFFER, dynamicVBO);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STREAM_DRAW);

    glDrawArrays(GL_TRIANGLE_FAN, 0, 4);
    glBindVertexArray(0);
}

static void drawSolidFan(const std::vector<float> &verts, const float proj[16]) {
    ensureDynamicBuffers();

    glUseProgram(solidProgram);
    glUniformMatrix4fv(glGetUniformLocation(solidProgram, "u_projection"), 1, GL_FALSE, proj);

    glBindVertexArray(dynamicVAO);
    glBindBuffer(GL_ARRAY_BUFFER, dynamicVBO);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STREAM_DRAW);

    glDrawArrays(GL_TRIANGLE_FAN, 0, static_cast<GLsizei>(verts.size() / 6));
    glBindVertexArray(0);
}

static int segmentsForRadius(float radius, int maxSegments) {
    constexpr int kMinSegments = 6;
    int segments = static_cast<int>(std::ceil(radius * 1.5f));
    return std::clamp(segments, kMinSegments, maxSegments);
}

static void appendSolidCircleTris(std::vector<float> &out, float cx, float cy, float radius,
                                  float r, float g, float b, float a, int segments = -1) {
    if (segments <= 0) segments = segmentsForRadius(radius, 24);
    const float twoPi = 2.0f * (float)M_PI;
    float prevX = cx + radius, prevY = cy;
    out.reserve(out.size() + segments * 3 * 6);
    static std::unordered_map<int, std::vector<std::pair<float, float>>> unitTables;
    auto unitIt = unitTables.find(segments);
    if (unitIt == unitTables.end()) {
        std::vector<std::pair<float, float>> table(segments + 1);
        for (int i = 1; i <= segments; ++i) {
            float angle = i * twoPi / segments;
            table[i] = {std::cos(angle), std::sin(angle)};
        }
        unitIt = unitTables.emplace(segments, std::move(table)).first;
    }
    const auto &unit = unitIt->second;
    for (int i = 1; i <= segments; ++i) {
        float curX = cx + unit[i].first * radius;
        float curY = cy + unit[i].second * radius;
        out.insert(out.end(), {cx, cy, r, g, b, a,
                               prevX, prevY, r, g, b, a,
                               curX, curY, r, g, b, a});
        prevX = curX;
        prevY = curY;
    }
}

static void appendSolidCapsuleTris(std::vector<float> &out, float x1, float y1, float x2, float y2,
                                   float radius, float r, float g, float b, float a, int capSegments = -1) {
    if (capSegments <= 0) capSegments = segmentsForRadius(radius, 12);

    float dx = x2 - x1, dy = y2 - y1;
    float length = std::sqrt(dx * dx + dy * dy);

    if (length <= 0.001f) {
        appendSolidCircleTris(out, x1, y1, radius, r, g, b, a, capSegments * 2);
        return;
    }

    if (radius <= 0.75f) {
        const float ux = dx / length * radius, uy = dy / length * radius;
        const float ax = x1 - ux - uy, ay = y1 - uy + ux, bx = x1 - ux + uy, by = y1 - uy - ux;
        const float cx = x2 + ux + uy, cy = y2 + uy - ux, ex = x2 + ux - uy, ey = y2 + uy + ux;
        out.insert(out.end(), {ax, ay, r, g, b, a, bx, by, r, g, b, a, cx, cy, r, g, b, a,
                               ax, ay, r, g, b, a, cx, cy, r, g, b, a, ex, ey, r, g, b, a});
        return;
    }

    float phi = std::atan2(dy, dx);
    std::vector<float> ring;
    ring.reserve(((capSegments + 1) * 2 + 1) * 2);

    float startAngle2 = phi - (float)M_PI_2;
    for (int i = 0; i <= capSegments; ++i) {
        float angle = startAngle2 + (i * (float)M_PI / capSegments);
        ring.push_back(x2 + std::cos(angle) * radius);
        ring.push_back(y2 + std::sin(angle) * radius);
    }

    float startAngle1 = phi + (float)M_PI_2;
    for (int i = 0; i <= capSegments; ++i) {
        float angle = startAngle1 + (i * (float)M_PI / capSegments);
        ring.push_back(x1 + std::cos(angle) * radius);
        ring.push_back(y1 + std::sin(angle) * radius);
    }

    const float centerX = (x1 + x2) * 0.5f, centerY = (y1 + y2) * 0.5f;
    const size_t ringCount = ring.size() / 2;
    out.reserve(out.size() + ringCount * 3 * 6);
    for (size_t i = 0; i < ringCount; ++i) {
        size_t next = (i + 1) % ringCount;
        out.insert(out.end(), {centerX, centerY, r, g, b, a,
                               ring[i * 2], ring[i * 2 + 1], r, g, b, a,
                               ring[next * 2], ring[next * 2 + 1], r, g, b, a});
    }
}

static GLuint overrideFBO = 0;
static bool hasOverrideFBO = false;
static int overrideWidth = 0;
static int overrideHeight = 0;

static GLuint getMainFBO() {
    if (hasOverrideFBO) return overrideFBO;
#ifdef LIBRETRO
    return (GLuint)hw_render.get_current_framebuffer();
#else
    return 0;
#endif
}

static int effectiveWidth(WindowSE *window) {
    if (hasOverrideFBO) return overrideWidth;
    return window ? window->getWidth() : 480;
}

static int effectiveHeight(WindowSE *window) {
    if (hasOverrideFBO) return overrideHeight;
    return window ? window->getHeight() : 360;
}

static bool createPenFBO(WindowSE *window) {
    if (Scratch::hqpen) {
        const int renderWidth = effectiveWidth(window);
        const int renderHeight = effectiveHeight(window);
        if (Scratch::projectWidth / static_cast<double>(renderWidth) <
            Scratch::projectHeight / static_cast<double>(renderHeight)) {
            penWidth = Scratch::projectWidth * (renderHeight / static_cast<double>(Scratch::projectHeight));
            penHeight = renderHeight;
        } else {
            penWidth = renderWidth;
            penHeight = Scratch::projectHeight * (renderWidth / static_cast<double>(Scratch::projectWidth));
        }
    } else {
        penWidth = Scratch::projectWidth;
        penHeight = Scratch::projectHeight;
    }

    glGenTextures(1, &penTexture);
    glBindTexture(GL_TEXTURE_2D, penTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, penWidth, penHeight, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);

    glGenFramebuffers(1, &penFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, penFBO);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, penTexture, 0);

    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        Log::logError("[GL Core] Pen FBO incomplete");
        glDeleteFramebuffers(1, &penFBO);
        glDeleteTextures(1, &penTexture);
        penFBO = penTexture = 0;
        return false;
    }

    glBindFramebuffer(GL_FRAMEBUFFER, penFBO);
    glViewport(0, 0, penWidth, penHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());

    glGenRenderbuffers(1, &penMSColorRB);
    glBindRenderbuffer(GL_RENDERBUFFER, penMSColorRB);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, kPenSamples, GL_RGBA8, penWidth, penHeight);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);

    glGenFramebuffers(1, &penMSFBO);
    glBindFramebuffer(GL_FRAMEBUFFER, penMSFBO);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, penMSColorRB);

    GLenum msStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (msStatus != GL_FRAMEBUFFER_COMPLETE) {
        Log::logError("[GL Core] Pen multisample FBO incomplete");
        glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());
        glDeleteFramebuffers(1, &penMSFBO);
        glDeleteRenderbuffers(1, &penMSColorRB);
        glDeleteFramebuffers(1, &penFBO);
        glDeleteTextures(1, &penTexture);
        penMSFBO = penMSColorRB = penFBO = penTexture = 0;
        return false;
    }

    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());
    penNeedsResolve = false;

    return true;
}

static void destroyPenFBO() {
    if (penMSFBO) {
        glDeleteFramebuffers(1, &penMSFBO);
        penMSFBO = 0;
    }
    if (penMSColorRB) {
        glDeleteRenderbuffers(1, &penMSColorRB);
        penMSColorRB = 0;
    }
    if (penFBO) {
        glDeleteFramebuffers(1, &penFBO);
        penFBO = 0;
    }
    if (penTexture) {
        glDeleteTextures(1, &penTexture);
        penTexture = 0;
    }
    penWidth = penHeight = 0;
    penNeedsResolve = false;
}

static void resolvePenFBOIfNeeded() {
    if (!penNeedsResolve) return;
    flushPenBatch();
    glBindFramebuffer(GL_READ_FRAMEBUFFER, penMSFBO);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, penFBO);
    glBlitFramebuffer(0, 0, penWidth, penHeight, 0, 0, penWidth, penHeight, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());
    penNeedsResolve = false;
}

static bool penFBOBound = false;

static void flushPenFBO() {
    if (!penFBOBound) return;
    flushPenBatch();
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());
    glViewport(0, 0, Render::getWidth(), Render::getHeight());
    penFBOBound = false;
}

static void penBegin() {
    penNeedsResolve = true;
    penGeneration++;
    if (penFBOBound) return;
    glBindFramebuffer(GL_FRAMEBUFFER, penMSFBO);
    glViewport(0, 0, penWidth, penHeight);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    penFBOBound = true;
}

static bool rectOverlapsPenCanvas(float minX, float minY, float maxX, float maxY) {
    return maxX >= 0.0f && maxY >= 0.0f && minX <= (float)penWidth && minY <= (float)penHeight;
}

static void drawBlackBars(int screenWidth, int screenHeight, const float proj[16]) {
    float screenAspect = (float)screenWidth / screenHeight;
    float projectAspect = (float)Scratch::projectWidth / Scratch::projectHeight;

    if (screenAspect > projectAspect) {
        float scale = (float)screenHeight / Scratch::projectHeight;
        float scaledProjectWidth = Scratch::projectWidth * scale;
        float barWidth = (screenWidth - scaledProjectWidth) / 2.0f;

        drawSolidRect(0, 0, barWidth, (float)screenHeight, 0, 0, 0, 1, proj);
        drawSolidRect(screenWidth - barWidth, 0, barWidth, (float)screenHeight, 0, 0, 0, 1, proj);
    } else if (screenAspect < projectAspect) {
        float scale = (float)screenWidth / Scratch::projectWidth;
        float scaledProjectHeight = Scratch::projectHeight * scale;
        float barHeight = (screenHeight - scaledProjectHeight) / 2.0f;

        drawSolidRect(0, 0, (float)screenWidth, barHeight, 0, 0, 0, 1, proj);
        drawSolidRect(0, screenHeight - barHeight, (float)screenWidth, barHeight, 0, 0, 0, 1, proj);
    }
}

Renderer_GLCore::Renderer_GLCore() {
#ifdef __SWITCH__
    constexpr int initialWidth = 1280;
    constexpr int initialHeight = 720;
#else
    constexpr int initialWidth = 480;
    constexpr int initialHeight = 360;
#endif

    window = createWindow(initialWidth, initialHeight, "Scratch Everywhere!");

    if (window->error.has_value()) {
        error = "Failed to init window: " + window->error.value();
        delete window;
        window = nullptr;
        return;
    }

#if defined(WINDOWING_LIBRETRO)
    if (!gladLoadGL((GLADloadfunc)hw_render.get_proc_address)) {
        Log::logError("[GL Core] Failed to initialize GLAD via Libretro proc address");
        window->cleanup();
        delete window;
        window = nullptr;
        error = "Failed to initialize GLAD via Libretro proc address";
        return;
    }
#elif !defined(WINDOWING_SDL3) && !defined(WINDOWING_SDL2) && !defined(__EMSCRIPTEN__)
    if (!gladLoaderLoadGL()) {
        Log::logError("[GL Core] Failed to initialize GLAD");
        window->cleanup();
        delete window;
        window = nullptr;
        error = "Failed to initialize GLAD";
        return;
    }
#endif

    const char *renderer = (const char *)glGetString(GL_RENDERER);
    const char *version = (const char *)glGetString(GL_VERSION);
    Log::log(std::string("[GL Core] Renderer: ") + (renderer ? renderer : "?"));
    Log::log(std::string("[GL Core] Version:  ") + (version ? version : "?"));

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    spriteProgram = linkProgram(kSpriteVert, kSpriteFrag);
    solidProgram = linkProgram(kSolidVert, kSolidFrag);

    if (!spriteProgram || !solidProgram) {
        Log::logError("[GL Core] Failed to compile/link shaders");
        window->cleanup();
        delete window;
        window = nullptr;
        error = "Failed to compile/link shaders.";
        return;
    }

    setupQuadGeometry();
    // setRenderScale();
}

Renderer_GLCore::~Renderer_GLCore() {
    destroyPenFBO();

    if (spriteProgram) {
        glDeleteProgram(spriteProgram);
        spriteProgram = 0;
    }
    if (solidProgram) {
        glDeleteProgram(solidProgram);
        solidProgram = 0;
    }
    if (quadVAO) {
        glDeleteVertexArrays(1, &quadVAO);
        quadVAO = 0;
    }
    if (quadVBO) {
        glDeleteBuffers(1, &quadVBO);
        quadVBO = 0;
    }

    // SoundPlayer::deinit();
    TextObject::cleanupText();

    if (speechManager) {
        delete speechManager;
        speechManager = nullptr;
    }

    if (window) {
        window->cleanup();
        delete window;
        window = nullptr;
    }
}

void Renderer_GLCore::setRenderTarget(void *renderTarget, int width, int height) {
    const bool sizeChanged = hasOverrideFBO && (overrideWidth != width || overrideHeight != height);

    overrideFBO = static_cast<GLuint>(reinterpret_cast<uintptr_t>(renderTarget));
    overrideWidth = width;
    overrideHeight = height;
    hasOverrideFBO = true;
    glBindFramebuffer(GL_FRAMEBUFFER, overrideFBO);
    glViewport(0, 0, overrideWidth, overrideHeight);

    if (sizeChanged && Scratch::hqpen) {
        destroyPenFBO();
        createPenFBO(window);
    }
}

void Renderer_GLCore::clearRenderTarget() {
    hasOverrideFBO = false;
    overrideWidth = 0;
    overrideHeight = 0;
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());
}

bool Renderer_GLCore::createSpeechManager() {
    if (speechManager == nullptr) speechManager = new SpeechManagerGLCore();
    return speechManager != nullptr;
}

void Renderer_GLCore::destroySpeechManager() {
    delete speechManager;
    speechManager = nullptr;
}

SpeechManager *Renderer_GLCore::getSpeechManager() { return speechManager; }

int Renderer_GLCore::getWidth() { return effectiveWidth(window); }
int Renderer_GLCore::getHeight() { return effectiveHeight(window); }

float Renderer_GLCore::getPixelDensity() {
    return window ? window->getPixelDensity() : 1.0f;
}

bool Renderer_GLCore::initPen() {
    if (penFBO != 0) return true;
    return createPenFBO(window);
}

void Renderer_GLCore::penClear() {
    if (penFBO == getMainFBO()) return;
    discardPenBatch();
    glBindFramebuffer(GL_FRAMEBUFFER, penMSFBO);
    glViewport(0, 0, penWidth, penHeight);
    glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());
    penFBOBound = false;
    penNeedsResolve = true;
    penGeneration++;
}

void Renderer_GLCore::cleanupPen() {
    discardPenBatch();
    destroyPenFBO();
}

static std::vector<uint8_t> penColorPixels;
static int penColorX = 0;
static int penColorRow = 0;
static int penColorW = 0;
static int penColorH = 0;

void Renderer_GLCore::preparePenColorQuery(float minX, float minY, float maxX, float maxY) {
    if (penFBO == 0) {
        penColorPixels.clear();
        penColorW = penColorH = 0;
        return;
    }

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    int x0 = std::clamp(static_cast<int>(std::floor(minX * scale + penWidth / 2.0)) - 1, 0, penWidth);
    int x1 = std::clamp(static_cast<int>(std::ceil(maxX * scale + penWidth / 2.0)) + 2, 0, penWidth);
    int rowLo = std::clamp(penHeight - 1 - static_cast<int>(std::ceil(-minY * scale + penHeight / 2.0)) - 2, 0, penHeight);
    int rowHi = std::clamp(penHeight - 1 - static_cast<int>(std::floor(-maxY * scale + penHeight / 2.0)) + 2, 0, penHeight);
    if (x1 <= x0 || rowHi <= rowLo) {
        penColorPixels.clear();
        penColorW = penColorH = 0;
        return;
    }

    static uint64_t cachedGeneration = ~uint64_t(0);
    if (cachedGeneration == penGeneration && !penColorPixels.empty()) {
        if (x0 >= penColorX && x1 <= penColorX + penColorW && rowLo >= penColorRow && rowHi <= penColorRow + penColorH) return;
        x0 = 0;
        x1 = penWidth;
        rowLo = 0;
        rowHi = penHeight;
    }

    flushPenFBO();
    resolvePenFBOIfNeeded();

    penColorX = x0;
    penColorRow = rowLo;
    penColorW = x1 - x0;
    penColorH = rowHi - rowLo;
    penColorPixels.resize(static_cast<size_t>(penColorW) * penColorH * 4);

    GLint previousAlignment = 4;
    glGetIntegerv(GL_PACK_ALIGNMENT, &previousAlignment);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, penFBO);
    glReadPixels(penColorX, penColorRow, penColorW, penColorH, GL_RGBA, GL_UNSIGNED_BYTE, penColorPixels.data());
    glBindFramebuffer(GL_FRAMEBUFFER, getMainFBO());
    glPixelStorei(GL_PACK_ALIGNMENT, previousAlignment);
    cachedGeneration = penGeneration;
}

bool Renderer_GLCore::samplePenColor(float x, float y, uint8_t &r, uint8_t &g, uint8_t &b, uint8_t &a) {
    if (penColorPixels.empty()) return false;
    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    const int px = static_cast<int>(std::floor(x * scale + penWidth / 2.0)) - penColorX;
    const int row = penHeight - 1 - static_cast<int>(std::floor(-y * scale + penHeight / 2.0)) - penColorRow;
    if (px < 0 || row < 0 || px >= penColorW || row >= penColorH) return false;

    const uint8_t *pixel = &penColorPixels[(static_cast<size_t>(row) * penColorW + px) * 4];
    r = pixel[0];
    g = pixel[1];
    b = pixel[2];
    a = static_cast<uint8_t>(std::lround(std::sqrt(pixel[3] / 255.0) * 255.0));
    return a != 0;
}

static bool clipSegmentToRect(double &x1, double &y1, double &x2, double &y2,
                              double minX, double minY, double maxX, double maxY) {
    const double dx = x2 - x1, dy = y2 - y1;
    double t0 = 0.0, t1 = 1.0;
    const double p[4] = {-dx, dx, -dy, dy};
    const double q[4] = {x1 - minX, maxX - x1, y1 - minY, maxY - y1};
    for (int i = 0; i < 4; ++i) {
        if (p[i] == 0.0) {
            if (q[i] < 0.0) return false;
            continue;
        }
        const double t = q[i] / p[i];
        if (p[i] < 0.0) {
            if (t > t1) return false;
            t0 = std::max(t0, t);
        } else {
            if (t < t0) return false;
            t1 = std::min(t1, t);
        }
    }
    const double nx1 = x1 + t0 * dx, ny1 = y1 + t0 * dy;
    x2 = x1 + t1 * dx;
    y2 = y1 + t1 * dy;
    x1 = nx1;
    y1 = ny1;
    return true;
}

void Renderer_GLCore::penMoveFast(double x1, double y1, double x2, double y2, Sprite *sprite) {
    penMoveAccurate(x1, y1, x2, y2, sprite);
}

void Renderer_GLCore::penDotFast(Sprite *sprite) {
    penDotAccurate(sprite);
}

void Renderer_GLCore::penMoveAccurate(double x1, double y1, double x2, double y2, Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    if (penFBO == 0) return;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    double dx1 = (x1 + penOffset) * scale + penWidth / 2.0;
    double dy1 = -(y1 + penOffset) * scale + penHeight / 2.0;
    double dx2 = (x2 + penOffset) * scale + penWidth / 2.0;
    double dy2 = -(y2 + penOffset) * scale + penHeight / 2.0;
    const double dRadius = (sprite->penData.size / 2.0) * scale;
    const float radius = (float)dRadius;

    const double margin = dRadius + 1.0;
    if (!clipSegmentToRect(dx1, dy1, dx2, dy2, -margin, -margin, penWidth + margin, penHeight + margin))
        return;
    const float px1 = (float)dx1, py1 = (float)dy1, px2 = (float)dx2, py2 = (float)dy2;

    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    float alpha = (100.0f - (float)sprite->penData.color.transparency) / 100.0f;
    float r = rgbColor.r / 255.0f, g = rgbColor.g / 255.0f, b = rgbColor.b / 255.0f;

    penBegin();
    appendSolidCapsuleTris(penBatchVerts, px1, py1, px2, py2, radius, r, g, b, alpha);
    flushPenBatchIfLarge();
}

void Renderer_GLCore::penDotAccurate(Sprite *sprite) {
    const double penOffset = Render::penAlignOffset(sprite);
    if (penFBO == 0) return;

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    float px = (float)((sprite->xPosition + penOffset) * scale + penWidth / 2.0);
    float py = (float)(-(sprite->yPosition + penOffset) * scale + penHeight / 2.0);
    float radius = (float)((sprite->penData.size / 2.0) * scale);

    if (!rectOverlapsPenCanvas(px - radius, py - radius, px + radius, py + radius)) return;

    const ColorRGBA rgbColor = CSBT2RGBA(sprite->penData.color);
    float alpha = (100.0f - (float)sprite->penData.color.transparency) / 100.0f;
    float r = rgbColor.r / 255.0f, g = rgbColor.g / 255.0f, b = rgbColor.b / 255.0f;

    penBegin();
    appendSolidCircleTris(penBatchVerts, px, py, radius, r, g, b, alpha);
    flushPenBatchIfLarge();
}

void Renderer_GLCore::penStamp(Sprite *sprite) {
    if (penFBO == 0) return;

    Image *image = sprite->currentCostumeImage;
    if (!image) return;

    const bool isSVG = sprite->costumes[sprite->currentCostume].isSVG;
    Render::calculateRenderPosition(sprite, isSVG);

    auto cords = Scratch::screenToScratchCoords(sprite->renderInfo.renderX, sprite->renderInfo.renderY, getWidth(), getHeight());
    float penX = (float)(cords.first + Scratch::projectWidth / 2.0);
    float penY = (float)(-cords.second + Scratch::projectHeight / 2.0);

    const double scale = penHeight / static_cast<double>(Scratch::projectHeight);
    if (Scratch::hqpen) {
        penX *= (float)scale;
        penY *= (float)scale;
    }

    const Costume &costume = sprite->costumes[sprite->currentCostume];
    float renderScale = Scratch::hqpen ? sprite->renderInfo.renderScaleY : (sprite->size / 100.0f) / costume.bitmapResolution;

    const float halfDiag = 0.5f * std::sqrt(static_cast<float>(image->getWidth() * image->getWidth() + image->getHeight() * image->getHeight())) * std::abs(renderScale);
    if (!rectOverlapsPenCanvas(penX - halfDiag, penY - halfDiag, penX + halfDiag, penY + halfDiag)) return;

    ImageRenderParams params;
    params.centered = true;
    params.x = penX;
    params.y = penY;
    params.scale = renderScale;
    params.rotation = sprite->renderInfo.renderRotation;
    params.flip = (sprite->rotationStyle == sprite->LEFT_RIGHT && sprite->rotation < 0);
    params.opacity = 1.0f - std::clamp(sprite->ghostEffect, 0.0f, 100.0f) * 0.01f;
    params.brightness = sprite->brightnessEffect;
    params.blend = true;

    penBegin();
    flushPenBatch();
    image->render(params);
}

void Renderer_GLCore::beginFrame(int /*screen*/, int colorR, int colorG, int colorB) {
    if (!hasFrameBegan) {
        flushPenFBO();
        glViewport(0, 0, getWidth(), getHeight());
        glClearColor(colorR / 255.0f, colorG / 255.0f, colorB / 255.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        setEdgeSmoothing(false);
        hasFrameBegan = true;
    }
}

void Renderer_GLCore::endFrame(bool shouldFlush) {
    if (window && !hasOverrideFBO) window->swapBuffers();
    hasFrameBegan = false;
}

void Renderer_GLCore::drawBox(int w, int h, int x, int y,
                              uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    float proj[16];
    buildOrtho(proj, 0.0f, (float)getWidth(), (float)getHeight(), 0.0f);

    drawSolidRect((float)(x - w / 2), (float)(y - h / 2), (float)w, (float)h,
                  colorR / 255.0f, colorG / 255.0f, colorB / 255.0f, colorA / 255.0f,
                  proj);
}

void Renderer_GLCore::setEdgeSmoothing(bool enabled) {
#ifdef GL_MULTISAMPLE
    if (enabled) glEnable(GL_MULTISAMPLE);
    else glDisable(GL_MULTISAMPLE);
#else
    (void)enabled;
#endif
}

void Renderer_GLCore::drawRotatedBox(int w, int h, int x, int y, float angleDeg,
                                     uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    const float rad = angleDeg * 3.14159265358979f / 180.0f;
    const float c = std::cos(rad), s = std::sin(rad);
    const float hw = w / 2.0f, hh = h / 2.0f;
    const float cr = colorR / 255.0f, cg = colorG / 255.0f, cb = colorB / 255.0f, ca = colorA / 255.0f;

    std::vector<float> verts;
    verts.reserve(4 * 6);
    const float corners[4][2] = {{-hw, -hh}, {hw, -hh}, {hw, hh}, {-hw, hh}};
    for (const auto &pt : corners) {
        verts.insert(verts.end(), {(float)x + pt[0] * c - pt[1] * s, (float)y + pt[0] * s + pt[1] * c, cr, cg, cb, ca});
    }

    float proj[16];
    buildOrtho(proj, 0.0f, (float)getWidth(), (float)getHeight(), 0.0f);
    drawSolidFan(verts, proj);
}

void Renderer_GLCore::drawRoundedBox(int w, int h, int x, int y, const CornerRadii &radii,
                                     uint8_t colorR, uint8_t colorG, uint8_t colorB, uint8_t colorA) {
    if (w <= 0 || h <= 0) return;
    if (radii.isZero()) {
        drawBox(w, h, x, y, colorR, colorG, colorB, colorA);
        return;
    }

    const auto outline = Render::roundedBoxOutline(w, h, x, y, radii);
    if (outline.size() < 3) return;

    const float cr = colorR / 255.0f, cg = colorG / 255.0f, cb = colorB / 255.0f, ca = colorA / 255.0f;
    std::vector<float> verts;
    verts.reserve(outline.size() * 6);
    for (const auto &pt : outline) {
        verts.insert(verts.end(), {pt.x, pt.y, cr, cg, cb, ca});
    }

    float proj[16];
    buildOrtho(proj, 0.0f, (float)getWidth(), (float)getHeight(), 0.0f);
    drawSolidFan(verts, proj);
}

void Renderer_GLCore::setClip(int x, int y, int w, int h) {
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, getHeight() - (y + h), w, h);
}

void Renderer_GLCore::clearClip() {
    glDisable(GL_SCISSOR_TEST);
}

void Renderer_GLCore::renderPenLayer() {
    if (penTexture == 0) return;

    resolvePenFBOIfNeeded();

    float projectAspect = (float)Scratch::projectWidth / Scratch::projectHeight;
    float windowAspect = (float)getWidth() / getHeight();

    float drawW, drawH, drawX, drawY;
    if (windowAspect > projectAspect) {
        drawH = (float)getHeight();
        drawW = drawH * projectAspect;
        drawX = (getWidth() - drawW) / 2.0f;
        drawY = 0;
    } else {
        drawW = (float)getWidth();
        drawH = drawW / projectAspect;
        drawX = 0;
        drawY = (getHeight() - drawH) / 2.0f;
    }

    float proj[16];
    buildOrtho(proj, 0.0f, (float)getWidth(), (float)getHeight(), 0.0f);

    float model[16] = {};
    model[0] = drawW;
    model[5] = -drawH;
    model[10] = 1.0f;
    model[12] = drawX;
    model[13] = drawY + drawH;
    model[15] = 1.0f;

    glUseProgram(spriteProgram);
    const SpriteUniforms &su = getSpriteUniforms();
    glUniformMatrix4fv(su.projection, 1, GL_FALSE, proj);
    glUniformMatrix4fv(su.model, 1, GL_FALSE, model);
    glUniform1f(su.opacity, 1.0f);
    glUniform1f(su.brightness, 0.0f);
    glUniform1f(su.color, 0.0f);
    glUniform1f(su.fisheye, 0.0f);
    glUniform1f(su.whirl, 0.0f);
    glUniform1f(su.pixelate, 0.0f);
    glUniform1f(su.mosaic, 0.0f);
    glUniform2f(su.texSize, (float)penWidth, (float)penHeight);
    glUniform1f(su.premult, 0.0f);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, penTexture);
    const GLint penFilter = drawW < static_cast<float>(penWidth) ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, penFilter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, penFilter);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    glBindVertexArray(quadVAO);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
}

void Renderer_GLCore::renderSprites() {
    flushPenFBO();
    glViewport(0, 0, getWidth(), getHeight());
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    float proj[16];
    buildOrtho(proj, 0.0f, (float)getWidth(), (float)getHeight(), 0.0f);

    for (auto it = Scratch::sprites.rbegin(); it != Scratch::sprites.rend(); ++it) {
        Sprite *currentSprite = *it;

        Image *image = currentSprite->currentCostumeImage;
        if (image) {
            const bool isSVG = currentSprite->costumes[currentSprite->currentCostume].isSVG;
            Render::calculateRenderPosition(currentSprite, isSVG);
            if (!currentSprite->visible) continue;

            ImageRenderParams params;
            params.centered = true;
            params.x = currentSprite->renderInfo.renderX;
            params.y = currentSprite->renderInfo.renderY;
            params.rotation = currentSprite->renderInfo.renderRotation;
            params.scale = currentSprite->renderInfo.renderScaleY;
            params.stretchX = std::abs(currentSprite->stretchX) * 0.01f;
            params.stretchY = std::abs(currentSprite->stretchY) * 0.01f;
            params.flip = (currentSprite->rotationStyle == currentSprite->LEFT_RIGHT && currentSprite->rotation < 0);
            params.opacity = 1.0f - std::clamp(currentSprite->ghostEffect, 0.0f, 100.0f) * 0.01f;
            params.brightness = currentSprite->brightnessEffect;
            params.colorEffect = currentSprite->colorEffect;
            params.fisheyeEffect = currentSprite->fisheyeEffect;
            params.whirlEffect = currentSprite->whirlEffect;
            params.pixelateEffect = currentSprite->pixelateEffect;
            params.mosaicEffect = currentSprite->mosaicEffect;

            image->render(params);
        }

        if (currentSprite->isStage) renderPenLayer();
    }

    if (speechManager) speechManager->render();

    drawBlackBars(getWidth(), getHeight(), proj);
    MenuManager::render();
    Render::renderTouchControls();

    endFrame(true);
}

bool Renderer_GLCore::appShouldRun() {
    if (OS::toExit) return false;
    if (window) {
        window->pollEvents();

        static int lastW = 0, lastH = 0;
        int currentW = effectiveWidth(window);
        int currentH = effectiveHeight(window);

        if (lastW != currentW || lastH != currentH) {
            lastW = currentW;
            lastH = currentH;

            if (Scratch::hqpen) {
                destroyPenFBO();
                createPenFBO(window);
            }
        }

        return !window->shouldClose();
    }
    return false;
}
