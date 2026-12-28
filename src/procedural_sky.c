#include "procedural_sky.h"
#include <GL/gl.h>
#include <math.h>
#include <string.h>
#include <wchar.h>

#define MOD_ID L"HearthEnhancedGraphics"
#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_CURRENT_PROGRAM 0x8B8D
#define GL_VERTEX_ARRAY_BINDING 0x85B5
#define GL_DRAW_BUFFER0 0x8825
#define GL_MAX_DRAW_BUFFERS 0x8824
#define GL_RASTERIZER_DISCARD 0x8C89
#define GL_SAMPLE_ALPHA_TO_COVERAGE 0x809E
#define GL_MAX_CLIP_DISTANCES 0x0D32
#define GL_CLIP_DISTANCE0 0x3000

typedef struct {
    float horizon[3], zenith[3], sun_color[3], sun_direction[3];
    float right[3], up[3], back[3], projection[4];
    float cloud, rain, wind, daylight;
    LONG packed_horizon;
} SkyFrame;

typedef void (*SkySlotFn)(uint8_t *environment, uint8_t *viewport);
typedef void (*RendererShutdownFn)(void);
static SkySlotFn next_sky_slot;
static RendererShutdownFn next_renderer_shutdown;
static uint8_t *game;
static HearthLogFn sky_log;
static uint32_t sky_handle, shutdown_handle;
static volatile LONG sky_enabled, fog_matched;
static HGLRC sky_context;
static HGLRC used_context;
static int shader_failed;
static GLuint sky_program, sky_vao;
static GLint u_right, u_up, u_back, u_projection, u_horizon, u_zenith;
static GLint u_sun_direction, u_sun_color, u_weather, u_time, u_alpha;
static LONG reported_sky;
static LONG reported_layout, reported_draw_state, reported_outdoor_fog, reported_viewport;
static LONG last_outdoor_state = -1;

static GLuint (APIENTRY *GlCreateShader)(GLenum);
static void (APIENTRY *GlShaderSource)(GLuint, GLsizei, const char *const *, const GLint *);
static void (APIENTRY *GlCompileShader)(GLuint);
static void (APIENTRY *GlGetShaderiv)(GLuint, GLenum, GLint *);
static void (APIENTRY *GlGetShaderInfoLog)(GLuint, GLsizei, GLsizei *, char *);
static void (APIENTRY *GlDeleteShader)(GLuint);
static GLuint (APIENTRY *GlCreateProgram)(void);
static void (APIENTRY *GlAttachShader)(GLuint, GLuint);
static void (APIENTRY *GlLinkProgram)(GLuint);
static void (APIENTRY *GlGetProgramiv)(GLuint, GLenum, GLint *);
static void (APIENTRY *GlGetProgramInfoLog)(GLuint, GLsizei, GLsizei *, char *);
static void (APIENTRY *GlDeleteProgram)(GLuint);
static void (APIENTRY *GlUseProgram)(GLuint);
static GLint (APIENTRY *GlGetUniformLocation)(GLuint, const char *);
static void (APIENTRY *GlUniform3fv)(GLint, GLsizei, const GLfloat *);
static void (APIENTRY *GlUniform4fv)(GLint, GLsizei, const GLfloat *);
static void (APIENTRY *GlUniform1f)(GLint, GLfloat);
static void (APIENTRY *GlGenVertexArrays)(GLsizei, GLuint *);
static void (APIENTRY *GlBindVertexArray)(GLuint);
static void (APIENTRY *GlDeleteVertexArrays)(GLsizei, const GLuint *);
static GLboolean (APIENTRY *GlIsEnabledi)(GLenum, GLuint);
static void (APIENTRY *GlEnablei)(GLenum, GLuint);
static void (APIENTRY *GlDisablei)(GLenum, GLuint);

static const char vertex_source[] =
    "#version 330 core\n"
    "out vec2 screen;\n"
    "void main(){\n"
    "  screen=vec2((gl_VertexID<<1)&2,gl_VertexID&2)*2.0-1.0;\n"
    "  gl_Position=vec4(screen,0.0,1.0);\n"
    "}\n";

static const char fragment_source[] =
    "#version 330 core\n"
    "in vec2 screen; out vec4 FragColor;\n"
    "uniform vec3 Right,Up,Back,Horizon,Zenith,SunDir,SunColor;\n"
    "uniform vec4 Projection,Weather; uniform float Clock,Alpha;\n"
    "float hash(vec2 p){ p=fract(p*vec2(123.34,456.21)); p+=dot(p,p+45.32); return fract(p.x*p.y); }\n"
    "float noise2(vec2 p){ vec2 i=floor(p),f=fract(p); f=f*f*(3.0-2.0*f);\n"
    " return mix(mix(hash(i),hash(i+vec2(1,0)),f.x),mix(hash(i+vec2(0,1)),hash(i+vec2(1)),f.x),f.y); }\n"
    "float fbm(vec2 p){ float n=0.0,a=0.53; for(int i=0;i<5;i++){n+=a*noise2(p); p=mat2(1.65,1.17,-1.17,1.65)*p+vec2(13.4,9.2); a*=0.48;} return n; }\n"
    "void main(){\n"
    " vec2 xy=(screen+Projection.zw)/Projection.xy;\n"
    " vec3 ray=normalize(Right*xy.x+Up*xy.y-Back);\n"
    " float h=max(ray.y,0.0), elevation=smoothstep(0.0,0.85,h);\n"
    " float cloudiness=Weather.x,rain=Weather.y,day=Weather.w;\n"
    " vec3 color=mix(Horizon,Zenith,elevation);\n"
    " vec2 p=ray.xz/(0.20+h)*3.0+vec2(Clock*0.018,Clock*0.011)*Weather.z;\n"
    " float density=fbm(p), edge=mix(0.76,0.25,cloudiness);\n"
    " float cloud=smoothstep(edge,edge+0.18,density)*smoothstep(0.015,0.22,h);\n"
    " float towards=max(dot(ray,SunDir),0.0);\n"
    " float glow=pow(towards,24.0)*smoothstep(0.0,0.12,h)*day;\n"
    " float disk=smoothstep(0.99992,0.99997,towards)*smoothstep(0.0,0.015,h)*day;\n"
    " vec3 cloudLight=mix(Horizon*0.76, mix(Horizon,SunColor,0.30)*1.24,day*(1.0-rain));\n"
    " cloudLight*=mix(0.83,1.12,noise2(p+SunDir.xz*0.55));\n"
    " color+=SunColor*glow*0.18*(1.0-rain);\n"
    " color=mix(color,cloudLight,cloud);\n"
    " color+=SunColor*disk*1.7*(1.0-cloud)*(1.0-rain);\n"
    " FragColor=vec4(max(color,vec3(0)),Alpha);\n"
    "}\n";

static void log_message(const wchar_t *message)
{
    if (sky_log) sky_log(message);
}

static int readable(const void *pointer, size_t size)
{
    MEMORY_BASIC_INFORMATION region;
    uintptr_t address = (uintptr_t)pointer;
    if (!pointer || !VirtualQuery(pointer, &region, sizeof(region)) || region.State != MEM_COMMIT ||
        (region.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return 0;
    uintptr_t base = (uintptr_t)region.BaseAddress;
    return address >= base && address - base <= region.RegionSize && size <= region.RegionSize - (address - base);
}

static float clamp01(float x) { return fminf(1.0f, fmaxf(0.0f, x)); }

static float scalar(const uint8_t *p, size_t offset)
{
    float value;
    memcpy(&value, p + offset, sizeof(value));
    return value;
}

static int vector_valid(const float v[3], float maximum)
{
    for (int i = 0; i < 3; ++i) if (!isfinite(v[i]) || fabsf(v[i]) > maximum) return 0;
    return 1;
}

static float dot3(const float a[3], const float b[3])
{
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

static int outdoor_environment(const uint8_t *environment, const uint8_t *viewport)
{
    if (!readable(environment, 0x32A) || !readable(viewport, 0x140) || environment[0x329] != 1) return 0;
    if (viewport != *(uint8_t **)(game + 0x4F0BF0) || viewport != *(uint8_t **)(game + 0x49C9E0)) return 0;
    uint8_t *world = *(uint8_t **)(game + 0x4F0BD0);
    if (!readable(world, 0x1C10) || *(uint8_t **)(world + 0x1C08) != environment ||
        *(uint8_t **)(viewport + 0x130) != world) return 0;
    uint8_t *camera = *(uint8_t **)(viewport + 0x50);
    return readable(camera, 0x1D4) && *(void **)camera == game + 0x2FCD08;
}

static int read_sky_frame(const uint8_t *environment, const uint8_t *viewport, SkyFrame *frame)
{
    if (!outdoor_environment(environment, viewport)) return 0;
    const uint8_t *light = *(uint8_t **)(environment + 0xF8);
    if (!readable(light, 0x21C)) return 0;
    memcpy(frame->sun_direction, light + 0x88, 12);
    if (!vector_valid(frame->sun_direction, 1.1f)) return 0;
    float length = sqrtf(dot3(frame->sun_direction, frame->sun_direction));
    if (length < 0.9f || length > 1.1f) return 0;
    for (int i = 0; i < 3; ++i) frame->sun_direction[i] /= length;

    /* The current pass uses the view matrix at +0x60 and projection at +0xE0.
       Their rows and the off-centre projection terms also handle tiled passes. */
    for (int i = 0; i < 3; ++i) {
        frame->right[i] = scalar(viewport, 0x60 + i*16);
        frame->up[i] = scalar(viewport, 0x64 + i*16);
        frame->back[i] = scalar(viewport, 0x68 + i*16);
    }
    const float *axes[] = {frame->right, frame->up, frame->back};
    for (int i = 0; i < 3; ++i) {
        if (!vector_valid(axes[i], 1.1f) || fabsf(dot3(axes[i], axes[i])-1.0f) > 0.05f) return 0;
        for (int j = 0; j < i; ++j) if (fabsf(dot3(axes[i], axes[j])) > 0.05f) return 0;
    }
    frame->projection[0] = scalar(viewport, 0xE0);
    frame->projection[1] = scalar(viewport, 0xF4);
    frame->projection[2] = scalar(viewport, 0x100);
    frame->projection[3] = scalar(viewport, 0x104);
    for (int i = 0; i < 4; ++i) if (!isfinite(frame->projection[i]) || fabsf(frame->projection[i]) > 100.0f) return 0;
    float perspective_w = scalar(viewport, 0x10C), perspective_origin = scalar(viewport, 0x11C);
    if (frame->projection[0] < 0.01f || frame->projection[1] < 0.01f || !isfinite(perspective_w) ||
        !isfinite(perspective_origin) || fabsf(perspective_w+1.0f) > 0.01f || fabsf(perspective_origin) > 0.01f) return 0;

    float cloud = scalar(environment, 0x22C), rain = scalar(environment, 0x230);
    float wind = scalar(environment, 0x110), phase = scalar(environment, 0x10C);
    if (!isfinite(cloud) || !isfinite(rain) || !isfinite(wind) || !isfinite(phase)) return 0;
    frame->rain = clamp01(rain / 2.0f);
    frame->cloud = fmaxf(clamp01((cloud-0.2f)/2.4f), frame->rain*0.95f);
    frame->wind = fminf(2.0f, fmaxf(0.0f, wind));
    frame->daylight = clamp01((phase-0.44f)/0.11f);
    frame->daylight *= clamp01(frame->sun_direction[1]*18.0f+0.3f);

    float tint[3], horizon_a[3], horizon_b[3], zenith[3], sun[3];
    memcpy(tint, environment + 0x44, 12);
    memcpy(horizon_a, environment + 0x174, 12);
    memcpy(horizon_b, environment + 0x180, 12);
    memcpy(zenith, environment + 0x150, 12);
    memcpy(sun, light + 0x210, 12);
    if (!vector_valid(tint, 10.0f) || !vector_valid(horizon_a, 4.0f) ||
        !vector_valid(horizon_b, 4.0f) || !vector_valid(zenith, 4.0f) || !vector_valid(sun, 4.0f)) return 0;
    float native_horizon[3];
    for (int i = 0; i < 3; ++i)
        native_horizon[i] = clamp01((horizon_a[i]+horizon_b[i])*tint[i]);
    float grey = native_horizon[0]*0.2126f + native_horizon[1]*0.7152f + native_horizon[2]*0.0722f;
    const float scattering[] = {0.45f, 0.67f, 0.94f};
    float clear_day = frame->daylight*(1.0f-frame->cloud)*(1.0f-frame->rain);
    int packed[3];
    for (int i = 0; i < 3; ++i) {
        /* Use the native tinted ambient palette, with additional haze in rain. */
        float horizon = (native_horizon[i]*(1.0f-frame->rain*0.65f)+grey*frame->rain*0.65f)*
                        (1.0f-frame->rain*0.30f);
        packed[i] = (int)(horizon*255.0f + 0.5f);
        frame->horizon[i] = packed[i]/255.0f;
        float clear_zenith = clamp01(zenith[i]*2.0f*tint[i]);
        clear_zenith *= (1.0f-clear_day*(1.0f-scattering[i]))*(1.0f-frame->rain*0.4f);
        frame->zenith[i] = clear_zenith*(1.0f-frame->cloud*0.55f) +
                            frame->horizon[i]*frame->cloud*0.55f;
        frame->sun_color[i] = clamp01(sun[i]*tint[i]);
    }
    frame->packed_horizon = (packed[0] << 16) | (packed[1] << 8) | packed[2];
    return 1;
}

static PROC resolve_gl(const char *name)
{
    PROC p = wglGetProcAddress(name);
    if (!p || (uintptr_t)p <= 3 || p == (PROC)(intptr_t)-1)
        p = GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name);
    return p;
}

static int resolve_functions(void)
{
#define LOAD(member, name) do { member = (void *)resolve_gl(name); if (!member) return 0; } while (0)
    LOAD(GlCreateShader, "glCreateShader"); LOAD(GlShaderSource, "glShaderSource");
    LOAD(GlCompileShader, "glCompileShader"); LOAD(GlGetShaderiv, "glGetShaderiv");
    LOAD(GlGetShaderInfoLog, "glGetShaderInfoLog"); LOAD(GlDeleteShader, "glDeleteShader");
    LOAD(GlCreateProgram, "glCreateProgram"); LOAD(GlAttachShader, "glAttachShader");
    LOAD(GlLinkProgram, "glLinkProgram"); LOAD(GlGetProgramiv, "glGetProgramiv");
    LOAD(GlGetProgramInfoLog, "glGetProgramInfoLog"); LOAD(GlDeleteProgram, "glDeleteProgram");
    LOAD(GlUseProgram, "glUseProgram"); LOAD(GlGetUniformLocation, "glGetUniformLocation");
    LOAD(GlUniform3fv, "glUniform3fv"); LOAD(GlUniform4fv, "glUniform4fv"); LOAD(GlUniform1f, "glUniform1f");
    LOAD(GlGenVertexArrays, "glGenVertexArrays"); LOAD(GlBindVertexArray, "glBindVertexArray");
    LOAD(GlDeleteVertexArrays, "glDeleteVertexArrays");
    LOAD(GlIsEnabledi, "glIsEnabledi"); LOAD(GlEnablei, "glEnablei"); LOAD(GlDisablei, "glDisablei");
#undef LOAD
    return 1;
}

static void log_shader_error(const char *error)
{
    wchar_t line[600];
    _snwprintf(line, ARRAY_COUNT(line)-1, L"[EnhancedGraphics] Procedural sky shader: %hs", error);
    line[ARRAY_COUNT(line)-1] = 0;
    log_message(line);
}

static GLuint compile_shader(GLenum type, const char *source)
{
    GLuint shader = GlCreateShader(type);
    if (!shader) return 0;
    GlShaderSource(shader, 1, &source, NULL);
    GlCompileShader(shader);
    GLint status = 0;
    GlGetShaderiv(shader, GL_COMPILE_STATUS, &status);
    if (!status) {
        char error[512] = {0};
        GlGetShaderInfoLog(shader, sizeof(error), NULL, error);
        log_shader_error(error);
        GlDeleteShader(shader);
        return 0;
    }
    return shader;
}

static int prepare_program(void)
{
    HGLRC context = wglGetCurrentContext();
    if (!context) return 0;
    if (sky_context && sky_context != context) return 0;
    if (sky_program && sky_vao) return 1;
    if (shader_failed) return 0;
    sky_context = context;
    shader_failed = 1;
    if (!resolve_functions()) {
        log_message(L"[EnhancedGraphics] Procedural sky: required OpenGL functions unavailable.");
        return 0;
    }
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vertex_source);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    if (!vs || !fs) {
        if (vs) GlDeleteShader(vs);
        if (fs) GlDeleteShader(fs);
        return 0;
    }
    GLuint program = GlCreateProgram();
    if (!program) { GlDeleteShader(vs); GlDeleteShader(fs); return 0; }
    GlAttachShader(program, vs); GlAttachShader(program, fs);
    GlLinkProgram(program);
    GlDeleteShader(vs); GlDeleteShader(fs);
    GLint status = 0;
    GlGetProgramiv(program, GL_LINK_STATUS, &status);
    if (!status) {
        char error[512] = {0};
        GlGetProgramInfoLog(program, sizeof(error), NULL, error);
        log_shader_error(error);
        GlDeleteProgram(program);
        return 0;
    }
    GlGenVertexArrays(1, &sky_vao);
    if (!sky_vao) { GlDeleteProgram(program); return 0; }
    sky_program = program;
    used_context = context;
    u_right = GlGetUniformLocation(program, "Right"); u_up = GlGetUniformLocation(program, "Up");
    u_back = GlGetUniformLocation(program, "Back"); u_projection = GlGetUniformLocation(program, "Projection");
    u_horizon = GlGetUniformLocation(program, "Horizon"); u_zenith = GlGetUniformLocation(program, "Zenith");
    u_sun_direction = GlGetUniformLocation(program, "SunDir"); u_sun_color = GlGetUniformLocation(program, "SunColor");
    u_weather = GlGetUniformLocation(program, "Weather"); u_time = GlGetUniformLocation(program, "Clock");
    u_alpha = GlGetUniformLocation(program, "Alpha");
    shader_failed = 0;
    return 1;
}

/* The program and VAO belong to the context that created them. Delete them
   while that context is still current, and drain outstanding GPU commands
   before the native renderer detaches or destroys it. */
static int release_sky_resources(void)
{
    if (!sky_context) return 1;
    if (wglGetCurrentContext() != sky_context) return 0;
    int had_resources = sky_program != 0 || sky_vao != 0;
    if (sky_program) {
        GLint current = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &current);
        if ((GLuint)current == sky_program) GlUseProgram(0);
        GlDeleteProgram(sky_program);
        sky_program = 0;
    }
    if (sky_vao) {
        GLint current = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &current);
        if ((GLuint)current == sky_vao) GlBindVertexArray(0);
        GlDeleteVertexArrays(1, &sky_vao);
        sky_vao = 0;
    }
    if (had_resources) {
        glFinish();
        log_message(L"[EnhancedGraphics] Procedural sky GL resources released and GPU commands completed.");
    }
    sky_context = NULL;
    shader_failed = 0;
    return 1;
}

static void renderer_shutdown(void)
{
    HGLRC current = wglGetCurrentContext();
    int had_resources = sky_program != 0 || sky_vao != 0;
    if (!release_sky_resources()) {
        log_message(L"[EnhancedGraphics] Procedural sky context was not current at renderer shutdown; skipped GL deletion.");
    } else if (used_context && current == used_context) {
        /* An indoor frame may have queued more work since the sky was released. */
        if (!had_resources) glFinish();
        used_context = NULL;
        log_message(L"[EnhancedGraphics] Sky context cleanup verified before native wglDeleteContext.");
    }
    next_renderer_shutdown();
}

static int draw_state_supported(void)
{
    GLint viewport[4], polygon[2], buffers = 0, target = 0, clips = 0;
    GLboolean mask[4];
    glGetIntegerv(GL_VIEWPORT, viewport);
    glGetIntegerv(GL_POLYGON_MODE, polygon);
    glGetBooleanv(GL_COLOR_WRITEMASK, mask);
    if (viewport[2] <= 0 || viewport[3] <= 0 || !mask[0] || !mask[1] || !mask[2] ||
        polygon[0] != GL_FILL || polygon[1] != GL_FILL || glIsEnabled(GL_RASTERIZER_DISCARD)) return 0;
    glGetIntegerv(GL_MAX_DRAW_BUFFERS, &buffers);
    if (buffers < 1 || buffers > 32) return 0;
    glGetIntegerv(GL_DRAW_BUFFER0, &target);
    if (target == GL_NONE) return 0;
    for (int i = 1; i < buffers; ++i) {
        glGetIntegerv(GL_DRAW_BUFFER0+i, &target);
        if (target != GL_NONE) return 0;
    }
    glGetIntegerv(GL_MAX_CLIP_DISTANCES, &clips);
    if (clips < 0 || clips > 32) return 0;
    for (int i = 0; i < clips; ++i) if (glIsEnabled(GL_CLIP_DISTANCE0+i)) return 0;
    return 1;
}

static int draw_sky(const SkyFrame *frame)
{
    if (!prepare_program() || !draw_state_supported()) return 0;
    GLint previous_program = 0, previous_vao = 0;
    GLboolean depth_mask;
    GLfloat clear_color[4];
    glGetIntegerv(GL_CURRENT_PROGRAM, &previous_program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &previous_vao);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &depth_mask);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear_color);
    const GLenum caps[] = {GL_DEPTH_TEST, GL_CULL_FACE, GL_STENCIL_TEST, GL_COLOR_LOGIC_OP, GL_SAMPLE_ALPHA_TO_COVERAGE};
    GLboolean enabled[ARRAY_COUNT(caps)];
    for (size_t i = 0; i < ARRAY_COUNT(caps); ++i) {
        enabled[i] = glIsEnabled(caps[i]);
        if (enabled[i]) glDisable(caps[i]);
    }
    GLboolean blend = GlIsEnabledi(GL_BLEND, 0);
    if (blend) GlDisablei(GL_BLEND, 0);
    glDepthMask(GL_FALSE);
    GlUseProgram(sky_program);
    GlBindVertexArray(sky_vao);
    GlUniform3fv(u_right, 1, frame->right); GlUniform3fv(u_up, 1, frame->up); GlUniform3fv(u_back, 1, frame->back);
    GlUniform4fv(u_projection, 1, frame->projection);
    GlUniform3fv(u_horizon, 1, frame->horizon); GlUniform3fv(u_zenith, 1, frame->zenith);
    GlUniform3fv(u_sun_direction, 1, frame->sun_direction); GlUniform3fv(u_sun_color, 1, frame->sun_color);
    float weather[] = {frame->cloud, frame->rain, frame->wind, frame->daylight};
    GlUniform4fv(u_weather, 1, weather);
    static DWORD epoch;
    DWORD now = *(DWORD *)(game + 0x4997D0);
    if (!epoch) epoch = now;
    GlUniform1f(u_time, (now-epoch)*0.001f);
    GlUniform1f(u_alpha, clear_color[3]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    GlBindVertexArray((GLuint)previous_vao);
    GlUseProgram((GLuint)previous_program);
    glDepthMask(depth_mask);
    if (blend) GlEnablei(GL_BLEND, 0);
    for (size_t i = 0; i < ARRAY_COUNT(caps); ++i) if (enabled[i]) glEnable(caps[i]);
    return 1;
}

static void sky_slot(uint8_t *environment, uint8_t *viewport)
{
    next_sky_slot(environment, viewport);
    SkyFrame frame;
    if (viewport != *(uint8_t **)(game + 0x4F0BF0)) return;
    if (!InterlockedCompareExchange(&sky_enabled, 0, 0)) {
        (void)release_sky_resources();
        return;
    }
    if (!readable(environment, 0x32A)) return;
    LONG outdoor = environment[0x329] == 1;
    if (InterlockedExchange(&last_outdoor_state, outdoor) != outdoor)
        log_message(outdoor ? L"[EnhancedGraphics] Primary viewport entered native outdoor environment."
                            : L"[EnhancedGraphics] Primary viewport uses native indoor background.");
    if (!outdoor) {
        (void)release_sky_resources();
        return;
    }
    if (!outdoor_environment(environment, viewport)) {
        if (InterlockedCompareExchange(&reported_viewport, 1, 0) == 0)
            log_message(L"[EnhancedGraphics] Outdoor flag set but gameplay world or perspective viewport did not validate.");
        return;
    }
    if (!read_sky_frame(environment, viewport, &frame)) {
        if (InterlockedCompareExchange(&reported_layout, 1, 0) == 0)
            log_message(L"[EnhancedGraphics] Outdoor environment detected, but the sky camera or native light layout did not validate.");
        return;
    }
    if (!draw_sky(&frame)) {
        if (InterlockedCompareExchange(&reported_draw_state, 1, 0) == 0)
            log_message(L"[EnhancedGraphics] Outdoor sky draw skipped; OpenGL program or framebuffer state unavailable.");
        return;
    }
    if (InterlockedCompareExchange(&reported_sky, 1, 0) == 0) {
        wchar_t line[220];
        _snwprintf(line, ARRAY_COUNT(line), L"[EnhancedGraphics] Procedural sky drawn. Native sun=(%.3f,%.3f,%.3f), cloud=%.2f rain=%.2f, horizon=%06lX.",
                   frame.sun_direction[0], frame.sun_direction[1], frame.sun_direction[2],
                   frame.cloud, frame.rain, frame.packed_horizon);
        log_message(line);
    }
}

int outdoor_fog_rgb(void *scene, void *viewport, LONG *rgb)
{
    if (!rgb || !InterlockedCompareExchange(&sky_enabled, 0, 0) || !InterlockedCompareExchange(&fog_matched, 0, 0) ||
        !readable(scene, 0x120) || !readable(viewport, 0x140) || *(void **)((uint8_t *)viewport + 0x138) != scene) return 0;
    const uint8_t *environment = *(uint8_t **)((uint8_t *)scene + 0x118);
    SkyFrame frame;
    if (!read_sky_frame(environment, viewport, &frame) || !prepare_program() || !draw_state_supported()) return 0;
    *rgb = frame.packed_horizon;
    if (InterlockedCompareExchange(&reported_outdoor_fog, 1, 0) == 0)
        log_message(L"[EnhancedGraphics] Outdoor radial fog now follows the procedural horizon color.");
    return 1;
}

int install_procedural_sky(uint8_t *image, const HearthCallHookApiV1 *calls,
                           const HearthHooksApiV1 *hooks, HearthLogFn log)
{
    game = image;
    sky_log = log;
    const uint8_t expected[] = {0xE8,0xB1,0xD3,0x02,0x00};
    const uint8_t shutdown_expected[] = {0xE8,0xC6,0x51,0x00,0x00};
    if (!readable(image + 0x4F7DA, sizeof(expected)) || memcmp(image + 0x4F7DA, expected, sizeof(expected)) ||
        !readable(image + 0x7CB90, 1) || image[0x7CB90] != 0xC3 ||
        !readable(image + 0x21AB5, sizeof(shutdown_expected)) ||
        memcmp(image + 0x21AB5, shutdown_expected, sizeof(shutdown_expected))) return 0;

    HearthHookResult shutdown = {.size = sizeof(shutdown)};
    int status = calls->Install(MOD_ID, image + 0x21AB5, image + 0x26C80, (void *)renderer_shutdown,
                                (void **)&next_renderer_shutdown, &shutdown);
    if (status || !shutdown.handle || !next_renderer_shutdown || (shutdown.flags & (8 | 16))) {
        if (shutdown.handle) hooks->Remove(MOD_ID, shutdown.handle);
        return 0;
    }
    shutdown_handle = shutdown.handle;
    HearthHookResult result = {.size = sizeof(result)};
    status = calls->Install(MOD_ID, image + 0x4F7DA, image + 0x7CB90, (void *)sky_slot,
                            (void **)&next_sky_slot, &result);
    if (status || !result.handle || !next_sky_slot || (result.flags & (8 | 16))) {
        if (result.handle) hooks->Remove(MOD_ID, result.handle);
        if (hooks->Remove(MOD_ID, shutdown_handle) == 0) shutdown_handle = 0;
        return 0;
    }
    sky_handle = result.handle;
    log_message(L"[EnhancedGraphics] Installed native sky drawing and pre-context-shutdown hooks.");
    return 1;
}

void configure_procedural_sky(int enabled, int match_fog)
{
    InterlockedExchange(&fog_matched, !!match_fog);
    InterlockedExchange(&sky_enabled, enabled && sky_handle != 0 && shutdown_handle != 0);
}

void remove_procedural_sky(const HearthHooksApiV1 *hooks)
{
    configure_procedural_sky(0, 0);
    if (sky_handle && hooks->Remove(MOD_ID, sky_handle) == 0) sky_handle = 0;
    if (release_sky_resources() && shutdown_handle && hooks->Remove(MOD_ID, shutdown_handle) == 0)
        shutdown_handle = 0;
}
