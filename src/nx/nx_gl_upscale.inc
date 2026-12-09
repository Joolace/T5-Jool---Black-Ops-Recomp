// nx_gl_upscale.inc -- T5Jool 0.15: an upscaler for the OpenGL ES renderer.
//
// Included by nx_d3d9_null.cpp (T5_GL_ANDROID). With a render resolution below the screen's, the back buffer
// used to reach the window through a plain bilinear blit, soft at the low scales weak phones need. With
// T5_UPSCALER anything but "bilinear" it is drawn instead with a bilinear sample plus contrast-adaptive
// sharpening (the idea of AMD's CAS: sharpen less where the neighbourhood already has contrast, so edges do
// not ring), strength from T5_SHARPNESS (0..1, the launcher's Upscaler sharpness). One full-screen pass of
// five texture reads: cheap on any GPU that runs the game.

namespace {

struct NxUpscale {
    bool parsed, on;
    float sharpness;
    GLuint prog, vao;
    GLint locTex, locTexel, locSharp;
    bool failed;
};
static NxUpscale s_up;

static void nxUpscaleParse(void)
{
    s_up.parsed = true;
    const char *mode = getenv("T5_UPSCALER");
    s_up.on = mode && *mode && strcmp(mode, "bilinear") != 0;
    s_up.sharpness = 0.5f;
    if (const char *sh = getenv("T5_SHARPNESS"))
        s_up.sharpness = (float)atof(sh);
    if (s_up.sharpness < 0.0f)
        s_up.sharpness = 0.0f;
    if (s_up.sharpness > 1.0f)
        s_up.sharpness = 1.0f;
    printf("[t5-gl] upscaler: %s (sharpness %.2f)\n", s_up.on ? "bilinear + adaptive sharpening" : "bilinear",
           s_up.sharpness);
}

static bool nxUpscaleInit(void)
{
    if (s_up.prog)
        return true;
    if (s_up.failed)
        return false;
    // one triangle that covers the screen, from gl_VertexID: no vertex buffer
    static const char *vs =
        "#version 300 es\n"
        "precision highp float;\n"
        "out vec2 vUv;\n"
        "void main() {\n"
        "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
        "  vUv = vec2(p.x, 1.0 - p.y);\n"   // the back buffer is stored top row first
        "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
        "}\n";
    static const char *fs =
        "#version 300 es\n"
        "precision mediump float;\n"
        "in vec2 vUv;\n"
        "uniform sampler2D uTex;\n"
        "uniform vec2 uTexel;\n"
        "uniform float uSharp;\n"
        "out vec4 oCol;\n"
        "void main() {\n"
        "  vec3 c = texture(uTex, vUv).rgb;\n"
        "  vec3 n = texture(uTex, vUv + vec2(0.0, -uTexel.y)).rgb;\n"
        "  vec3 s = texture(uTex, vUv + vec2(0.0,  uTexel.y)).rgb;\n"
        "  vec3 w = texture(uTex, vUv + vec2(-uTexel.x, 0.0)).rgb;\n"
        "  vec3 e = texture(uTex, vUv + vec2( uTexel.x, 0.0)).rgb;\n"
        "  vec3 mn = min(c, min(min(n, s), min(w, e)));\n"
        "  vec3 mx = max(c, max(max(n, s), max(w, e)));\n"
        "  vec3 amp = sqrt(clamp(min(mn, 1.0 - mx) / max(mx, vec3(1e-4)), 0.0, 1.0));\n"
        "  vec3 k = -amp * mix(0.125, 0.2, uSharp);\n"
        "  vec3 outc = (c + k * (n + s + w + e)) / (1.0 + 4.0 * k);\n"
        "  oCol = vec4(clamp(outc, 0.0, 1.0), 1.0);\n"
        "}\n";
    GLuint v = nxGlCompile(GL_VERTEX_SHADER, vs, "upscale vertex");
    GLuint f = v ? nxGlCompile(GL_FRAGMENT_SHADER, fs, "upscale fragment") : 0;
    if (!v || !f) {
        if (v)
            glDeleteShader(v);
        s_up.failed = true;
        printf("[t5-gl] upscaler shaders did not compile: bilinear blit\n");
        return false;
    }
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
        s_up.failed = true;
        printf("[t5-gl] upscaler program did not link: bilinear blit\n");
        return false;
    }
    s_up.prog = p;
    s_up.locTex = glGetUniformLocation(p, "uTex");
    s_up.locTexel = glGetUniformLocation(p, "uTexel");
    s_up.locSharp = glGetUniformLocation(p, "uSharp");
    glGenVertexArrays(1, &s_up.vao);
    return true;
}

// Draws the back buffer bb to the window (sw x sh). False: not done, the caller blits as before.
static bool nxUpscaleDraw(NxSurface *bb, EGLint sw, EGLint sh)
{
    if (!s_up.parsed)
        nxUpscaleParse();
    if (!s_up.on || !bb || !bb->glName || ((EGLint)bb->width == sw && (EGLint)bb->height == sh))
        return false;
    if (!nxUpscaleInit())
        return false;

    GLboolean blend = glIsEnabled(GL_BLEND), depth = glIsEnabled(GL_DEPTH_TEST), stencil = glIsEnabled(GL_STENCIL_TEST);
    GLboolean cull = glIsEnabled(GL_CULL_FACE);
    GLboolean mask[4];
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    GLint vp[4];
    glGetIntegerv(GL_VIEWPORT, vp);

    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    s_glDrawFbo = 0;
    glViewport(0, 0, sw, sh);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_STENCIL_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(s_up.prog);
    glUniform1i(s_up.locTex, 0);
    glUniform2f(s_up.locTexel, 1.0f / (float)bb->width, 1.0f / (float)bb->height);
    glUniform1f(s_up.locSharp, s_up.sharpness);
    nxActiveTexture(0);
    nxBindTexture(GL_TEXTURE_2D, bb->glName);
    nxBindSampler(0, 0);
    // the back buffer is only ever read here: linear, no mipmaps
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindVertexArray(s_up.vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(s_vao);

    (blend ? glEnable : glDisable)(GL_BLEND);
    (depth ? glEnable : glDisable)(GL_DEPTH_TEST);
    (stencil ? glEnable : glDisable)(GL_STENCIL_TEST);
    (cull ? glEnable : glDisable)(GL_CULL_FACE);
    glColorMask(mask[0], mask[1], mask[2], mask[3]);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    return true;
}

} // namespace
