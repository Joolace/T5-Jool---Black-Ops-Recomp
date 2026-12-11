// nx_gl_hud.inc -- T5Jool: an on-screen HUD for the OpenGL ES renderer, like DXVK's.
extern "C" float T5_GpuBusy(void) __attribute__((weak));
//
// Included by nx_d3d9_null.cpp (T5_GL_ANDROID) just before IDirect3DSwapChain9::Present, and drawn there after
// the back buffer reaches the window, so it is always at the screen's own resolution. T5_GL_HUD takes DXVK_HUD's
// items: fps, frametimes (a graph of the last frames), gpuload (GPU time per frame), version or devinfo (the
// GL driver), full (all of them). T5_GL_HUD_SCALE scales it (DXVK_HUD's scale=).
//
// It draws with its own program, vertex array, buffer and 5x7 font texture, and puts back every piece of GL
// state the backend keeps a record of (texture unit 0, its sampler, the vertex array) or does not reapply
// before its next draw.

namespace {

// 5x7 glyphs, one byte per row (bit 4 = leftmost column). '#' is a solid block for panels and bars.
static const char s_hudChars[] = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.:/-%()_+,#";
static const unsigned char s_hudFont[][7] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // space
    {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}, {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}, // 0 1
    {0x0E,0x11,0x01,0x02,0x04,0x08,0x1F}, {0x1F,0x02,0x04,0x02,0x01,0x11,0x0E}, // 2 3
    {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}, {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}, // 4 5
    {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}, {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}, // 6 7
    {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}, {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}, // 8 9
    {0x0E,0x11,0x11,0x11,0x1F,0x11,0x11}, {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}, // A B
    {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}, {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}, // C D
    {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}, {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}, // E F
    {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}, {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}, // G H
    {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}, {0x07,0x02,0x02,0x02,0x02,0x12,0x0C}, // I J
    {0x11,0x12,0x14,0x18,0x14,0x12,0x11}, {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}, // K L
    {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}, {0x11,0x11,0x19,0x15,0x13,0x11,0x11}, // M N
    {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}, // O P
    {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}, {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}, // Q R
    {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}, {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}, // S T
    {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}, {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}, // U V
    {0x11,0x11,0x11,0x15,0x15,0x15,0x0A}, {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}, // W X
    {0x11,0x11,0x11,0x0A,0x04,0x04,0x04}, {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}, // Y Z
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}, {0x00,0x0C,0x0C,0x00,0x0C,0x0C,0x00}, // . :
    {0x00,0x01,0x02,0x04,0x08,0x10,0x00}, {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}, // / -
    {0x18,0x19,0x02,0x04,0x08,0x13,0x03}, {0x02,0x04,0x08,0x08,0x08,0x04,0x02}, // % (
    {0x08,0x04,0x02,0x02,0x02,0x04,0x08}, {0x00,0x00,0x00,0x00,0x00,0x00,0x1F}, // ) _
    {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}, {0x00,0x00,0x00,0x00,0x0C,0x04,0x08}, // + ,
    {0x1F,0x1F,0x1F,0x1F,0x1F,0x1F,0x1F}, // #
};
enum { HUD_CELL_W = 6, HUD_CELL_H = 8 };

struct NxHud {
    bool parsed, on, fps, frametimes, gpu, showVersion;
    float scale;
    GLuint prog, vao, vbo, tex;
    GLint locScreen, locTex;
    std::vector<float> verts;
    float frameMs[160];
    unsigned frameNext;
    u64 lastTick, fpsWindowStart;
    unsigned fpsFrames;
    float fpsShown, frameShown, gpuShown;
    char renderer[64], version[64];
};
static NxHud s_hud;

static void nxHudParse(void)
{
    s_hud.parsed = true;
    const char *items = getenv("T5_GL_HUD");
    if (!items || !items[0] || !strcmp(items, "0"))
        return;
    s_hud.on = true;
    const bool full = strstr(items, "full") != nullptr;
    s_hud.fps = full || strstr(items, "fps") || !strcmp(items, "1");
    s_hud.frametimes = full || strstr(items, "frametimes");
    s_hud.gpu = full || strstr(items, "gpuload");
    s_hud.showVersion = full || strstr(items, "version") || strstr(items, "devinfo") || strstr(items, "api");
    s_hud.scale = 1.0f;
    if (const char *sc = getenv("T5_GL_HUD_SCALE"))
        s_hud.scale = (float)atof(sc);
    if (s_hud.scale < 0.25f || s_hud.scale > 4.0f)
        s_hud.scale = 1.0f;
}

static bool nxHudInit(void)
{
    if (s_hud.prog)
        return true;
    static const char *vs =
        "#version 300 es\n"
        "precision highp float;\n"
        "layout(location = 0) in vec2 aPos;\n"
        "layout(location = 1) in vec2 aUv;\n"
        "layout(location = 2) in vec4 aCol;\n"
        "uniform vec2 uScreen;\n"
        "out vec2 vUv;\n"
        "out vec4 vCol;\n"
        "void main() {\n"
        "  gl_Position = vec4(aPos.x / uScreen.x * 2.0 - 1.0, 1.0 - aPos.y / uScreen.y * 2.0, 0.0, 1.0);\n"
        "  vUv = aUv;\n"
        "  vCol = aCol;\n"
        "}\n";
    static const char *fs =
        "#version 300 es\n"
        "precision mediump float;\n"
        "in vec2 vUv;\n"
        "in vec4 vCol;\n"
        "uniform sampler2D uTex;\n"
        "out vec4 oCol;\n"
        "void main() { oCol = vec4(vCol.rgb, vCol.a * texture(uTex, vUv).r); }\n";
    GLuint v = nxGlCompile(GL_VERTEX_SHADER, vs, "HUD vertex");
    GLuint f = nxGlCompile(GL_FRAGMENT_SHADER, fs, "HUD fragment");
    if (!v || !f)
        return false;
    GLuint p = glCreateProgram();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    glDeleteShader(v);
    glDeleteShader(f);
    GLint ok = GL_FALSE;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        glDeleteProgram(p);
        s_hud.on = false;
        printf("[t5-gl] HUD program did not link\n");
        return false;
    }
    s_hud.prog = p;
    s_hud.locScreen = glGetUniformLocation(p, "uScreen");
    s_hud.locTex = glGetUniformLocation(p, "uTex");

    // the font: one row of cells, R8
    const int n = (int)(sizeof(s_hudFont) / sizeof(s_hudFont[0]));
    std::vector<BYTE> img((size_t)n * HUD_CELL_W * HUD_CELL_H, 0);
    for (int g = 0; g < n; ++g)
        for (int y = 0; y < 7; ++y)
            for (int x = 0; x < 5; ++x)
                if (s_hudFont[g][y] & (0x10 >> x))
                    img[(size_t)y * n * HUD_CELL_W + g * HUD_CELL_W + x] = 255;
    // the solid block fills its whole cell, so panels and bars have no seams
    for (int y = 0; y < HUD_CELL_H; ++y)
        for (int x = 0; x < HUD_CELL_W; ++x)
            img[(size_t)y * n * HUD_CELL_W + (n - 1) * HUD_CELL_W + x] = 255;
    glGenTextures(1, &s_hud.tex);
    nxActiveTexture(0);
    nxBindTexture(GL_TEXTURE_2D, s_hud.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, n * HUD_CELL_W, HUD_CELL_H, 0, GL_RED, GL_UNSIGNED_BYTE, img.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, 0);

    glGenVertexArrays(1, &s_hud.vao);
    glGenBuffers(1, &s_hud.vbo);
    glBindVertexArray(s_hud.vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_hud.vbo);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (const void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (const void *)(2 * sizeof(float)));
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (const void *)(4 * sizeof(float)));
    glBindVertexArray(s_vao);

    const char *r = (const char *)glGetString(GL_RENDERER);
    const char *ver = (const char *)glGetString(GL_VERSION);
    snprintf(s_hud.renderer, sizeof(s_hud.renderer), "%s", r ? r : "?");
    snprintf(s_hud.version, sizeof(s_hud.version), "%s", ver ? ver : "?");
    // "OpenGL ES 3.2 V@0800.72 (GIT@...)": keep the API and the driver build
    if (char *paren = strchr(s_hud.version, '('))
        *paren = 0;
    return true;
}

static int nxHudGlyph(char c)
{
    c = (char)toupper((unsigned char)c);
    const char *at = strchr(s_hudChars, c);
    return at && c ? (int)(at - s_hudChars) : 0;
}

static void nxHudQuad(float x0, float y0, float x1, float y1, int glyph, const float col[4])
{
    const int n = (int)(sizeof(s_hudFont) / sizeof(s_hudFont[0]));
    const float u0 = (float)(glyph * HUD_CELL_W) / (n * HUD_CELL_W), u1 = (float)(glyph * HUD_CELL_W + HUD_CELL_W) / (n * HUD_CELL_W);
    const float v0 = 0.0f, v1 = 1.0f;
    const float q[6][4] = { { x0, y0, u0, v0 }, { x1, y0, u1, v0 }, { x1, y1, u1, v1 },
                            { x0, y0, u0, v0 }, { x1, y1, u1, v1 }, { x0, y1, u0, v1 } };
    for (auto &p : q) {
        s_hud.verts.insert(s_hud.verts.end(), { p[0], p[1], p[2], p[3], col[0], col[1], col[2], col[3] });
    }
}

// one line of text at (x, y), px = size of a font pixel; returns the width
static float nxHudText(float x, float y, float px, const char *s, const float col[4])
{
    float cx = x;
    for (; *s; ++s, cx += HUD_CELL_W * px)
        if (*s != ' ')
            nxHudQuad(cx, y, cx + HUD_CELL_W * px, y + HUD_CELL_H * px, nxHudGlyph(*s), col);
    return cx - x;
}

static void nxHudDraw(EGLint sw, EGLint sh)
{
    if (!s_hud.parsed)
        nxHudParse();
    if (!s_hud.on || sw <= 0 || sh <= 0 || !nxHudInit())
        return;

    // the numbers: frame time from present to present, fps over half-second windows, GPU from the timer query
    const u64 now = armGetSystemTick();
    if (s_hud.lastTick) {
        float ms = (float)(armTicksToNs(now - s_hud.lastTick) / 1e6);
        s_hud.frameMs[s_hud.frameNext++ % 160] = ms;
        s_hud.frameShown = s_hud.frameShown ? s_hud.frameShown * 0.9f + ms * 0.1f : ms;
    }
    s_hud.lastTick = now;
    if (!s_hud.fpsWindowStart)
        s_hud.fpsWindowStart = now;
    ++s_hud.fpsFrames;
    const double windowS = armTicksToNs(now - s_hud.fpsWindowStart) / 1e9;
    if (windowS >= 0.5) {
        s_hud.fpsShown = (float)(s_hud.fpsFrames / windowS);
        s_hud.fpsFrames = 0;
        s_hud.fpsWindowStart = now;
    }
    if (s_gpuLastNs)
        s_hud.gpuShown = s_hud.gpuShown ? s_hud.gpuShown * 0.9f + s_gpuLastNs / 1e6f * 0.1f : s_gpuLastNs / 1e6f;

    const float px = std::max(1.0f, std::floor(sh / 360.0f * s_hud.scale + 0.5f));
    const float line = (HUD_CELL_H + 2) * px;
    const float white[4] = { 1.0f, 1.0f, 1.0f, 1.0f }, dim[4] = { 0.75f, 0.75f, 0.75f, 1.0f };
    const float green[4] = { 0.45f, 1.0f, 0.45f, 1.0f }, red[4] = { 1.0f, 0.35f, 0.3f, 1.0f }, panel[4] = { 0.0f, 0.0f, 0.0f, 0.55f };
    char buf[96];
    s_hud.verts.clear();

    // the text first into the vertex list (to know the panel size), the panel goes in front of it
    std::vector<float> text;
    float x = 6 * px, y = 6 * px, w = 0.0f;
    auto add = [&](const char *s, const float *col) {
        w = std::max(w, nxHudText(x, y, px, s, col));
        y += line;
    };
    if (s_hud.showVersion) {
        add(s_hud.renderer, white);
        add(s_hud.version, dim);
    }
    if (s_hud.fps) {
        snprintf(buf, sizeof(buf), "FPS %.0f", s_hud.fpsShown);
        add(buf, green);
    }
    if (s_hud.fps || s_hud.frametimes) {
        snprintf(buf, sizeof(buf), "FRAME %.1f MS", s_hud.frameShown);
        add(buf, white);
    }
    if (s_hud.gpu) {
        if (T5_GpuBusy && T5_GpuBusy() >= 0.0f)   // the kernel driver's figure, as the Vulkan overlay shows it
            snprintf(buf, sizeof(buf), "GPU %.0f%%", T5_GpuBusy());
        else if (s_hud.gpuShown > 0.0f && s_hud.frameShown > 0.0f)
            snprintf(buf, sizeof(buf), "GPU %.1f MS (%.0f%%)", s_hud.gpuShown,
                     std::min(100.0f, s_hud.gpuShown / s_hud.frameShown * 100.0f));
        else
            snprintf(buf, sizeof(buf), "GPU -");
        add(buf, white);
    }
    float graphH = 0.0f;
    if (s_hud.frametimes) {
        graphH = 24 * px;
        const float barW = std::max(1.0f, px * 0.75f);
        const unsigned count = std::min<unsigned>(s_hud.frameNext, 160);
        float maxMs = 1.0f;
        for (unsigned i = 0; i < count; ++i)
            maxMs = std::max(maxMs, s_hud.frameMs[i]);
        maxMs = std::max(maxMs, 33.4f);   // 30 fps always fits
        for (unsigned i = 0; i < count; ++i) {
            const float ms = s_hud.frameMs[(s_hud.frameNext - count + i) % 160];
            const float hgt = std::max(px, graphH * ms / maxMs);
            const float *col = ms > 34.0f ? red : green;
            nxHudQuad(x + i * barW, y + graphH - hgt, x + (i + 1) * barW, y + graphH, nxHudGlyph('#'), col);
        }
        w = std::max(w, count * barW);
        y += graphH + 2 * px;
    }
    if (s_hud.verts.empty())
        return;
    text.swap(s_hud.verts);
    nxHudQuad(2 * px, 2 * px, x + w + 4 * px, y + 2 * px, nxHudGlyph('#'), panel);
    s_hud.verts.insert(s_hud.verts.end(), text.begin(), text.end());

    // draw on the window, then put back what the backend relies on
    GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), stencil = glIsEnabled(GL_STENCIL_TEST);
    GLboolean cull = glIsEnabled(GL_CULL_FACE), scissor = glIsEnabled(GL_SCISSOR_TEST);
    GLboolean mask[4];
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    GLint vp[4], srcRgb, dstRgb, srcA, dstA, eqRgb, eqA;
    glGetIntegerv(GL_VIEWPORT, vp);
    glGetIntegerv(GL_BLEND_SRC_RGB, &srcRgb);
    glGetIntegerv(GL_BLEND_DST_RGB, &dstRgb);
    glGetIntegerv(GL_BLEND_SRC_ALPHA, &srcA);
    glGetIntegerv(GL_BLEND_DST_ALPHA, &dstA);
    glGetIntegerv(GL_BLEND_EQUATION_RGB, &eqRgb);
    glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &eqA);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    s_glDrawFbo = 0;
    glViewport(0, 0, sw, sh);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(s_hud.prog);
    glUniform2f(s_hud.locScreen, (float)sw, (float)sh);
    glUniform1i(s_hud.locTex, 0);
    nxActiveTexture(0);
    nxBindTexture(GL_TEXTURE_2D, s_hud.tex);
    nxBindSampler(0, 0);
    glBindVertexArray(s_hud.vao);
    glBindBuffer(GL_ARRAY_BUFFER, s_hud.vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(s_hud.verts.size() * sizeof(float)), s_hud.verts.data(), GL_STREAM_DRAW);
    glDrawArrays(GL_TRIANGLES, 0, (GLsizei)(s_hud.verts.size() / 8));
    glBindVertexArray(s_vao);

    (blend ? glEnable : glDisable)(GL_BLEND);
    (depth ? glEnable : glDisable)(GL_DEPTH_TEST);
    (stencil ? glEnable : glDisable)(GL_STENCIL_TEST);
    (cull ? glEnable : glDisable)(GL_CULL_FACE);
    (scissor ? glEnable : glDisable)(GL_SCISSOR_TEST);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    glBlendFuncSeparate((GLenum)srcRgb, (GLenum)dstRgb, (GLenum)srcA, (GLenum)dstA);
    glBlendEquationSeparate((GLenum)eqRgb, (GLenum)eqA);
}

} // namespace
